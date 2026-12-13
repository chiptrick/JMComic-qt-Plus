// 卡片列表模型：QML 侧唯一的作品列表类型。
//
// 与旧层 ComicListModel 的差别：
//   * 封面请求串在这里直接拼成完整 source（image://covers/<req>.<rev>），
//     QML 只绑定一个属性，不再自己拼 URL（旧层的 percent-encode 坑就出在拼串上）。
//   * 封面到货由 CoverProvider::CoverReady 驱动，按 id 精确 dataChanged。
#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QVector>

#include "jm_api.h"
#include "models.h"

class ComicListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)

public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        TitleRole,
        AuthorRole,
        MetaRole,
        StatusRole,
        ChaptersRole,
        ReadChapterRole,
        UpdatedRole,
        CoverSourceRole,
        FavoriteRole,
        TagsRole,
        CategoryRole,
    };

    explicit ComicListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setComics(const QVector<Comic> &comics);
    void appendComics(const QVector<Comic> &more);
    void clear();
    const QVector<Comic> &items() const { return items_; }
    Comic at(int row) const;

    // 封面请求尺寸（显示宽度）；变化时整体刷新 coverSource
    Q_INVOKABLE void setCoverWidth(int w);
    // 封面到货：按 id 精确刷新
    void bumpCoverRev(const QString &id);
    // /album 带回真实章节数
    bool setChapters(const QString &id, int chapters);
    bool setFavorite(const QString &id, bool favorite);

signals:
    void countChanged();

private:
    QString coverRequest(const Comic &c) const;

    QVector<Comic> items_;
    QHash<QString, int> revById_;
    int coverW_ = 160;
};

// JmApi 列表项 → UI 模型。cover 是相对路径时要拼图片 CDN 域名。
Comic ComicFromItem(const JmComicItem &it, const QString &imgDomain);
