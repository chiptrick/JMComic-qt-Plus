#include "vm_downloads.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QUrl>

#include "appcontext.h"
#include "convert_queue.h"
#include "download_manager.h"
#include "ui_prefs.h"
#include "vm_library.h"

DownloadsVm &DownloadsVm::I()
{
    static DownloadsVm vm;
    return vm;
}

DownloadsVm::DownloadsVm()
{
    throttle_.setSingleShot(true);
    throttle_.setInterval(200);
    connect(&throttle_, &QTimer::timeout, this, &DownloadsVm::Refresh);

    convert_ = new ConvertQueue(this);
    connect(convert_, &ConvertQueue::Changed, this, &DownloadsVm::RefreshConvert);
    connect(convert_, &ConvertQueue::TaskFinished, this,
            [this](const QString &, bool ok, const QString &message) {
                emit toast(message, ok ? QStringLiteral("success") : QStringLiteral("danger"));
            });

    DownloadManager *dm = AppContext::I().downloads();
    if (dm) {
        connect(dm, &DownloadManager::Changed, this, [this] {
            if (!throttle_.isActive())
                throttle_.start();
        });
        connect(dm, &DownloadManager::TaskFinished, this,
                [this](const QString &key, bool ok, const QString &message) {
                    if (!ok && !message.isEmpty())
                        emit toast(message, QStringLiteral("danger"));
                    if (!ok)
                        return;
                    // 下载完成自动转格式：只在用户显式选过格式时才做，
                    // 默认（空）保持「下载即落盘」的原行为。
                    const QString fmt = convertFormat();
                    if (fmt.isEmpty())
                        return;
                    DownloadManager *m = AppContext::I().downloads();
                    if (!m)
                        return;
                    const DownloadTask t = m->Task(key);
                    if (!t.dir.isEmpty())
                        convert_->Enqueue(t.dir, fmt);
                });
    }
    Refresh();
    RefreshConvert();
}

QString DownloadsVm::convertFormat() const
{
    const QString v = UiPrefs::GetString(QStringLiteral("convertFormat")).trimmed().toLower();
    return ConvertQueue::IsSupportedTarget(v) ? v : QString();
}

void DownloadsVm::setConvertFormat(const QString &fmt)
{
    const QString v = fmt.trimmed().toLower();
    if (!v.isEmpty() && !ConvertQueue::IsSupportedTarget(v)) {
        emit toast(QStringLiteral("不支持的转换格式：%1").arg(fmt), QStringLiteral("danger"));
        return;
    }
    UiPrefs::Set(QStringLiteral("convertFormat"), v);
    emit changed();
}

bool DownloadsVm::converting() const
{
    return convert_ && convert_->Busy();
}

void DownloadsVm::Refresh()
{
    tasks_.clear();
    active_ = 0;
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm) {
        emit changed();
        return;
    }
    const QVector<DownloadTask> all = dm->Tasks();
    for (const DownloadTask &t : all) {
        if (t.Active())
            active_ += 1;
        tasks_.append(QVariantMap{
            {QStringLiteral("key"), t.key},
            {QStringLiteral("albumId"), t.albumId},
            {QStringLiteral("albumTitle"), t.albumTitle},
            {QStringLiteral("chapterId"), t.chapterId},
            {QStringLiteral("chapterName"), t.chapterName},
            {QStringLiteral("author"), t.author},
            {QStringLiteral("dir"), t.dir},
            {QStringLiteral("total"), t.total},
            {QStringLiteral("done"), t.done},
            {QStringLiteral("failed"), t.failed},
            {QStringLiteral("percent"), t.Percent()},
            {QStringLiteral("state"), int(t.state)},
            {QStringLiteral("stateName"), t.StateName()},
            {QStringLiteral("error"), t.error},
            {QStringLiteral("active"), t.Active()},
        });
    }
    emit changed();
}

void DownloadsVm::RefreshConvert()
{
    convertTasks_.clear();
    if (convert_) {
        const QVector<ConvertQueue::Task> all = convert_->Tasks();
        for (const ConvertQueue::Task &t : all) {
            convertTasks_.append(QVariantMap{
                {QStringLiteral("id"), t.id},
                {QStringLiteral("dir"), t.dir},
                {QStringLiteral("toFmt"), t.toFmt},
                {QStringLiteral("total"), t.total},
                {QStringLiteral("done"), t.done},
                {QStringLiteral("failed"), t.failed},
                {QStringLiteral("state"), int(t.state)},
                {QStringLiteral("error"), t.error},
            });
        }
    }
    emit changed();
}

void DownloadsVm::pause(const QString &key) { AppContext::I().downloads()->Pause(key); }
void DownloadsVm::resume(const QString &key) { AppContext::I().downloads()->Resume(key); }
void DownloadsVm::retry(const QString &key) { AppContext::I().downloads()->Retry(key); }

void DownloadsVm::remove(const QString &key, bool deleteFiles)
{
    AppContext::I().downloads()->Remove(key, deleteFiles);
    Refresh();
}

void DownloadsVm::pauseAll() { AppContext::I().downloads()->PauseAll(); }
void DownloadsVm::resumeAll() { AppContext::I().downloads()->ResumeAll(); }

void DownloadsVm::removeMany(const QStringList &keys, bool deleteFiles)
{
    DownloadManager *dm = AppContext::I().downloads();
    for (const QString &k : keys)
        dm->Remove(k, deleteFiles);
    Refresh();
    emit toast(QStringLiteral("已移除 %1 个任务").arg(keys.size()), QStringLiteral("text"));
}

void DownloadsVm::copyAlbumId(const QString &key)
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm)
        return;
    const DownloadTask t = dm->Task(key);
    if (t.albumId.isEmpty()) {
        emit toast(QStringLiteral("这条任务没有作品 ID"), QStringLiteral("danger"));
        return;
    }
    QGuiApplication::clipboard()->setText(t.albumId);
    emit toast(QStringLiteral("已复制作品 ID：%1").arg(t.albumId), QStringLiteral("success"));
}

bool DownloadsVm::openDir(const QString &key)
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm)
        return false;
    const DownloadTask t = dm->Task(key);
    if (t.dir.isEmpty() || !QFileInfo::exists(t.dir)) {
        emit toast(QStringLiteral("目录不存在（可能还没开始下载）"), QStringLiteral("danger"));
        return false;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(t.dir));
}

bool DownloadsVm::importToLibrary(const QString &key)
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm)
        return false;
    const DownloadTask t = dm->Task(key);
    if (t.dir.isEmpty()) {
        emit toast(QStringLiteral("这条任务没有落盘目录"), QStringLiteral("danger"));
        return false;
    }
    const QString albumDir = QFileInfo(t.dir).absolutePath();
    const QString root = QDir(DownloadManager::Root()).absolutePath();
    // 已经在下载根里：本地库本来就扫得到，再复制一份等于翻倍占盘。
    // 这时只登记成本地收藏并刷新扫描。
    if (albumDir.startsWith(root)) {
        LibraryVm::I().addLocalFavorite(t.albumId, t.albumTitle, t.author, t.coverUrl, albumDir,
                                        QString());
        LibraryVm::I().reloadLocal();
        emit toast(QStringLiteral("已登记到本地库：%1").arg(t.albumTitle), QStringLiteral("success"));
        return true;
    }
    // 根外（用户换过下载目录）：整本复制进来
    return LibraryVm::I().importDir(albumDir);
}

QString DownloadsVm::enqueueConvert(const QString &key, const QString &fmt)
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm || !convert_)
        return QString();
    const DownloadTask t = dm->Task(key);
    if (t.dir.isEmpty()) {
        emit toast(QStringLiteral("这条任务没有落盘目录"), QStringLiteral("danger"));
        return QString();
    }
    const QString f = fmt.trimmed().isEmpty() ? convertFormat() : fmt.trimmed().toLower();
    if (!ConvertQueue::IsSupportedTarget(f)) {
        emit toast(QStringLiteral("请先选择转换格式（png / webp）"), QStringLiteral("danger"));
        return QString();
    }
    const QString id = convert_->Enqueue(t.dir, f);
    if (id.isEmpty())
        emit toast(QStringLiteral("目录里没有可转换的图片"), QStringLiteral("danger"));
    return id;
}

void DownloadsVm::cancelConvert(const QString &id)
{
    if (convert_)
        convert_->Cancel(id);
}

void DownloadsVm::clearFinishedConverts()
{
    if (convert_)
        convert_->ClearFinished();
}
