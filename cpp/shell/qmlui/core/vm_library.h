// 书架（QML 单例 Library）：收藏 / 本地（已下载） / 历史（真实落盘）。
//
// 旧层把「我的收藏 / 本地收藏 / 我的评论 / 本地记录 / 观看记录」五个近义入口并列，
// 其中「本地收藏」实际扫的是下载目录、并不是收藏。这里合并成三个语义明确的页签。
#pragma once

#include <QObject>
#include <QVariantList>

class ComicListModel;

class LibraryVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ComicListModel *favorites READ favorites CONSTANT)
    Q_PROPERTY(ComicListModel *watchList READ watchList CONSTANT)
    // [{albumId, albumTitle, chapterId, chapterName, at}]
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    // [{title, dir, chapters}]
    Q_PROPERTY(QVariantList local READ local NOTIFY localChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int favoritesTotal READ favoritesTotal NOTIFY stateChanged)

public:
    static LibraryVm &I();

    ComicListModel *favorites() const { return favorites_; }
    ComicListModel *watchList() const { return watchList_; }
    QVariantList history() const { return history_; }
    QVariantList local() const { return local_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    int favoritesTotal() const { return favoritesTotal_; }

    Q_INVOKABLE void loadFavorites();
    Q_INVOKABLE void loadWatchList();
    Q_INVOKABLE void reloadLocal();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void setCoverWidth(int w);

signals:
    void historyChanged();
    void localChanged();
    void stateChanged();

private:
    LibraryVm();
    void Wire();
    void RefreshHistory();

    ComicListModel *favorites_ = nullptr;
    ComicListModel *watchList_ = nullptr;
    QVariantList history_;
    QVariantList local_;
    bool loading_ = false;
    QString error_;
    int favoritesTotal_ = 0;
};
