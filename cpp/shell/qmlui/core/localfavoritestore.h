// 本地收藏夹：把「我喜欢的作品」按自定义收藏夹存在本机，与云端收藏互不影响。
//
// 与云端收藏（/favorite）的区别：
//   * 云端收藏是账号级的，换账号就没了；
//   * 本地收藏落盘在数据目录里，指向「已下载到本机的作品」，不登录也能用。
// 对应 Python 版的 LocalFavoriteDb（favorite / favorite_fold / favorite_fid 三张表），
// 这里用一份 JSON 落盘，字段语义保持一致。
#pragma once

#include <QObject>
#include <QString>
#include <QVector>

struct LocalFavoriteBook
{
    QString id;        // 作品 id（albumId）
    QString title;
    QString author;
    QString coverUrl;
    QString dir;       // 已下载的目录（绝对路径），空 = 只记收藏不指向本地文件
    QString folderId;  // 所属收藏夹；空 = 未归类
    qint64 at = 0;     // 加入时间（秒）
};

struct LocalFavoriteFolder
{
    QString id;
    QString name;
};

class LocalFavoriteStore : public QObject
{
    Q_OBJECT
public:
    static LocalFavoriteStore &I();

    QVector<LocalFavoriteBook> books() const { return books_; }
    QVector<LocalFavoriteFolder> folders() const { return folders_; }
    bool contains(const QString &id) const;

    // 加入 / 移出。dir 为空时保留原有目录（只改归属）。
    void addBook(const LocalFavoriteBook &book);
    bool removeBook(const QString &id);

    bool createFolder(const QString &name);
    bool deleteFolder(const QString &folderId);
    // folderId 传空串 = 移出收藏夹（回到未归类）
    bool moveBook(const QString &id, const QString &folderId);

    // 重新从磁盘读回。与 HistoryStore::load() 同口径：宿主测试要用它验证
    // 「损坏文件被隔离」与「落盘后能读回」，不能只靠构造时那一次隐式读取。
    void load();

signals:
    void changed();

private:
    LocalFavoriteStore() { load(); }
    void save() const;
    QString path() const;
    // 收藏夹 id 必须单调递增且永不复用：删掉一个收藏夹后新建的不能拿到同一个 id，
    // 否则界面里还在飞的选中项 / 持久化的引用会串到新收藏夹上。
    // 因此用一份落盘的计数器，而不是每次从「现存最大 id + 1」推。
    QString NextFolderId();

    QVector<LocalFavoriteBook> books_;
    QVector<LocalFavoriteFolder> folders_;
    qint64 nextFolderId_ = 1;
};
