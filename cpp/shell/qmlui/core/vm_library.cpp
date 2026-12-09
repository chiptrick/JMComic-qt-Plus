#include "vm_library.h"

#include <QDir>

#include "appcontext.h"
#include "comicmodel.h"
#include "download_manager.h"
#include "historystore.h"
#include "jm_api.h"
#include "models.h"

LibraryVm &LibraryVm::I()
{
    static LibraryVm vm;
    return vm;
}

LibraryVm::LibraryVm()
{
    favorites_ = new ComicListModel(this);
    watchList_ = new ComicListModel(this);
    Wire();
    RefreshHistory();
}

void LibraryVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::FavoriteFolderListReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, const QString &fid,
                   const QVector<JmFavoriteFolder> &folders, const QString &err) {
                // folder_list 是账号级的：任何一次 /favorite 响应都能刷新收藏夹列表
                // （登录后预热、收藏成功后校准都会顺带发一次 /favorite）。
                if (ok) {
                    QVariantList list;
                    for (const JmFavoriteFolder &f : folders) {
                        list.append(QVariantMap{
                            {QStringLiteral("id"), f.id},
                            {QStringLiteral("name"), f.name},
                        });
                    }
                    folders_ = list;
                    emit foldersChanged();
                }
                // 迟到响应：不是当前收藏夹的列表直接丢（快速切收藏夹会连发两次）
                if (fid != folderId_)
                    return;
                loading_ = false;
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                favoritesTotal_ = total;
                QVector<Comic> list;
                for (const JmComicItem &it : items)
                    list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                favorites_->setComics(list);
                emit stateChanged();
            });

    connect(api, &JmApi::FavoriteFolderOpReady, this,
            [this](bool ok, const QString &msg, const QString &err) {
                folderBusy_ = false;
                const QString op = pendingOp_;
                pendingOp_.clear();
                emit stateChanged();
                if (!ok) {
                    emit toast(err.isEmpty() ? QStringLiteral("操作失败") : err,
                               QStringLiteral("danger"));
                    return;
                }
                QString text = msg;
                if (text.isEmpty()) {
                    if (op == QLatin1String("add"))
                        text = QStringLiteral("收藏夹已创建");
                    else if (op == QLatin1String("del"))
                        text = QStringLiteral("收藏夹已删除");
                    else
                        text = QStringLiteral("已移动");
                }
                emit toast(text, QStringLiteral("success"));
                // 收藏夹结构/归属变了：重拉当前收藏夹（folder_list 一并刷新）
                ReloadCurrentFolder();
            });

    connect(api, &JmApi::WatchListReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int, int page, const QString &err) {
                loading_ = false;
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                QVector<Comic> list;
                for (const JmComicItem &it : items)
                    list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                if (page <= 1)
                    watchList_->setComics(list);
                else
                    watchList_->appendComics(list);
                emit stateChanged();
            });

    connect(&HistoryStore::I(), &HistoryStore::changed, this, &LibraryVm::RefreshHistory);
}

void LibraryVm::RefreshHistory()
{
    history_.clear();
    const QVector<ReadRecord> items = HistoryStore::I().items();
    for (const ReadRecord &r : items) {
        history_.append(QVariantMap{
            {QStringLiteral("albumId"), r.albumId},
            {QStringLiteral("albumTitle"), r.albumTitle},
            {QStringLiteral("chapterId"), r.chapterId},
            {QStringLiteral("chapterName"), r.chapterName},
            {QStringLiteral("at"), r.at},
        });
    }
    emit historyChanged();
}

void LibraryVm::loadFavorites()
{
    if (!UserSession::User().loggedIn) {
        favorites_->clear();
        favoritesTotal_ = 0;
        // 退出登录后不能再留着上一个账号的收藏夹名（否则点上去必然 401）
        if (!folders_.isEmpty()) {
            folders_.clear();
            emit foldersChanged();
        }
        folderId_ = QStringLiteral("0");
        emit stateChanged();
        return;
    }
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

void LibraryVm::ReloadCurrentFolder()
{
    if (!UserSession::User().loggedIn)
        return;
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

void LibraryVm::selectFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    const QString next = fid.isEmpty() ? QStringLiteral("0") : fid;
    if (next == folderId_ && loading_)
        return;
    folderId_ = next;
    loading_ = true;
    error_.clear();
    // 换收藏夹必须先清空：否则会短暂显示上一个收藏夹的作品，
    // 用户会以为"移动成功了"其实只是列表还没回来。
    favorites_->clear();
    emit stateChanged();
    if (!UserSession::User().loggedIn) {
        loading_ = false;
        emit stateChanged();
        return;
    }
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

bool LibraryVm::BeginFolderOp(const QString &op)
{
    if (!UserSession::User().loggedIn) {
        emit toast(QStringLiteral("请先登录"), QStringLiteral("danger"));
        return false;
    }
    // 防连点：一次只允许一个收藏夹写操作在飞
    if (folderBusy_) {
        emit toast(QStringLiteral("上一个操作还没完成"), QStringLiteral("danger"));
        return false;
    }
    folderBusy_ = true;
    pendingOp_ = op;
    emit stateChanged();
    return true;
}

bool LibraryVm::createFolder(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty()) {
        emit toast(QStringLiteral("收藏夹名称不能为空"), QStringLiteral("danger"));
        return false;
    }
    if (!BeginFolderOp(QStringLiteral("add")))
        return false;
    AppContext::I().api()->FavoriteFolderAdd(n);
    return true;
}

bool LibraryVm::deleteFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    if (fid.isEmpty()) {
        emit toast(QStringLiteral("缺少收藏夹"), QStringLiteral("danger"));
        return false;
    }
    if (!BeginFolderOp(QStringLiteral("del")))
        return false;
    // 删掉的是当前正在看的收藏夹：结果回来后要落回「全部」，
    // 否则会一直对着一个已经不存在的 folder_id 发请求。
    if (fid == folderId_)
        folderId_ = QStringLiteral("0");
    AppContext::I().api()->FavoriteFolderDelete(fid);
    return true;
}

bool LibraryVm::moveToFolder(const QString &albumId, const QString &folderId)
{
    const QString aid = albumId.trimmed();
    if (aid.isEmpty())
        return false;
    if (!BeginFolderOp(QStringLiteral("move")))
        return false;
    AppContext::I().api()->FavoriteFolderMove(aid, folderId.trimmed());
    return true;
}

void LibraryVm::loadWatchList()
{
    if (!UserSession::User().loggedIn) {
        watchList_->clear();
        emit stateChanged();
        return;
    }
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FetchWatchList(1);
}

void LibraryVm::reloadLocal()
{
    local_.clear();
    const QString root = DownloadManager::Root();
    QDir dir(root);
    if (dir.exists()) {
        const QStringList albums = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &album : albums) {
            QDir sub(dir.filePath(album));
            const QStringList chapters =
                sub.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            if (chapters.isEmpty())
                continue;
            local_.append(QVariantMap{
                {QStringLiteral("title"), album},
                {QStringLiteral("dir"), sub.absolutePath()},
                {QStringLiteral("chapters"), chapters},
            });
        }
    }
    emit localChanged();
}

void LibraryVm::clearHistory()
{
    // 真正删除落盘数据（旧层只清控件）
    HistoryStore::I().clear();
}

void LibraryVm::setCoverWidth(int w)
{
    favorites_->setCoverWidth(w);
    watchList_->setCoverWidth(w);
}
