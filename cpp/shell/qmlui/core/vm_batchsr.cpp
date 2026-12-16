#include "vm_batchsr.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QImageWriter>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include "app_paths.h"
#include "download_manager.h"
#include "jm_webp.h"
#include "sr_engine.h"

namespace {

QString PrefIniPath()
{
    const QString p = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (!p.isEmpty())
        return p;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QCoreApplication::applicationDirPath();
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("ui.ini"));
}

bool IsImageSuffix(const QString &ext)
{
    return ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")
           || ext == QLatin1String("png") || ext == QLatin1String("webp")
           || ext == QLatin1String("bmp") || ext == QLatin1String("gif");
}

// FolderDialog 给的是 "file:///C:/..."；已经是一条本地路径时原样返回
QString UrlToPath(const QString &url)
{
    const QUrl u(url);
    if (u.isLocalFile())
        return u.toLocalFile();
    return url;
}

// 输出目录可能还不存在，canonicalFilePath 会返回空串，这时退回绝对路径
QString Canon(const QString &p)
{
    const QString c = QFileInfo(p).canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(QDir(p).absolutePath()) : c;
}

bool SamePath(const QString &a, const QString &b)
{
    if (a.isEmpty() || b.isEmpty())
        return false;
    return Canon(a).compare(Canon(b), Qt::CaseInsensitive) == 0;
}

QString StateName(int state)
{
    switch (state) {
    case 1:
        return QStringLiteral("处理中");
    case 2:
        return QStringLiteral("完成");
    case 3:
        return QStringLiteral("失败");
    default:
        return QStringLiteral("待处理");
    }
}

// 目录里是否至少有一张能处理的图（给「已下载目录」候选列表用）
bool DirHasImages(const QString &dir)
{
    const QStringList names = QDir(dir).entryList(QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &n : names) {
        if (IsImageSuffix(QFileInfo(n).suffix().toLower()))
            return true;
    }
    return false;
}

}  // namespace

BatchSrVm &BatchSrVm::I()
{
    static BatchSrVm vm;
    return vm;
}

BatchSrVm::BatchSrVm()
{
    LoadPrefs();
    refreshAvailability();
    if (!inputDir_.isEmpty())
        scan();
}

void BatchSrVm::LoadPrefs()
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    inputDir_ = s.value(QStringLiteral("batchsr/input")).toString();
    outputDir_ = s.value(QStringLiteral("batchsr/output")).toString();
    outputCustom_ = s.value(QStringLiteral("batchsr/outputCustom"), false).toBool();
    skipExisting_ = s.value(QStringLiteral("batchsr/skipExisting"), false).toBool();
}

void BatchSrVm::SavePrefs() const
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("batchsr/input"), inputDir_);
    s.setValue(QStringLiteral("batchsr/output"), outputDir_);
    s.setValue(QStringLiteral("batchsr/outputCustom"), outputCustom_);
    s.setValue(QStringLiteral("batchsr/skipExisting"), skipExisting_);
}

QString BatchSrVm::defaultOutputDir() const
{
    QString base = inputDir_.trimmed();
    // 只导入了图片、没有输入目录：默认输出取第一张图所在目录的同级 _sr
    if (base.isEmpty() && !items_.isEmpty())
        base = QFileInfo(items_.first().src).absolutePath();
    while (base.endsWith(QLatin1Char('/')) || base.endsWith(QLatin1Char('\\')))
        base.chop(1);
    // 盘符根目录（"C:"）没有可用的同级目录名，让用户自己填
    if (base.isEmpty() || base.endsWith(QLatin1Char(':')))
        return QString();
    return QDir::cleanPath(base + QStringLiteral("_sr"));
}

bool BatchSrVm::OutputOverlapsSources(const QString &dir) const
{
    if (dir.isEmpty())
        return false;
    if (!inputDir_.isEmpty() && SamePath(dir, inputDir_))
        return true;
    // 文件模式没有"输入目录"：输出落到任何一张源图所在目录都会覆盖原图
    for (const Item &it : items_) {
        if (SamePath(QFileInfo(it.src).absolutePath(), dir))
            return true;
    }
    return false;
}

QString BatchSrVm::defaultDir() const
{
    return DownloadManager::Root();
}

QString BatchSrVm::currentName() const
{
    if (currentIndex_ < 0 || currentIndex_ >= items_.size())
        return QString();
    return items_.at(currentIndex_).name;
}

void BatchSrVm::setSkipExisting(bool on)
{
    if (on == skipExisting_)
        return;
    skipExisting_ = on;
    SavePrefs();
    emit stateChanged();
}

void BatchSrVm::refreshAvailability()
{
    // CanAttempt / LightStatus 只查文件，不建会话，GUI 线程可以放心调
    QString why;
    canAttempt_ = SrEngine::CanAttempt(&why);
    unavailableReason_ = why;
    status_ = SrEngine::LightStatus();
    if (!busy_) {
        // 倍数用非阻塞读：阅读器正在超分时引擎锁被整段占用，CurrentScale() 会把
        // 批量超分页的打开动作卡到那张图跑完。
        modelName_ = SrEngine::CurrentModel();
        scale_ = SrEngine::CurrentScaleLite();
    }
    emit availabilityChanged();
}

void BatchSrVm::loadDirSuggestions()
{
    QStringList out;
    const QString root = DownloadManager::Root();
    QDir r(root);
    if (r.exists()) {
        const QStringList albums = r.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &a : albums) {
            QDir ad(r.filePath(a));
            const QStringList chapters = ad.entryList(QDir::Dirs | QDir::NoDotAndDotDot,
                                                      QDir::Name);
            if (chapters.isEmpty()) {
                if (DirHasImages(ad.absolutePath()))
                    out << ad.absolutePath();
            } else {
                for (const QString &c : chapters) {
                    const QString p = ad.filePath(c);
                    if (DirHasImages(p))
                        out << p;
                    if (out.size() >= 300)
                        break;
                }
            }
            if (out.size() >= 300)
                break;
        }
    }
    dirSuggestions_ = out;
    emit changed();
}

bool BatchSrVm::setInputDir(const QString &dir)
{
    const QString d = dir.trimmed();
    if (running_ || busy_) {
        emit toast(QStringLiteral("正在处理，请先暂停或取消"), QStringLiteral("danger"));
        return false;
    }
    if (d.isEmpty() || !QDir(d).exists()) {
        error_ = d.isEmpty() ? QStringLiteral("请先选择图片目录")
                             : QStringLiteral("目录不存在：%1").arg(d);
        emit stateChanged();
        emit toast(error_, QStringLiteral("danger"));
        return false;
    }
    inputDir_ = QDir::cleanPath(QDir(d).absolutePath());
    if (!outputCustom_)
        outputDir_ = defaultOutputDir();
    SavePrefs();
    return scan();
}

bool BatchSrVm::setInputDirUrl(const QString &url)
{
    return setInputDir(UrlToPath(url));
}

bool BatchSrVm::setOutputDir(const QString &dir)
{
    const QString d = dir.trimmed();
    if (d.isEmpty()) {
        useDefaultOutputDir();
        return true;
    }
    if (running_ || busy_) {
        emit toast(QStringLiteral("正在处理，请先暂停或取消"), QStringLiteral("danger"));
        return false;
    }
    if (SamePath(d, inputDir_) || OutputOverlapsSources(d)) {
        emit toast(QStringLiteral("输出目录不能与图片所在目录相同"), QStringLiteral("danger"));
        return false;
    }
    outputDir_ = QDir::cleanPath(QDir(d).absolutePath());
    outputCustom_ = true;
    SavePrefs();
    emit changed();
    return true;
}

bool BatchSrVm::setOutputDirUrl(const QString &url)
{
    return setOutputDir(UrlToPath(url));
}

void BatchSrVm::useDefaultOutputDir()
{
    outputCustom_ = false;
    outputDir_ = defaultOutputDir();
    SavePrefs();
    emit changed();
}

bool BatchSrVm::scan()
{
    if (running_ || busy_) {
        emit toast(QStringLiteral("正在处理，请先暂停或取消"), QStringLiteral("danger"));
        return false;
    }
    error_.clear();
    QDir d(inputDir_);
    if (inputDir_.isEmpty() || !d.exists()) {
        error_ = QStringLiteral("目录不存在：%1").arg(inputDir_);
        emit stateChanged();
        return false;
    }

    QVector<Item> out;
    // 按文件名排序（QDir::Name，字典序）；只取当前层，不递归
    const QStringList names = d.entryList(QDir::Files | QDir::Readable, QDir::Name);
    for (const QString &n : names) {
        if (!IsImageSuffix(QFileInfo(n).suffix().toLower()))
            continue;
        Item it;
        it.name = n;
        it.src = d.filePath(n);
        out.append(it);
    }
    items_ = out;
    currentIndex_ = -1;
    currentPercent_ = 0;
    Rebuild();
    emit stateChanged();
    if (items_.isEmpty()) {
        error_ = QStringLiteral("这个目录里没有可处理的图片（jpg / jpeg / png / webp / bmp / gif）");
        emit stateChanged();
        return false;
    }
    return true;
}

int BatchSrVm::addPaths(const QStringList &paths)
{
    if (running_ || busy_) {
        emit toast(QStringLiteral("正在处理，请先暂停或取消"), QStringLiteral("danger"));
        return 0;
    }
    int added = 0;
    for (const QString &raw : paths) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty())
            continue;
        const QFileInfo fi(trimmed);
        if (!fi.isFile() || !IsImageSuffix(fi.suffix().toLower()))
            continue;
        const QString abs = QDir::cleanPath(fi.absoluteFilePath());
        bool dup = false;
        for (const Item &it : items_) {
            if (SamePath(it.src, abs)) {
                dup = true;
                break;
            }
        }
        if (dup)
            continue;
        Item it;
        it.name = fi.fileName();
        it.src = abs;
        // 不同目录里的同名图会互相覆盖结果：给后来的那张一个唯一输出名
        const QString base = fi.completeBaseName();
        const QString suffix = fi.suffix();
        QString outName = it.name;
        for (int n = 2; n < 1000; ++n) {
            bool clash = false;
            for (const Item &other : items_) {
                const QString otherOut = other.outName.isEmpty() ? other.name : other.outName;
                if (otherOut.compare(outName, Qt::CaseInsensitive) == 0) {
                    clash = true;
                    break;
                }
            }
            if (!clash)
                break;
            outName = QStringLiteral("%1_%2.%3").arg(base).arg(n).arg(suffix);
        }
        if (outName != it.name)
            it.outName = outName;
        items_.append(it);
        ++added;
    }
    if (added > 0) {
        error_.clear();
        if (!outputCustom_)
            outputDir_ = defaultOutputDir();
        Rebuild();
        emit stateChanged();
        emit toast(QStringLiteral("已导入 %1 张图片").arg(added), QStringLiteral("success"));
    } else {
        emit toast(QStringLiteral("没有可导入的新图片"), QStringLiteral("text"));
    }
    return added;
}

int BatchSrVm::addFiles(const QStringList &urls)
{
    QStringList paths;
    paths.reserve(urls.size());
    for (const QString &u : urls)
        paths << UrlToPath(u);
    return addPaths(paths);
}

void BatchSrVm::start()
{
    if (running_ && !paused_)
        return;
    refreshAvailability();
    if (!canAttempt_) {
        emit toast(QStringLiteral("超分不可用：%1").arg(unavailableReason_),
                   QStringLiteral("danger"));
        return;
    }
    if (items_.isEmpty()) {
        emit toast(QStringLiteral("没有可处理的图片（先选目录或导入图片）"),
                   QStringLiteral("danger"));
        return;
    }
    if (outputDir_.isEmpty()) {
        emit toast(QStringLiteral("请先指定输出目录"), QStringLiteral("danger"));
        return;
    }
    if (OutputOverlapsSources(outputDir_)) {
        emit toast(QStringLiteral("输出目录不能与图片所在目录相同"), QStringLiteral("danger"));
        return;
    }
    if (!QDir().mkpath(outputDir_) || !AppPaths::IsWritable(outputDir_)) {
        error_ = QStringLiteral("输出目录不可写：%1").arg(outputDir_);
        emit stateChanged();
        emit toast(error_, QStringLiteral("danger"));
        return;
    }

    error_.clear();
    running_ = true;
    paused_ = false;
    emit stateChanged();
    Pump();
}

void BatchSrVm::pause()
{
    if (!running_ || paused_)
        return;
    paused_ = true;
    // 让正在跑的那张在 tile 之间尽快收手，回到「待处理」而不是记成失败
    cancel_.store(true);
    emit stateChanged();
}

void BatchSrVm::resume()
{
    start();
}

void BatchSrVm::cancel()
{
    const bool wasRunning = running_ || busy_;
    running_ = false;
    paused_ = false;
    cancel_.store(true);
    for (Item &it : items_) {
        if (it.state == Running)
            it.state = Pending;
    }
    if (!busy_) {
        currentIndex_ = -1;
        currentPercent_ = 0;
    }
    Rebuild();
    emit stateChanged();
    if (wasRunning)
        emit toast(QStringLiteral("已停止，未完成的图片回到待处理"), QStringLiteral("text"));
}

void BatchSrVm::clear()
{
    if (busy_) {
        emit toast(QStringLiteral("正在处理，请先取消"), QStringLiteral("danger"));
        return;
    }
    running_ = false;
    paused_ = false;
    items_.clear();
    error_.clear();
    currentIndex_ = -1;
    currentPercent_ = 0;
    Rebuild();
    emit stateChanged();
}

void BatchSrVm::retry(int index)
{
    if (index < 0 || index >= items_.size())
        return;
    if (items_[index].state != Failed)
        return;
    items_[index].state = Pending;
    items_[index].error.clear();
    Rebuild();
    if (!running_)
        start();
}

void BatchSrVm::retryFailed()
{
    bool any = false;
    for (Item &it : items_) {
        if (it.state == Failed) {
            it.state = Pending;
            it.error.clear();
            any = true;
        }
    }
    if (!any)
        return;
    Rebuild();
    if (!running_)
        start();
}

void BatchSrVm::releaseIdle()
{
    if (running_ || busy_)
        return;
    SrEngine::ReleaseForIdle();
}

void BatchSrVm::Pump()
{
    if (!running_ || paused_ || busy_)
        return;

    int idx = -1;
    for (int i = 0; i < items_.size(); ++i) {
        if (items_[i].state == Pending) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        running_ = false;
        paused_ = false;
        emit stateChanged();
        if (failed_ > 0)
            emit toast(QStringLiteral("批量超分结束：完成 %1 张，失败 %2 张").arg(done_).arg(failed_),
                       QStringLiteral("danger"));
        else
            emit toast(QStringLiteral("批量超分完成：%1 张").arg(done_), QStringLiteral("success"));
        return;
    }

    const QString outDir = outputDir_;
    if (!QDir().mkpath(outDir)) {
        error_ = QStringLiteral("无法创建输出目录：%1").arg(outDir);
        running_ = false;
        emit stateChanged();
        emit toast(error_, QStringLiteral("danger"));
        return;
    }

    busy_ = true;
    cancel_.store(false);
    items_[idx].state = Running;
    items_[idx].error.clear();
    items_[idx].note.clear();
    currentIndex_ = idx;
    currentPercent_ = 0;
    Rebuild();
    emit stateChanged();
    emit progressChanged();

    const QString src = items_[idx].src;
    const QString outName = items_[idx].outName;
    const QString model = modelName_;
    auto *watcher = new QFutureWatcher<BatchSrJob>(this);
    connect(watcher, &QFutureWatcher<BatchSrJob>::finished, this, [this, watcher, idx] {
        const BatchSrJob job = watcher->result();
        watcher->deleteLater();
        OnJobDone(idx, job);
    });
    watcher->setFuture(QtConcurrent::run(
        [this, src, outDir, model, outName] { return RunOne(src, outDir, model, outName); }));
}

void BatchSrVm::OnJobDone(int index, const BatchSrJob &job)
{
    busy_ = false;
    currentIndex_ = -1;
    currentPercent_ = 0;
    if (index >= 0 && index < items_.size()) {
        Item &it = items_[index];
        if (job.canceled) {
            it.state = Pending;
            it.error.clear();
        } else if (job.ok) {
            it.state = Done;
            it.error.clear();
            it.dst = job.dst;
            it.note = job.note;
            it.ms = job.ms;
        } else {
            it.state = Failed;
            it.error = job.error;
        }
    }
    Rebuild();
    emit stateChanged();
    emit progressChanged();
    if (running_ && !paused_)
        Pump();
}

// 在工作线程里跑：读图 → UpscaleEx → 原子写盘。
BatchSrJob BatchSrVm::RunOne(const QString &src, const QString &outDir, const QString &model,
                             const QString &outName)
{
    BatchSrJob job;
    if (cancel_.load()) {
        job.canceled = true;
        return job;
    }

    // 读图：Qt 安装包不带 qwebp 插件，webp 走内嵌解码器
    QImage img;
    if (!img.load(src)) {
        QFile f(src);
        if (f.open(QIODevice::ReadOnly)) {
            const QByteArray data = f.readAll();
            if (JmWebp::IsWebp(data))
                img = JmWebp::Decode(data);
        }
    }
    if (img.isNull()) {
        job.error = QStringLiteral("无法解码这张图");
        return job;
    }

    // 输出格式：优先沿用源扩展名；这个 Qt 构建写不了 webp，回退 png
    const QString ext = QFileInfo(src).suffix().toLower();
    QByteArray fmt = ext.toLatin1();
    if (!QImageWriter::supportedImageFormats().contains(fmt))
        fmt = QByteArrayLiteral("png");
    // 导入的图片与已有条目重名时用调用方给的唯一名，否则按源文件名
    const QString baseName = outName.isEmpty() ? QFileInfo(src).completeBaseName()
                                               : QFileInfo(outName).completeBaseName();
    const QString dstName = baseName + QLatin1Char('.') + QString::fromLatin1(fmt);
    const QString dst = QDir(outDir).filePath(dstName);

    if (skipExisting_ && QFileInfo::exists(dst)) {
        job.ok = true;
        job.skipped = true;
        job.dst = dst;
        job.note = QStringLiteral("输出已存在，跳过");
        return job;
    }

    // 进度回调在 worker 线程里触发，用 queued 调用回主线程刷新界面
    const auto progress = [this](int done, int total) {
        if (total <= 0)
            return;
        const int pct = qBound(0, int(100.0 * done / total), 100);
        QMetaObject::invokeMethod(
            this,
            [this, pct] {
                currentPercent_ = pct;
                emit progressChanged();
            },
            Qt::QueuedConnection);
    };

    const SrEngine::Result r = SrEngine::UpscaleEx(img, model, progress, &cancel_);
    if (r.image.isNull()) {
        if (cancel_.load() || r.error == QLatin1String("已取消")) {
            job.canceled = true;
            return job;
        }
        job.error = r.error.isEmpty() ? QStringLiteral("超分失败") : r.error;
        return job;
    }
    // 推理完成到写盘之间用户点了取消/暂停：结果作废、该张回到待处理且不落盘。
    // 否则 cancel() 已把条目改回待处理，这里仍会写出输出文件并由 OnJobDone
    // 标成完成，取消后磁盘结果与列表状态不一致（还会留下用户已取消的输出）。
    if (cancel_.load()) {
        job.canceled = true;
        return job;
    }

    // 原子写：QSaveFile 先写临时文件，commit() 时才改名，不会留下半张图
    QSaveFile out(dst);
    if (!out.open(QIODevice::WriteOnly)) {
        job.error = QStringLiteral("无法写入：%1").arg(out.errorString());
        return job;
    }
    if (!r.image.save(&out, fmt.constData())) {
        out.cancelWriting();
        job.error = QStringLiteral("保存失败（%1）").arg(QString::fromLatin1(fmt));
        return job;
    }
    if (!out.commit()) {
        job.error = QStringLiteral("写入未完成：%1").arg(out.errorString());
        return job;
    }

    job.ok = true;
    job.dst = dst;
    job.ms = r.ms;
    return job;
}

void BatchSrVm::Rebuild()
{
    rows_.clear();
    done_ = 0;
    failed_ = 0;
    rows_.reserve(items_.size());
    for (int i = 0; i < items_.size(); ++i) {
        const Item &it = items_.at(i);
        if (it.state == Done)
            ++done_;
        else if (it.state == Failed)
            ++failed_;
        rows_.append(QVariantMap{
            {QStringLiteral("index"), i},
            {QStringLiteral("name"), it.name},
            {QStringLiteral("src"), it.src},
            {QStringLiteral("dst"), it.dst},
            {QStringLiteral("state"), it.state},
            {QStringLiteral("stateName"), StateName(it.state)},
            {QStringLiteral("error"), it.error},
            {QStringLiteral("note"), it.note},
            {QStringLiteral("ms"), it.ms},
        });
    }
    emit changed();
}
