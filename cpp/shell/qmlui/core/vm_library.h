// 书架（QML 单例 Library）：收藏 / 本地（已下载） / 云端观看记录 / 本地收藏 / 历史。
//
// 旧层把「我的收藏 / 本地收藏 / 我的评论 / 本地记录 / 观看记录」五个近义入口并列，
// 其中「本地收藏」实际扫的是下载目录、并不是收藏。这里合并成五个语义明确的页签：
//   * 收藏 —— 云端收藏（账号级）
//   * 本地 —— 已下载到本机的作品（按目录扫描）
//   * 观看记录 —— 云端观看记录（账号级）
//   * 本地收藏 —— 本机收藏夹（与云端无关，不登录也能用）
//   * 历史 —— 本机阅读记录（真实落盘）
//
// 多收藏夹（已接入，接口与 Python 版逐字对齐）：
//   * 收藏夹列表  GET  /favorite 的 folder_list 字段
//   * 新建收藏夹  POST /favorite_folder  type=add   folder_name
//   * 删除收藏夹  POST /favorite_folder  type=del   folder_id
//   * 移动作品    POST /favorite_folder  type=move  folder_id + aid
//   * 重命名      POST /favorite_folder  type=edit  folder_id + folder_name
//     （上游 2.7.15 的 rename_favorite_folder；2.7.7 时代确实没有）
#pragma once

#include <QObject>
#include <QVariantList>

class ComicListModel;

class LibraryVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ComicListModel *favorites READ favorites CONSTANT)
    Q_PROPERTY(ComicListModel *watchList READ watchList CONSTANT)
    Q_PROPERTY(int watchTotal READ watchTotal NOTIFY stateChanged)
    Q_PROPERTY(bool watchLoading READ watchLoading NOTIFY stateChanged)
    Q_PROPERTY(QString watchError READ watchError NOTIFY stateChanged)
    Q_PROPERTY(int watchPage READ watchPage NOTIFY stateChanged)
    Q_PROPERTY(bool watchHasMore READ watchHasMore NOTIFY stateChanged)
    // [{albumId, albumTitle, chapterId, chapterName, at}]
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    // [{title, dir, chapters}]
    Q_PROPERTY(QVariantList local READ local NOTIFY localChanged)
    // ---- 本地收藏（本机收藏夹，与云端无关）----
    // [{id, title, author, coverUrl, dir, folderId, at}]
    Q_PROPERTY(QVariantList localFavorites READ localFavorites NOTIFY localFavoritesChanged)
    // [{id, name}]
    Q_PROPERTY(QVariantList localFolders READ localFolders NOTIFY localFavoritesChanged)
    // 当前本地收藏夹 id；空串 = 「全部」
    Q_PROPERTY(QString localFolderId READ localFolderId NOTIFY stateChanged)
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
    int watchTotal() const { return watchTotal_; }
    bool watchLoading() const { return watchLoading_; }
    QString watchError() const { return watchError_; }
    int watchPage() const { return watchPage_; }
    bool watchHasMore() const { return watchHasMore_; }
    QVariantList history() const { return history_; }
    QVariantList local() const { return local_; }
    QVariantList localFavorites() const { return localFavorites_; }
    QVariantList localFolders() const { return localFolders_; }
    QString localFolderId() const { return localFolderId_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    int favoritesTotal() const { return favoritesTotal_; }
    QVariantList folders() const { return folders_; }
    QString folderId() const { return folderId_; }
    bool folderBusy() const { return folderBusy_; }

    Q_INVOKABLE void loadFavorites();
    Q_INVOKABLE void loadWatchList();
    // 云端观看记录翻下一页（没有更多 / 正在加载时是空操作）
    Q_INVOKABLE void loadMoreWatchList();
    Q_INVOKABLE void reloadLocal();
    Q_INVOKABLE void clearHistory();
    // 本地收藏
    Q_INVOKABLE bool addLocalFavorite(const QString &id, const QString &title,
                                      const QString &author, const QString &coverUrl,
                                      const QString &dir, const QString &folderId);
    Q_INVOKABLE bool removeLocalFavorite(const QString &id);
    Q_INVOKABLE bool createLocalFolder(const QString &name);
    Q_INVOKABLE bool deleteLocalFolder(const QString &folderId);
    Q_INVOKABLE bool moveLocalFavorite(const QString &id, const QString &folderId);
    Q_INVOKABLE void selectLocalFolder(const QString &folderId);
    // 批量移动 / 批量移除本地收藏：返回真正生效的条数（不存在的 id 不计入）
    Q_INVOKABLE int moveLocalFavorites(const QStringList &ids, const QString &folderId);
    Q_INVOKABLE int removeLocalFavorites(const QStringList &ids);

    // ---- 导入到本地库 ----
    // 把一个目录（或 zip）导入下载根，登记成「本地」页签里的一部作品。
    //   * 目录里已有子目录 → 整个目录作为作品，子目录即章节；
    //   * 目录里只有图片 → 包一层同名章节目录（本地库按「作品/章节」两级扫描）。
    // 目标已存在同名作品时拒绝导入，不覆盖用户已有数据。
    Q_INVOKABLE bool importDir(const QString &srcDir);
    Q_INVOKABLE bool importZip(const QString &zipPath);
    // 拖放导入：逐个判断是目录还是 zip，返回成功导入的个数
    Q_INVOKABLE int importPaths(const QStringList &paths);
    // 把 "file:///C:/..." 转成本地路径（拖放给的是 URL）
    Q_INVOKABLE QString urlToPath(const QString &url) const;
    // 当前本地收藏夹里的某部作品是否已收藏（详情页据此显示「已收藏」）
    Q_INVOKABLE bool isLocalFavorite(const QString &id) const;
    // 把某部本地作品的全部章节目录串起来，供阅读器「全部阅读」用
    // 返回 [{dir, name}]；空数组 = 该作品没有可阅读的本地章节
    Q_INVOKABLE QVariantList localAlbumDirs(const QString &id) const;
    Q_INVOKABLE void setCoverWidth(int w);
    // 切收藏夹并重新拉列表（folderId 传空 = 全部）
    Q_INVOKABLE void selectFolder(const QString &folderId);
    Q_INVOKABLE bool createFolder(const QString &name);
    Q_INVOKABLE bool deleteFolder(const QString &folderId);
    // 收藏夹重命名（POST /favorite_folder type=edit；上游 2.7.15 rename_favorite_folder）
    Q_INVOKABLE bool renameFolder(const QString &folderId, const QString &name);
    // folderId 传空串 = 移回「全部」（与 Python FavoriteFoldView 的语义一致）
    Q_INVOKABLE bool moveToFolder(const QString &albumId, const QString &folderId);
    // 最小观测：通过防连点守卫、真正发起收藏夹写操作的次数（只读）。
    Q_INVOKABLE int folderOpRequestCountForTest() const { return folderOpRequests_; }
    Q_INVOKABLE void resetFolderOpRequestCountForTest() { folderOpRequests_ = 0; }

signals:
    void historyChanged();
    void localChanged();
    void localFavoritesChanged();
    void stateChanged();
    void foldersChanged();
    void toast(QString text, QString tone);

private:
    LibraryVm();
    void Wire();
    void RefreshHistory();
    void RefreshLocalFavorites();
    // 收藏夹写操作的统一前置：未登录 / 已有操作在飞时拒绝（防连点）
    bool BeginFolderOp(const QString &op);
    void ReloadCurrentFolder();

    ComicListModel *favorites_ = nullptr;
    ComicListModel *watchList_ = nullptr;
    int watchTotal_ = 0;
    bool watchLoading_ = false;
    QString watchError_;
    int watchPage_ = 0;
    bool watchHasMore_ = false;
    QVariantList history_;
    QVariantList local_;
    QVariantList localFavorites_;
    QVariantList localFolders_;
    QString localFolderId_ = QString();
    bool loading_ = false;
    QString error_;
    int favoritesTotal_ = 0;
    QVariantList folders_;
    QString folderId_ = QStringLiteral("0");
    bool folderBusy_ = false;
    int folderOpRequests_ = 0;
    // 本次在飞的收藏夹写操作类型（add/del/move），用于结果回来时挑文案
    QString pendingOp_;
};
