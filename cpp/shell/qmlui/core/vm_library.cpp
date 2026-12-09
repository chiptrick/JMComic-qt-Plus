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

    connect(api, &JmApi::FavoriteReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, const QString &err) {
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
        emit stateChanged();
        return;
    }
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FavoriteFolder(1);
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
