#include "vm_nas.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QtConcurrent/QtConcurrentRun>

#include "nas_store.h"

namespace {

// PROPFIND / 下载的结果（工作线程产出，主线程消费）
struct NasListResult
{
    bool ok = false;
    QVector<NasEntry> entries;
    QString error;
};

struct NasDlResult
{
    bool ok = false;
    bool canceled = false;
    QString error;
    QString path;
};

QString HumanSize(qint64 bytes)
{
    if (bytes < 0)
        return QStringLiteral("—");
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    static const char *units[] = {"KB", "MB", "GB", "TB"};
    double v = double(bytes) / 1024.0;
    int u = 0;
    while (v >= 1024.0 && u < 3) {
        v /= 1024.0;
        ++u;
    }
    return QStringLiteral("%1 %2")
        .arg(v < 10 ? QString::number(v, 'f', 1) : QString::number(v, 'f', 0))
        .arg(QLatin1String(units[u]));
}

}  // namespace

NasVm &NasVm::I()
{
    static NasVm vm;
    return vm;
}

NasVm::NasVm() { Rebuild(); }

QStringList NasVm::types() const
{
    return NasStore::Types();
}

QString NasVm::downloadDir() const
{
    return NasStore::DownloadDir();
}

bool NasVm::canGoUp() const
{
    if (!browsing_)
        return false;
    const QString parent = NasStore::ParentUrl(browseUrl_);
    return !parent.isEmpty()
           && parent.startsWith(NasStore::RootUrl(browseNode_), Qt::CaseInsensitive);
}

QString NasVm::transferText() const
{
    if (transferState_ == QLatin1String("running")) {
        if (transferTotal_ > 0)
            return QStringLiteral("正在下载：%1 / %2")
                .arg(HumanSize(transferDone_), HumanSize(transferTotal_));
        return QStringLiteral("正在下载：已收到 %1").arg(HumanSize(transferDone_));
    }
    if (transferState_ == QLatin1String("done"))
        return QStringLiteral("已保存到 %1").arg(transferPath_);
    if (transferState_ == QLatin1String("canceled"))
        return QStringLiteral("已取消下载");
    if (transferState_ == QLatin1String("failed"))
        return transferError_;
    return QString();
}

int NasVm::transferPercent() const
{
    if (transferTotal_ <= 0)
        return transferState_ == QLatin1String("done") ? 100 : 0;
    return int(qBound<qint64>(qint64(0), transferDone_ * 100 / transferTotal_, qint64(100)));
}

bool NasVm::canRetry() const
{
    return !transferring_ && !lastUrl_.isEmpty()
           && (transferState_ == QLatin1String("failed")
               || transferState_ == QLatin1String("canceled"));
}

void NasVm::Rebuild()
{
    nodes_.clear();
    const QVector<NasNode> all = NasStore::Load();
    for (const NasNode &n : all) {
        nodes_.append(QVariantMap{
            {QStringLiteral("id"), n.id},
            {QStringLiteral("name"), n.name},
            {QStringLiteral("type"), n.type},
            {QStringLiteral("typeLabel"), NasStore::TypeLabel(n.type)},
            {QStringLiteral("target"), n.target},
            {QStringLiteral("user"), n.user},
            {QStringLiteral("ok"), n.ok},
            {QStringLiteral("status"), n.status},
            {QStringLiteral("describe"), NasStore::DescribeProbe(n)},
            {QStringLiteral("browsable"), NasStore::SupportsBrowse(n.type)},
            {QStringLiteral("hint"), NasStore::BrowseHint(n.type)},
        });
    }
    emit changed();
}

void NasVm::RebuildEntries()
{
    entries_.clear();
    for (const NasEntry &e : entryVec_) {
        entries_.append(QVariantMap{
            {QStringLiteral("name"), e.name},
            {QStringLiteral("url"), e.url},
            {QStringLiteral("isDir"), e.isDir},
            {QStringLiteral("size"), e.size},
            {QStringLiteral("sizeText"), e.isDir ? QStringLiteral("目录")
                                                 : HumanSize(e.size)},
            {QStringLiteral("modified"), e.modified},
        });
    }
}

void NasVm::reload()
{
    Rebuild();
}

bool NasVm::add(const QString &name, const QString &type, const QString &target,
                const QString &user, const QString &pass)
{
    NasNode n;
    n.name = name.trimmed();
    n.type = type;
    n.target = target.trimmed();
    n.user = user;
    n.pass = pass;
    n.id = QStringLiteral("nas-%1-%2")
               .arg(QDateTime::currentMSecsSinceEpoch())
               .arg(nodes_.size() + 1);

    QString err;
    if (!NasStore::Validate(&n, &err)) {
        error_ = err;
        emit stateChanged();
        return false;
    }
    error_.clear();

    QVector<NasNode> all = NasStore::Load();
    all.append(n);
    if (!NasStore::Save(all, &err)) {
        error_ = err;
        emit stateChanged();
        return false;
    }
    Rebuild();
    emit toast(QStringLiteral("节点已添加"), QStringLiteral("success"));
    return true;
}

bool NasVm::remove(const QString &id)
{
    QVector<NasNode> all = NasStore::Load();
    for (int i = 0; i < all.size(); ++i) {
        if (all.at(i).id == id) {
            all.removeAt(i);
            QString err;
            if (!NasStore::Save(all, &err)) {
                error_ = err;
                emit stateChanged();
                return false;
            }
            // 正在浏览这个节点的话，连会话一起收掉
            if (browsing_ && browseNode_.id == id)
                closeBrowse();
            Rebuild();
            return true;
        }
    }
    return false;
}

void NasVm::probe(const QString &id)
{
    QVector<NasNode> all = NasStore::Load();
    for (const NasNode &n : all) {
        if (n.id != id)
            continue;
        busy_ = true;
        emit stateChanged();
        NasStore::Probe(n, [this, id](const NasNode &result) {
            // 回调在主线程（NasStore::Probe 内部保证），这里直接写回状态
            QVector<NasNode> cur = NasStore::Load();
            for (int i = 0; i < cur.size(); ++i) {
                if (cur.at(i).id == id) {
                    cur[i].ok = result.ok;
                    cur[i].status = result.status;
                }
            }
            QString err;
            NasStore::Save(cur, &err);
            busy_ = false;
            Rebuild();
            emit stateChanged();
        });
        return;
    }
}

// ------------------------------------------------------------------ 浏览

void NasVm::openNode(const QString &id)
{
    const QVector<NasNode> all = NasStore::Load();
    for (const NasNode &n : all) {
        if (n.id != id)
            continue;
        if (!NasStore::SupportsBrowse(n.type)) {
            emit toast(NasStore::BrowseHint(n.type), QStringLiteral("danger"));
            return;
        }
        browseNode_ = n;
        browseUrl_ = NasStore::RootUrl(n);
        entryVec_.clear();
        RebuildEntries();
        browsing_ = true;
        emit browseChanged();
        List();
        return;
    }
}

void NasVm::closeBrowse()
{
    // 让还在飞的列目录结果作废（回来时 seq 已经对不上）
    ++listSeq_;
    browsing_ = false;
    listing_ = false;
    listError_.clear();
    browseUrl_.clear();
    entryVec_.clear();
    RebuildEntries();
    emit browseChanged();
}

void NasVm::refreshDir()
{
    if (!browsing_)
        return;
    List();
}

void NasVm::goUp()
{
    if (!browsing_ || !canGoUp())
        return;
    browseUrl_ = NasStore::ParentUrl(browseUrl_);
    entryVec_.clear();
    RebuildEntries();
    emit browseChanged();
    List();
}

void NasVm::openEntry(int index)
{
    if (!browsing_ || index < 0 || index >= entryVec_.size())
        return;
    const NasEntry e = entryVec_.at(index);
    if (!e.isDir)
        return;
    browseUrl_ = e.url;
    entryVec_.clear();
    RebuildEntries();
    emit browseChanged();
    List();
}

void NasVm::List()
{
    if (!browsing_)
        return;
    const int seq = ++listSeq_;
    listing_ = true;
    listError_.clear();
    emit browseChanged();

    const NasNode node = browseNode_;
    const QString url = browseUrl_;
    auto *watcher = new QFutureWatcher<NasListResult>(this);
    connect(watcher, &QFutureWatcher<NasListResult>::finished, this, [this, watcher, seq] {
        const NasListResult r = watcher->result();
        watcher->deleteLater();
        if (seq != listSeq_)   // 期间已经换目录/退出会话：这份结果作废
            return;
        listing_ = false;
        if (r.ok) {
            entryVec_ = r.entries;
            listError_.clear();
        } else {
            entryVec_.clear();
            listError_ = r.error;
        }
        RebuildEntries();
        emit browseChanged();
    });
    watcher->setFuture(QtConcurrent::run([node, url] {
        NasListResult r;
        r.ok = NasStore::ListDir(node, url, &r.entries, &r.error);
        return r;
    }));
}

// ------------------------------------------------------------------ 下载

bool NasVm::localExists(const QString &name)
{
    const QString dir = NasStore::DownloadDir();
    if (dir.isEmpty())
        return false;
    return QFileInfo::exists(QDir(dir).filePath(NasStore::SafeFileName(name)));
}

void NasVm::download(const QString &name, const QString &url, qint64 size, bool overwrite)
{
    if (transferring_) {
        emit toast(QStringLiteral("已有下载在进行，请等它结束或先取消"), QStringLiteral("danger"));
        return;
    }
    if (!browsing_ || !NasStore::SupportsBrowse(browseNode_.type)) {
        emit toast(QStringLiteral("只有 WebDAV 节点支持下载"), QStringLiteral("danger"));
        return;
    }
    const QString dir = NasStore::DownloadDir();
    if (dir.isEmpty()) {
        emit toast(QStringLiteral("无法创建下载目录，请检查存储权限"), QStringLiteral("danger"));
        return;
    }
    const QString file = NasStore::SafeFileName(name);
    const QString dest = QDir(dir).filePath(file);
    if (!overwrite && QFileInfo::exists(dest)) {
        emit toast(QStringLiteral("本地已有同名文件，请确认覆盖后再下载"), QStringLiteral("danger"));
        return;
    }
    lastName_ = file;
    lastUrl_ = url;
    lastSize_ = size;
    StartDownload(file, url, size, dest);
}

void NasVm::StartDownload(const QString &file, const QString &url, qint64 size,
                          const QString &dest)
{
    cancel_.store(false);
    transferring_ = true;
    transferState_ = QStringLiteral("running");
    transferName_ = file;
    transferPath_ = dest;
    transferError_.clear();
    transferDone_ = 0;
    transferTotal_ = size > 0 ? size : 0;
    emit transferChanged();

    const NasNode node = browseNode_;
    auto *watcher = new QFutureWatcher<NasDlResult>(this);
    connect(watcher, &QFutureWatcher<NasDlResult>::finished, this, [this, watcher] {
        const NasDlResult r = watcher->result();
        watcher->deleteLater();
        transferring_ = false;
        if (r.ok) {
            transferState_ = QStringLiteral("done");
            transferPath_ = r.path;
            transferError_.clear();
            emit transferChanged();
            emit toast(QStringLiteral("下载完成：%1").arg(transferName_),
                       QStringLiteral("success"));
            return;
        }
        if (r.canceled) {
            transferState_ = QStringLiteral("canceled");
            transferError_.clear();
            emit transferChanged();
            emit toast(QStringLiteral("已取消下载：%1").arg(transferName_), QStringLiteral("text"));
            return;
        }
        transferState_ = QStringLiteral("failed");
        transferError_ = r.error;
        emit transferChanged();
        emit toast(QStringLiteral("下载失败：%1").arg(r.error), QStringLiteral("danger"));
    });

    // 进度在工作线程产生，用 queued 调用回主线程刷新（参考 vm_sr.cpp）
    watcher->setFuture(QtConcurrent::run([this, node, url, dest, size] {
        NasDlResult r;
        r.path = dest;
        r.ok = NasStore::Download(
            node, url, dest, size,
            [this](qint64 done, qint64 total) {
                QMetaObject::invokeMethod(
                    this,
                    [this, done, total] {
                        transferDone_ = done;
                        transferTotal_ = total;
                        emit transferChanged();
                    },
                    Qt::QueuedConnection);
            },
            [this] { return cancel_.load(); }, &r.error);
        r.canceled = !r.ok && r.error == QStringLiteral("已取消");
        return r;
    }));
}

void NasVm::cancelDownload()
{
    if (!transferring_)
        return;
    cancel_.store(true);
}

void NasVm::retryDownload()
{
    if (!canRetry())
        return;
    const QString dir = NasStore::DownloadDir();
    if (dir.isEmpty()) {
        emit toast(QStringLiteral("无法创建下载目录，请检查存储权限"), QStringLiteral("danger"));
        return;
    }
    // 重试是对上一次请求的重新执行：临时文件已丢弃，覆盖语义由用户之前的确认覆盖
    StartDownload(lastName_, lastUrl_, lastSize_, QDir(dir).filePath(lastName_));
}
