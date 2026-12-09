#include "vm_downloads.h"

#include "appcontext.h"
#include "download_manager.h"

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

    DownloadManager *dm = AppContext::I().downloads();
    if (dm) {
        connect(dm, &DownloadManager::Changed, this, [this] {
            if (!throttle_.isActive())
                throttle_.start();
        });
        connect(dm, &DownloadManager::TaskFinished, this,
                [this](const QString &, bool ok, const QString &message) {
                    if (!ok && !message.isEmpty())
                        emit toast(message, QStringLiteral("danger"));
                });
    }
    Refresh();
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
