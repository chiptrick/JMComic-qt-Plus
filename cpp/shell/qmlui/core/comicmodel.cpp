#include "comicmodel.h"

#include <QByteArray>

#include "cover_provider.h"
#include "hidewords.h"

namespace {

// base64url：QML 的 URL percent-encode 会把 '|' 变 %7C、标准 base64 的 '+' 变空格、
// '/' 当路径段。分隔符用 '.'（base64url 字母表里没有 '.'）。
QString b64(const QString &s)
{
    return QString::fromLatin1(
        s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

}  // namespace

Comic ComicFromItem(const JmComicItem &it, const QString &imgDomain)
{
    Comic c;
    c.id = it.id;
    c.title = it.name;
    c.author = it.author;
    c.category = it.category;
    if (!it.category.isEmpty())
        c.tags = QStringList{it.category};
    c.status = QStringLiteral("连载中");
    c.updated = QStringLiteral("刚刚");
    // 列表接口都不返回章节总数：只填"已经通过 /album 确认过"的值，
    // 取不到就保持 0（未知），卡片不会画成"0 话"。
    c.chapters = ComicFacts::Chapters(it.id);

    QString cover = it.cover;
    // 列表接口的 image 字段常常为空，按 id 拼固定命名（与 Python 版一致）
    if (cover.isEmpty() && !it.id.isEmpty())
        cover = QStringLiteral("media/albums/%1_3x4.jpg").arg(it.id);
    if (!cover.startsWith(QLatin1String("http"))) {
        while (cover.startsWith(QLatin1Char('/')))
            cover.remove(0, 1);
        cover = QStringLiteral("https://%1/%2").arg(imgDomain, cover);
    }
    c.coverUrl = cover;
    return c;
}

ComicListModel::ComicListModel(QObject *parent) : QAbstractListModel(parent)
{
    connect(&CoverProvider::I(), &CoverProvider::CoverReady, this,
            &ComicListModel::bumpCoverRev);
}

int ComicListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : items_.size();
}

QString ComicListModel::coverRequest(const Comic &c) const
{
    const int h = coverW_ * 4 / 3;
    return b64(c.id) + QLatin1Char('.') + b64(c.coverUrl) + QLatin1Char('.') + b64(c.title)
           + QLatin1Char('.') + QString::number(coverW_) + QLatin1Char('.') + QString::number(h);
}

QVariant ComicListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= items_.size())
        return {};
    const Comic &c = items_.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole:
        return c.title;
    case IdRole:
        return c.id;
    case AuthorRole:
        return c.author;
    case MetaRole:
        return ComicMetaText(c);
    case StatusRole:
        return c.status;
    case ChaptersRole:
        return c.chapters;
    case ReadChapterRole:
        return c.readChapter;
    case UpdatedRole:
        return c.updated;
    case FavoriteRole:
        return c.favorite;
    case TagsRole:
        return c.tags;
    case CategoryRole:
        return c.category;
    case CoverSourceRole:
        return QStringLiteral("image://covers/") + coverRequest(c) + QLatin1Char('.')
               + QString::number(revById_.value(c.id, 0));
    default:
        return {};
    }
}

QHash<int, QByteArray> ComicListModel::roleNames() const
{
    return {
        {IdRole, "id"},           {TitleRole, "title"},       {AuthorRole, "author"},
        {MetaRole, "metaText"},   {StatusRole, "status"},     {ChaptersRole, "chapters"},
        {ReadChapterRole, "readChapter"}, {UpdatedRole, "updated"},
        {CoverSourceRole, "coverSource"}, {FavoriteRole, "favorite"}, {TagsRole, "tags"},
        {CategoryRole, "category"},
    };
}

void ComicListModel::setComics(const QVector<Comic> &raw)
{
    // 屏蔽词是列表的唯一过滤点：所有列表（首页/搜索/分类/收藏/观看记录）都走这里，
    // 过滤放在填充处而不是各个页面，才能保证「改了词立刻全站生效」。
    const QVector<Comic> comics = HideWords::Filter(raw);
    // 同数量优先原地 dataChanged：刷新/切分类时委托不重建，入场动效不被打断。
    if (items_.size() == comics.size() && !items_.isEmpty()) {
        items_ = comics;
        emit dataChanged(index(0), index(items_.size() - 1));
        return;
    }
    if (items_.isEmpty() && !comics.isEmpty()) {
        beginInsertRows(QModelIndex(), 0, comics.size() - 1);
        items_ = comics;
        endInsertRows();
        emit countChanged();
        return;
    }
    if (comics.isEmpty()) {
        clear();
        return;
    }
    beginResetModel();
    items_ = comics;
    endResetModel();
    emit countChanged();
}

void ComicListModel::appendComics(const QVector<Comic> &raw)
{
    const QVector<Comic> more = HideWords::Filter(raw);
    if (more.isEmpty())
        return;
    beginInsertRows(QModelIndex(), items_.size(), items_.size() + more.size() - 1);
    items_ += more;
    endInsertRows();
    emit countChanged();
}

void ComicListModel::clear()
{
    if (items_.isEmpty())
        return;
    beginRemoveRows(QModelIndex(), 0, items_.size() - 1);
    items_.clear();
    endRemoveRows();
    emit countChanged();
}

Comic ComicListModel::at(int row) const
{
    return (row >= 0 && row < items_.size()) ? items_.at(row) : Comic{};
}

void ComicListModel::setCoverWidth(int w)
{
    w = qMax(96, w);
    if (w == coverW_)
        return;
    coverW_ = w;
    if (!items_.isEmpty())
        emit dataChanged(index(0), index(items_.size() - 1), {CoverSourceRole});
}

void ComicListModel::bumpCoverRev(const QString &id)
{
    if (id.isEmpty())
        return;
    for (int i = 0; i < items_.size(); ++i) {
        if (items_.at(i).id != id)
            continue;
        revById_[id] = revById_.value(id, 0) + 1;
        emit dataChanged(index(i), index(i), {CoverSourceRole});
    }
}

bool ComicListModel::setChapters(const QString &id, int chapters)
{
    if (id.isEmpty() || chapters <= 0)
        return false;
    for (int i = 0; i < items_.size(); ++i) {
        if (items_.at(i).id != id)
            continue;
        items_[i].chapters = chapters;
        emit dataChanged(index(i), index(i), {ChaptersRole, MetaRole});
        return true;
    }
    return false;
}

bool ComicListModel::setFavorite(const QString &id, bool favorite)
{
    if (id.isEmpty())
        return false;
    for (int i = 0; i < items_.size(); ++i) {
        if (items_.at(i).id != id)
            continue;
        items_[i].favorite = favorite;
        emit dataChanged(index(i), index(i), {FavoriteRole});
        return true;
    }
    return false;
}
