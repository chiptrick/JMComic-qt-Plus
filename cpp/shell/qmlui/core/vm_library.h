// 书架（QML 单例 Library）：收藏 / 本地（已下载） / 历史（真实落盘）。
//
// 旧层把「我的收藏 / 本地收藏 / 我的评论 / 本地记录 / 观看记录」五个近义入口并列，
// 其中「本地收藏」实际扫的是下载目录、并不是收藏。这里合并成三个语义明确的页签。
//
// 多收藏夹（已接入，接口与 Python 版逐字对齐）：
//   * 收藏夹列表  GET  /favorite 的 folder_list 字段
//   * 新建收藏夹  POST /favorite_folder  type=add   folder_name
//   * 删除收藏夹  POST /favorite_folder  type=del   folder_id
//   * 移动作品    POST /favorite_folder  type=move  folder_id + aid
// 明确未接入：**重命名收藏夹** —— Python 版 src/server/req.py 没有对应请求
// （FavoriteFoldView 的编辑态只有「新增一行」与「删除」），因此界面上不提供重命名。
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
    // 服务端收藏夹：[{id, name}]（不含「全部」，那一项由界面补）
    Q_PROPERTY(QVariantList folders READ folders NOTIFY foldersChanged)
    // 当前收藏夹 FID；"0" = 全部
    Q_PROPERTY(QString folderId READ folderId NOTIFY stateChanged)
    // 收藏夹写操作在飞：界面据此禁用按钮（防连点）
    Q_PROPERTY(bool folderBusy READ folderBusy NOTIFY stateChanged)

public:
    static LibraryVm &I();

    ComicListModel *favorites() const { return favorites_; }
    ComicListModel *watchList() const { return watchList_; }
    QVariantList history() const { return history_; }
    QVariantList local() const { return local_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    int favoritesTotal() const { return favoritesTotal_; }
    QVariantList folders() const { return folders_; }
    QString folderId() const { return folderId_; }
    bool folderBusy() const { return folderBusy_; }

    Q_INVOKABLE void loadFavorites();
    Q_INVOKABLE void loadWatchList();
    Q_INVOKABLE void reloadLocal();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void setCoverWidth(int w);
    // 切收藏夹并重新拉列表（folderId 传空 = 全部）
    Q_INVOKABLE void selectFolder(const QString &folderId);
    Q_INVOKABLE bool createFolder(const QString &name);
    Q_INVOKABLE bool deleteFolder(const QString &folderId);
    // folderId 传空串 = 移回「全部」（与 Python FavoriteFoldView 的语义一致）
    Q_INVOKABLE bool moveToFolder(const QString &albumId, const QString &folderId);

signals:
    void historyChanged();
    void localChanged();
    void stateChanged();
    void foldersChanged();
    void toast(QString text, QString tone);

private:
    LibraryVm();
    void Wire();
    void RefreshHistory();
    // 收藏夹写操作的统一前置：未登录 / 已有操作在飞时拒绝（防连点）
    bool BeginFolderOp(const QString &op);
    void ReloadCurrentFolder();

    ComicListModel *favorites_ = nullptr;
    ComicListModel *watchList_ = nullptr;
    QVariantList history_;
    QVariantList local_;
    bool loading_ = false;
    QString error_;
    int favoritesTotal_ = 0;
    QVariantList folders_;
    QString folderId_ = QStringLiteral("0");
    bool folderBusy_ = false;
    // 本次在飞的收藏夹写操作类型（add/del/move），用于结果回来时挑文案
    QString pendingOp_;
};
