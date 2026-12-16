#include "vm_reader.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImage>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include "app_paths.h"
#include "cache_path.h"
#include "historystore.h"
#include "appcontext.h"
#include "download_manager.h"
#include "jm_api.h"
#include "jm_webp.h"
#include "models.h"
#include "page_loader.h"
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

// 模型名里有空格和中文，落文件名时只留安全字符
QString SafeToken(const QString &in)
{
    QString out;
    out.reserve(in.size());
    for (const QChar c : in) {
        if (c.isLetterOrNumber() && c.unicode() < 128)
            out.append(c);
        else
            out.append(QLatin1Char('_'));
    }
    while (out.startsWith(QLatin1Char('_')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("model") : out.left(40);
}

// 读图：Qt 安装包不带 qwebp 插件，本地目录 / 导入的 zip 里常有 webp，
// 直接 QImage(path) 会整页判成"解码失败"（批量超分走的是同一套回退）。
QImage DecodeImage(const QString &path)
{
    QImage img;
    if (img.load(path))
        return img;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray data = f.readAll();
        if (JmWebp::IsWebp(data))
            img = JmWebp::Decode(data);
    }
    return img;
}

}  // namespace

ReaderVm &ReaderVm::I()
{
    static ReaderVm vm;
    return vm;
}

ReaderVm::ReaderVm()
{
    LoadPrefs();
    srWatcher_ = new QFutureWatcher<SrJob>(this);
    connect(srWatcher_, &QFutureWatcher<SrJob>::finished, this, &ReaderVm::OnSrFinished);
    RefreshSrState();
    Wire();
}

void ReaderVm::LoadPrefs()
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    mode_ = qBound(0, s.value(QStringLiteral("reader/mode"), 1).toInt(), 8);
    zoom_ = qBound(20, s.value(QStringLiteral("reader/zoom"), 100).toInt(), 500);
    autoSr_ = s.value(QStringLiteral("reader/autoSr"), false).toBool();
    turnMs_ = qBound(500, s.value(QStringLiteral("reader/turnMs"), 5000).toInt(), 120000);
    scrollStep_ = qBound(1, s.value(QStringLiteral("reader/scrollStep"), 20).toInt(), 400);
    scrollMs_ = qBound(16, s.value(QStringLiteral("reader/scrollMs"), 100).toInt(), 2000);
    brightness_ = qBound(10, s.value(QStringLiteral("reader/brightness"), 100).toInt(), 100);
    nightFilter_ = s.value(QStringLiteral("reader/nightFilter"), false).toBool();
    // 帮助浮层：默认每次进入都提示；只有用户勾了「不再提示」才落 true。
    // 用 QSettings 的 toBool 读回，脏值按 false 处理（宁可多提示一次）。
    helpShown_ = s.value(QStringLiteral("reader/helpShown"), false).toBool();
}

void ReaderVm::SavePref(const QString &key, const QVariant &value)
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    s.setValue(key, value);
}

void ReaderVm::Wire()
{
    PageLoader *loader = AppContext::I().pages();
    JmApi *api = AppContext::I().api();
    if (!loader)
        return;

    // 跨章节连续阅读：/chapter 的 series 给出同本子的其它章节。
    // 只认当前章节的响应（切章时旧的 series 晚到会把章节列表换成上一本/上一章的）。
    if (api) {
        connect(api, &JmApi::ChapterReady, this,
                [this](bool ok, const JmChapterDetail &ch, const QString &) {
                    if (!ok || ch.id.isEmpty() || ch.id != chapterId_)
                        return;
                    QVariantList list;
                    int current = -1;
                    for (const JmChapter &c : ch.siblings) {
                        if (c.id.isEmpty())
                            continue;
                        if (c.id == ch.id)
                            current = int(list.size());
                        list.append(QVariantMap{
                            {QStringLiteral("id"), c.id},
                            {QStringLiteral("name"), c.name},
                            // 显示名走 ComicFacts::ChapterTitle：接口 name 常为空串。
                            {QStringLiteral("title"),
                             ComicFacts::ChapterTitle(int(list.size()), c.name)},
                        });
                    }
                    // 单章节作品：series 为空时至少把当前章放进去，
                    // 否则界面的「上/下一章」永远不可用且没有任何章节信息。
                    if (list.isEmpty()) {
                        current = 0;
                        list.append(QVariantMap{
                            {QStringLiteral("id"), ch.id},
                            {QStringLiteral("name"), ch.name},
                            {QStringLiteral("title"), ComicFacts::ChapterTitle(0, ch.name)},
                        });
                    }
                    // series 里没有当前章（服务端偶尔会漏）：补一个，否则章节列表
                    // 会缺少「正在读的这一章」，上/下一章的定位也会错位。
                    if (current < 0) {
                        current = int(list.size());
                        list.append(QVariantMap{
                            {QStringLiteral("id"), ch.id},
                            {QStringLiteral("name"), ch.name},
                            {QStringLiteral("title"),
                             ComicFacts::ChapterTitle(int(list.size()), ch.name)},
                        });
                    }
                    chapters_ = list;
                    chapterIndex_ = current;
                    emit chaptersChanged();
                });
    }

    connect(loader, &PageLoader::Progress, this, [this](int done, int total) {
        done_ = done;
        total_ = total;
        emit stateChanged();
    });

    connect(loader, &PageLoader::PageReady, this, [this](int index, int total, const QString &path) {
        total_ = total;
        if (pages_.size() < total)
            pages_.resize(total);
        pages_[index] = path;
        SyncSrSize();
        // done_ 只由 Progress 维护：缓存命中的页在 StartImages 里先报 Progress(done,total)
        // 再补发 PageReady，这里再 +=1 会重复计数（done 超过 total）。
        emit pagesChanged();
        emit stateChanged();
        // 自动超分：页一到货就排队（当前页由 noteCurrentPage 提到队首）
        if (!path.isEmpty())
            EnqueueAuto(index);
    });

    connect(loader, &PageLoader::Finished, this,
            [this](bool ok, const QString &, const QStringList &files, const QString &err) {
                loading_ = false;
                if (!ok) {
                    // 整章失败：页表/占位与进度一并收口，不留空槽位或上一章的计数
                    pages_.clear();
                    total_ = 0;
                    done_ = 0;
                    error_ = err;
                    SyncSrSize();
                    emit pagesChanged();
                    emit stateChanged();
                    return;
                }
                error_.clear();
                // files 只含成功页：失败页的空串占位在这里被摘掉（列表紧凑化）
                pages_ = files;
                total_ = int(files.size());
                done_ = total_;
                SyncSrSize();
                emit pagesChanged();
                emit stateChanged();
                if (autoSr_) {
                    for (int i = 0; i < pages_.size(); ++i)
                        EnqueueAuto(i);
                }
            });
}

void ReaderVm::open(const QString &chapterId, const QString &label)
{
    if (chapterId.isEmpty())
        return;
    ResetSr();
    chapterId_ = chapterId;
    label_ = label;
    // 在线章节不是「全部阅读」，清掉本地章节状态
    localChapters_.clear();
    localChapterStarts_.clear();
    localChapterIndex_ = -1;
    // 章节列表要等这一章的 /chapter 回来才有；先清空，避免界面显示上一本/上一章的
    chapters_.clear();
    chapterIndex_ = -1;
    emit chaptersChanged();
    pages_.clear();
    total_ = 0;
    done_ = 0;
    error_.clear();
    loading_ = true;
    SyncSrSize();
    emit srPathsChanged();
    emit pagesChanged();
    emit stateChanged();
    AppContext::I().pages()->Load(chapterId, label);
}

void ReaderVm::openLocal(const QString &dir)
{
    QDir d(dir);
    QStringList files;
    const QStringList names = d.entryList(QDir::Files, QDir::Name);
    for (const QString &n : names) {
        const QString ext = QFileInfo(n).suffix().toLower();
        if (ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")
            || ext == QLatin1String("png") || ext == QLatin1String("webp")
            || ext == QLatin1String("bmp") || ext == QLatin1String("gif"))
            files << d.filePath(n);
    }
    ResetSr();
    // 本地阅读也要作废在途的在线章节加载：旧 ChapterReady/页回调晚到会把本地
    // 页表/错误态覆盖掉（换成本地阅读后不能再出现在线 Finished 污染）。
    if (PageLoader *loader = AppContext::I().pages())
        loader->Cancel();
    chapterId_.clear();
    chapters_.clear();
    chapterIndex_ = -1;
    localChapters_.clear();
    localChapterStarts_.clear();
    localChapterIndex_ = -1;
    label_ = QFileInfo(dir).fileName();
    pages_ = files;
    total_ = int(files.size());
    done_ = total_;
    error_ = files.isEmpty() ? QStringLiteral("这个目录里没有可读的图片") : QString();
    loading_ = false;
    SyncSrSize();
    emit srPathsChanged();
    emit pagesChanged();
    emit stateChanged();
    if (autoSr_) {
        for (int i = 0; i < pages_.size(); ++i)
            EnqueueAuto(i);
    }
}

void ReaderVm::openLocalMany(const QVariantList &dirs)
{
    QStringList files;
    QVariantList chapters;
    QVector<int> starts;
    for (const QVariant &v : dirs) {
        const QVariantMap m = v.toMap();
        const QString dir = m.value(QStringLiteral("dir")).toString();
        if (dir.isEmpty())
            continue;
        QDir d(dir);
        if (!d.exists())
            continue;
        const QStringList names = d.entryList(QDir::Files, QDir::Name);
        QStringList chapterFiles;
        for (const QString &n : names) {
            const QString ext = QFileInfo(n).suffix().toLower();
            if (ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")
                || ext == QLatin1String("png") || ext == QLatin1String("webp")
                || ext == QLatin1String("bmp") || ext == QLatin1String("gif"))
                chapterFiles << d.filePath(n);
        }
        // 空章节目录直接跳过：不能让界面出现一个点了没反应 / 跳到别处的章节
        if (chapterFiles.isEmpty())
            continue;
        chapters.append(QVariantMap{
            {QStringLiteral("dir"), dir},
            {QStringLiteral("name"), m.value(QStringLiteral("name")).toString()},
        });
        starts.append(int(files.size()));
        files << chapterFiles;
    }

    ResetSr();
    if (PageLoader *loader = AppContext::I().pages())
        loader->Cancel();
    chapterId_.clear();
    chapters_.clear();
    chapterIndex_ = -1;
    localChapters_ = chapters;
    localChapterStarts_ = starts;
    localChapterIndex_ = chapters.isEmpty() ? -1 : 0;
    label_ = chapters.isEmpty() ? QStringLiteral("本地") : QStringLiteral("全部阅读");
    pages_ = files;
    total_ = int(files.size());
    done_ = total_;
    error_ = files.isEmpty() ? QStringLiteral("这些目录里没有可读的图片") : QString();
    loading_ = false;
    SyncSrSize();
    emit srPathsChanged();
    emit pagesChanged();
    emit stateChanged();
    if (autoSr_) {
        for (int i = 0; i < pages_.size(); ++i)
            EnqueueAuto(i);
    }
}

int ReaderVm::jumpToLocalChapter(int chapterIndex)
{
    if (chapterIndex < 0 || chapterIndex >= localChapterStarts_.size())
        return -1;
    localChapterIndex_ = chapterIndex;
    currentPage_ = localChapterStarts_.at(chapterIndex);
    emit stateChanged();
    return currentPage_;
}

void ReaderVm::recordRead(const QString &albumId, const QString &albumTitle,
                          const QString &chapterId, const QString &chapterName)
{
    if (chapterId.isEmpty())
        return;
    ReadRecord r;
    r.albumId = albumId;
    r.albumTitle = albumTitle;
    r.chapterId = chapterId;
    r.chapterName = chapterName;
    r.at = QDateTime::currentSecsSinceEpoch();
    HistoryStore::I().add(r);
}

void ReaderVm::close()
{
    AppContext::I().pages()->Cancel();
    loading_ = false;
    ResetSr();
    emit srPathsChanged();
    emit srStateChanged();
    emit stateChanged();
}

void ReaderVm::setMode(int m)
{
    m = qBound(0, m, 8);
    if (m == mode_)
        return;
    mode_ = m;
    SavePref(QStringLiteral("reader/mode"), m);
    emit prefsChanged();
}

void ReaderVm::setZoom(int percent)
{
    percent = qBound(20, percent, 500);
    if (percent == zoom_)
        return;
    zoom_ = percent;
    SavePref(QStringLiteral("reader/zoom"), percent);
    emit prefsChanged();
}

void ReaderVm::setAutoSr(bool on)
{
    if (on == autoSr_)
        return;
    autoSr_ = on;
    SavePref(QStringLiteral("reader/autoSr"), on);
    emit prefsChanged();
    if (on) {
        // 打开开关时把已经到货的页补上（当前页优先）
        RefreshSrState();
        if (!srAvailable_) {
            emit srToast(QStringLiteral("超分不可用：%1").arg(srReason_),
                         QStringLiteral("danger"));
            return;
        }
        for (int i = 0; i < pages_.size(); ++i)
            EnqueueAuto(i);
        if (currentPage_ >= 0 && currentPage_ < pages_.size())
            noteCurrentPage(currentPage_);
    } else {
        // 关掉自动超分：清空排队，已超分的页保持现状（用户可再手动取消）
        srQueue_.clear();
        emit srStateChanged();
    }
}

void ReaderVm::setTurnMs(int ms)
{
    ms = qBound(500, ms, 120000);
    if (ms == turnMs_)
        return;
    turnMs_ = ms;
    SavePref(QStringLiteral("reader/turnMs"), ms);
    emit prefsChanged();
}

void ReaderVm::setScrollStep(int px)
{
    px = qBound(1, px, 400);
    if (px == scrollStep_)
        return;
    scrollStep_ = px;
    SavePref(QStringLiteral("reader/scrollStep"), px);
    emit prefsChanged();
}

void ReaderVm::setScrollMs(int ms)
{
    ms = qBound(16, ms, 2000);
    if (ms == scrollMs_)
        return;
    scrollMs_ = ms;
    SavePref(QStringLiteral("reader/scrollMs"), ms);
    emit prefsChanged();
}

void ReaderVm::setBrightness(int percent)
{
    percent = qBound(10, percent, 100);
    if (percent == brightness_)
        return;
    brightness_ = percent;
    SavePref(QStringLiteral("reader/brightness"), percent);
    emit prefsChanged();
}

void ReaderVm::setNightFilter(bool on)
{
    if (on == nightFilter_)
        return;
    nightFilter_ = on;
    SavePref(QStringLiteral("reader/nightFilter"), on);
    emit prefsChanged();
}

void ReaderVm::setHelpShown(bool shown)
{
    if (shown == helpShown_)
        return;
    helpShown_ = shown;
    SavePref(QStringLiteral("reader/helpShown"), shown);
    emit prefsChanged();
}

// ============================================================ 跨章节

bool ReaderVm::openChapterAt(int index)
{
    if (index < 0 || index >= chapters_.size())
        return false;
    const QVariantMap m = chapters_.at(index).toMap();
    const QString id = m.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return false;
    // open() 会清空章节列表（等这一章的 /chapter 回来重建），
    // 所以这里不预设 chapterIndex_，否则会被 open() 立刻清掉。
    const QString title = m.value(QStringLiteral("title")).toString();
    open(id, title.isEmpty() ? m.value(QStringLiteral("name")).toString() : title);
    return true;
}

bool ReaderVm::openPrevChapter()
{
    // chapterIndex_ < 0 = 章节列表还没回来（或刚换章），此时不能拿 -1+1 去重开第一章
    if (chapterIndex_ <= 0)
        return false;
    return openChapterAt(chapterIndex_ - 1);
}

bool ReaderVm::openNextChapter()
{
    if (chapterIndex_ < 0)
        return false;
    return openChapterAt(chapterIndex_ + 1);
}

// ============================================================ 图片动作

bool ReaderVm::copyImage(int index)
{
    if (index < 0 || index >= pages_.size() || pages_.at(index).isEmpty()) {
        emit srToast(QStringLiteral("当前页还没有图片"), QStringLiteral("text"));
        return false;
    }
    const QImage img = DecodeImage(pages_.at(index));
    if (img.isNull()) {
        emit srToast(QStringLiteral("当前页图片解码失败"), QStringLiteral("danger"));
        return false;
    }
    QClipboard *clip = QGuiApplication::clipboard();
    if (!clip) {
        emit srToast(QStringLiteral("剪贴板不可用"), QStringLiteral("danger"));
        return false;
    }
    clip->setImage(img);
    emit srToast(QStringLiteral("已复制到剪贴板"), QStringLiteral("success"));
    return true;
}

bool ReaderVm::saveImage(int index)
{
    if (index < 0 || index >= pages_.size() || pages_.at(index).isEmpty()) {
        emit srToast(QStringLiteral("当前页还没有图片"), QStringLiteral("text"));
        return false;
    }
    const QString src = pages_.at(index);
    // 另存到下载根目录下的 saved/：跟着用户设的下载目录走，不另造一个目录
    const QString dir = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
    if (!QFileInfo::exists(dir) && !QDir().mkpath(dir)) {
        emit srToast(QStringLiteral("保存目录不可写"), QStringLiteral("danger"));
        return false;
    }
    const QString base = ChapterKey();
    // 保存文件名只保留 SafeToken 白名单字符（ASCII 字母数字），不含路径分隔符：
    // dst 始终是 <下载根>/saved 下的直接文件，后续 QFile::remove 不会越出受管目录。
    QString suffix = SafeToken(QFileInfo(src).suffix()).toLower();
    if (suffix == QLatin1String("model"))
        suffix = QStringLiteral("jpg");
    const QString name = QStringLiteral("%1_p%2.%3")
                             .arg(SafeToken(base).left(24))
                             .arg(index + 1, 3, 10, QLatin1Char('0'))
                             .arg(suffix);
    const QString dst = QDir(dir).filePath(name);
    QFile::remove(dst);
    if (!QFile::copy(src, dst)) {
        emit srToast(QStringLiteral("保存失败：%1").arg(dst), QStringLiteral("danger"));
        return false;
    }
    emit srToast(QStringLiteral("已保存到 %1").arg(dst), QStringLiteral("success"));
    return true;
}

// ============================================================ 超分

void ReaderVm::refreshSr()
{
    RefreshSrState();
}

bool ReaderVm::srActive(int index) const
{
    return index >= 0 && index < srPaths_.size() && !srPaths_.at(index).isEmpty();
}

bool ReaderVm::srPending(int index) const
{
    return srPending_.contains(index) || srQueue_.contains(index);
}

bool ReaderVm::srAnyActive() const
{
    if (srRunning_ || !srQueue_.isEmpty())
        return true;
    for (const QString &p : srPaths_) {
        if (!p.isEmpty())
            return true;
    }
    return false;
}

void ReaderVm::toggleSr(int index)
{
    if (index < 0 || index >= pages_.size())
        return;
    // 已开（或已排队）→ 取消，回到原图
    if (srWanted_.contains(index)) {
        srWanted_.remove(index);
        srQueue_.removeAll(index);
        if (index < srPaths_.size())
            srPaths_[index].clear();
        emit srPathsChanged();
        emit srChanged(index);
        emit srStateChanged();
        emit srToast(QStringLiteral("已取消该页超分"), QStringLiteral("text"));
        return;
    }
    RefreshSrState();
    if (!srAvailable_) {
        emit srToast(QStringLiteral("超分不可用：%1").arg(srReason_), QStringLiteral("danger"));
        return;
    }
    if (pages_.at(index).isEmpty()) {
        emit srToast(QStringLiteral("当前页还没有图片"), QStringLiteral("text"));
        return;
    }
    srWanted_.insert(index);
    StartSr(index, true);
}

void ReaderVm::cancelSrAll()
{
    if (srWanted_.isEmpty() && srQueue_.isEmpty() && !srRunning_)
        return;
    ResetSr();
    emit srPathsChanged();
    emit srChanged(-1);
    emit srStateChanged();
    emit srToast(QStringLiteral("已取消超分，恢复原图"), QStringLiteral("text"));
}

void ReaderVm::noteCurrentPage(int index)
{
    currentPage_ = index;
    // 本地全部阅读：按页序反推当前所在章节，界面章节列表据此高亮
    if (!localChapterStarts_.isEmpty()) {
        int chapter = 0;
        for (int i = 0; i < localChapterStarts_.size(); ++i) {
            if (localChapterStarts_.at(i) <= index)
                chapter = i;
            else
                break;
        }
        if (chapter != localChapterIndex_) {
            localChapterIndex_ = chapter;
            emit stateChanged();
        }
    }
    if (!autoSr_)
        return;
    if (index < 0 || index >= pages_.size() || pages_.at(index).isEmpty())
        return;
    if (srActive(index) || srPending_.contains(index))
        return;
    srWanted_.insert(index);
    if (srRunning_) {
        // 当前页插到队首：正在跑的那页跑完就轮到它
        srQueue_.removeAll(index);
        srQueue_.prepend(index);
        return;
    }
    StartSr(index, false);
}

void ReaderVm::RefreshSrState()
{
    QString why;
    const bool ok = SrEngine::CanAttempt(&why);
    const QString model = ok ? SrEngine::CurrentModel() : QString();
    int scale = 0;
    if (!model.isEmpty()) {
        // CurrentScale() 会去抢引擎锁（推理期间长时间被占），界面线程不能用；
        // 标称倍数从声明表里查，不碰会话。
        const QVector<SrEngine::ModelInfo> declared = SrEngine::DeclaredModels();
        for (const SrEngine::ModelInfo &m : declared) {
            if (m.name == model) {
                scale = m.scale;
                break;
            }
        }
        if (scale <= 0)
            scale = 2;
    }
    const bool changedState = ok != srAvailable_ || why != srReason_ || model != srModel_
        || scale != srScale_;
    srAvailable_ = ok;
    srReason_ = why;
    srModel_ = model;
    srScale_ = scale;
    if (changedState)
        emit srStateChanged();
}

void ReaderVm::SyncSrSize()
{
    if (srPaths_.size() != pages_.size())
        srPaths_.resize(pages_.size());
}

void ReaderVm::ResetSr()
{
    ++srGeneration_;
    if (srCancel_)
        srCancel_->store(true);
    srCancel_.reset();
    srQueue_.clear();
    srWanted_.clear();
    srPending_.clear();
    srPaths_.clear();
    // 在途任务还没回来时不能把 srRunning_ 清掉：srWatcher_ 只有一份，提前放行会让
    // 下一次 StartSr 顶掉在途 future（旧任务的 finished 丢失、两个推理并发抢引擎锁）。
    // 已置取消标志，任务在 tile 之间就会收手；OnSrFinished 按 generation 丢弃结果后
    // 再把 srRunning_ 收口并放行队列。
    if (!srWatcher_ || !srWatcher_->isRunning()) {
        srRunning_ = false;
        srJobPage_ = -1;
    }
}

void ReaderVm::EnqueueAuto(int index)
{
    if (!autoSr_)
        return;
    if (index < 0 || index >= pages_.size() || pages_.at(index).isEmpty())
        return;
    if (srActive(index) || srPending_.contains(index) || srQueue_.contains(index))
        return;
    srWanted_.insert(index);
    if (srRunning_) {
        srQueue_.enqueue(index);
        return;
    }
    StartSr(index, false);
}

void ReaderVm::PumpSr()
{
    while (!srQueue_.isEmpty()) {
        const int next = srQueue_.dequeue();
        if (!srWanted_.contains(next))
            continue;
        if (next < 0 || next >= pages_.size() || pages_.at(next).isEmpty())
            continue;
        if (srActive(next) || srPending_.contains(next))
            continue;
        StartSr(next, false);
        return;
    }
}

void ReaderVm::StartSr(int index, bool manual)
{
    if (index < 0 || index >= pages_.size())
        return;
    if (srPending_.contains(index))
        return;
    const QString src = pages_.value(index);
    if (src.isEmpty()) {
        srWanted_.remove(index);
        emit srToast(QStringLiteral("当前页还没有图片"), QStringLiteral("text"));
        return;
    }
    if (srRunning_) {
        // 一次只跑一页：ORT 会话内部串行，并发只会互相拖慢
        if (!srQueue_.contains(index))
            srQueue_.enqueue(index);
        return;
    }
    RefreshSrState();
    if (!srAvailable_) {
        srWanted_.remove(index);
        emit srToast(QStringLiteral("超分不可用：%1").arg(srReason_), QStringLiteral("danger"));
        return;
    }

    srPending_.insert(index);
    srRunning_ = true;
    srJobPage_ = index;
    srCancel_ = std::make_shared<std::atomic_bool>(false);
    const int generation = srGeneration_;
    const std::shared_ptr<std::atomic_bool> cancel = srCancel_;
    const QString chapterKey = ChapterKey();
    // 模型 / 倍数 / 缓存目录都在 UI 线程定好再交给 worker：
    // 目录解析要读 ui.ini（QSettings），缓存键也必须和菜单里显示的模型一致。
    const QString model = srModel_;
    const int scale = srScale_ > 0 ? srScale_ : 2;
    const QString dir = SrCacheDir();
    emit srStateChanged();
    // 自动超分会连着跑几十页，只在手动发起时提示「处理中」，避免刷屏
    if (manual)
        emit srToast(QStringLiteral("第 %1 页超分处理中…").arg(index + 1), QStringLiteral("text"));

    // 解码 + 推理 + 落盘全在工作线程：UI 线程只等一个 finished 信号。
    srWatcher_->setFuture(QtConcurrent::run([src, index, generation, manual, cancel, chapterKey,
                                              model, scale, dir]() -> SrJob {
        SrJob job;
        job.index = index;
        job.generation = generation;
        job.manual = manual;

        const QFileInfo fi(src);
        if (!fi.exists()) {
            job.error = QStringLiteral("图片文件不存在");
            return job;
        }
        if (model.isEmpty()) {
            job.error = QStringLiteral("没有可用模型");
            return job;
        }
        if (dir.isEmpty()) {
            job.error = QStringLiteral("缓存目录不可写");
            return job;
        }
        job.model = model;
        job.scale = scale;

        // 缓存键：章节 + 页序 + 模型 + 倍数（源文件大小/时间参与哈希，页面重下后自动作废）
        const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6")
                                .arg(chapterKey, QString::number(index + 1), model,
                                     QString::number(scale))
                                .arg(QString::number(fi.size()),
                                     QString::number(fi.lastModified().toSecsSinceEpoch()));
        const QString digest =
            QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1)
                                    .toHex()
                                    .left(10));
        const QString out = QDir(dir).filePath(
            QStringLiteral("%1_p%2_%3_%4x_%5.jpg")
                .arg(SafeToken(chapterKey).left(24))
                .arg(index + 1, 3, 10, QLatin1Char('0'))
                .arg(SafeToken(model), QString::number(scale), digest));
        if (QFileInfo::exists(out)) {
            job.ok = true;
            job.path = out;
            return job;
        }

        const QImage img = DecodeImage(src);
        if (img.isNull()) {
            job.error = QStringLiteral("当前页图片解码失败");
            return job;
        }
        const SrEngine::Result r = SrEngine::UpscaleEx(img, model, nullptr, cancel.get());
        if (cancel->load()) {
            job.error = QStringLiteral("已取消");
            return job;
        }
        if (r.image.isNull()) {
            job.error = r.error.isEmpty() ? QStringLiteral("超分失败") : r.error;
            return job;
        }
        job.ms = r.ms;
        // 先写临时文件再改名：界面不会读到写了一半的图
        const QString tmp = out + QStringLiteral(".part");
        if (!r.image.save(tmp, "JPG", 92)) {
            QFile::remove(tmp);
            job.error = QStringLiteral("超分结果写入缓存失败");
            return job;
        }
        QFile::remove(out);
        if (!QFile::rename(tmp, out)) {
            QFile::remove(tmp);
            job.error = QStringLiteral("超分结果写入缓存失败");
            return job;
        }
        job.ok = true;
        job.path = out;
        return job;
    }));
}

void ReaderVm::OnSrFinished()
{
    const SrJob job = srWatcher_->result();
    srRunning_ = false;
    srJobPage_ = -1;
    if (job.index >= 0)
        srPending_.remove(job.index);

    // 换章 / 关闭 / 取消之后回来的结果一律丢弃（缓存文件留在磁盘上，下次可复用）
    if (job.generation == srGeneration_ && job.index >= 0 && job.index < pages_.size()) {
        if (job.ok && srWanted_.contains(job.index)) {
            SyncSrSize();
            srPaths_[job.index] = job.path;
            emit srPathsChanged();
            emit srChanged(job.index);
            qInfo("sr: applied page=%d model=%s scale=%d %.0fms -> %s", job.index + 1,
                  qPrintable(job.model), job.scale, job.ms, qPrintable(job.path));
            if (job.manual) {
                emit srToast(QStringLiteral("第 %1 页超分完成 · %2× · %3ms")
                                 .arg(job.index + 1)
                                 .arg(job.scale)
                                 .arg(job.ms, 0, 'f', 0),
                             QStringLiteral("success"));
            }
        } else if (!job.ok) {
            srWanted_.remove(job.index);
            emit srChanged(job.index);
            qWarning("sr: page=%d failed: %s", job.index + 1, qPrintable(job.error));
            // 失败一律如实报出来（模型/后端不可用、显存不足、图片过大……）
            emit srToast(QStringLiteral("第 %1 页超分失败：%2")
                             .arg(job.index + 1)
                             .arg(job.error),
                         QStringLiteral("danger"));
        }
    }
    emit srStateChanged();
    PumpSr();
}

QString ReaderVm::ChapterKey() const
{
    if (!chapterId_.isEmpty())
        return chapterId_;
    if (!pages_.isEmpty())
        return QFileInfo(pages_.first()).absolutePath();
    return QStringLiteral("reader");
}

QString ReaderVm::SrCacheDir()
{
    // 首选应用缓存根（跟随设置页的「缓存目录」）；不可写时退回系统临时目录。
    // 两种都不可写才报错——超分结果没地方放，就不该假装成功。
    QStringList roots;
    roots << CachePath::Root();
    roots << QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    for (const QString &root : roots) {
        if (root.isEmpty())
            continue;
        const QString dir = QDir(root).filePath(QStringLiteral("sr"));
        if (QFileInfo::exists(dir) || QDir().mkpath(dir))
            return dir;
    }
    return QString();
}
