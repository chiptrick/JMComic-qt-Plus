#include "vm_category.h"

#include "appcontext.h"
#include "comicmodel.h"
#include "jm_api.h"

CategoryVm &CategoryVm::I()
{
    static CategoryVm vm;
    return vm;
}

CategoryVm::CategoryVm()
{
    weekly_ = new ComicListModel(this);
    results_ = new ComicListModel(this);

    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::SerializationReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, int page,
                   int day, const QString &err) {
                HandleSerializationReady(ok, items, total, page, day, err);
            });

    connect(api, &JmApi::CategoriesReady, this,
            [this](bool ok, const QVector<JmCategory> &cats,
                   const QVector<JmCategoryBlock> &blocks, const QString &err) {
                HandleCategoriesReady(ok, cats, blocks, err);
            });

    connect(api, &JmApi::CategoryFilterReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, int page,
                   const QString &slug, const QString &err) {
                HandleFilterReady(ok, items, total, page, slug, err);
            });
}

void CategoryVm::HandleSerializationReady(bool ok, const QVector<JmComicItem> &items,
                                         int total, int page, int day, const QString &err)
{
    // 快速切星期时，旧 day 的响应晚到不能覆盖当前列表。
    if (day != day_)
        return;
    loading_ = false;
    if (!ok) {
        error_ = err;
        emit stateChanged();
        return;
    }
    error_.clear();
    total_ = total;
    QVector<Comic> list;
    for (const JmComicItem &it : items)
        list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
    if (page <= 1)
        weekly_->setComics(list);
    else
        weekly_->appendComics(list);
    emit stateChanged();
}

void CategoryVm::simulateSerializationReadyForTest(int day, int total)
{
    HandleSerializationReady(true, {}, total, 1, day, QString());
}

void CategoryVm::loadWeekly(int day)
{
    day_ = qBound(0, day, 7);
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FetchSerialization(day_, QStringLiteral("all"), 1);
}

// ============================================================ 分类树

void CategoryVm::loadTree()
{
    // 已经拿到过就不重复发：页面每次进入都会调，重复请求只会拖慢首屏。
    if (treeLoaded_ || treeLoading_)
        return;
    treeLoading_ = true;
    treeError_.clear();
    emit stateChanged();
    AppContext::I().api()->FetchCategories();
}

void CategoryVm::HandleCategoriesReady(bool ok, const QVector<JmCategory> &cats,
                                       const QVector<JmCategoryBlock> &blocks,
                                       const QString &err)
{
    treeLoading_ = false;
    if (!ok) {
        treeError_ = err;
        emit stateChanged();
        return;
    }
    treeError_.clear();
    treeLoaded_ = true;

    QVariantList list;
    for (const JmCategory &c : cats) {
        QVariantList subs;
        for (const JmCategory &s : c.subs) {
            subs.append(QVariantMap{
                {QStringLiteral("id"), s.id},
                {QStringLiteral("name"), s.name},
                {QStringLiteral("slug"), s.slug},
            });
        }
        list.append(QVariantMap{
            {QStringLiteral("id"), c.id},
            {QStringLiteral("name"), c.name},
            {QStringLiteral("slug"), c.slug},
            {QStringLiteral("total"), c.total},
            {QStringLiteral("subs"), subs},
        });
    }
    categories_ = list;

    QVariantList blockList;
    for (const JmCategoryBlock &b : blocks) {
        blockList.append(QVariantMap{
            {QStringLiteral("title"), b.title},
            {QStringLiteral("keywords"), b.keywords},
        });
    }
    blocks_ = blockList;

    emit categoriesChanged();
    emit stateChanged();
}

// ============================================================ 分类筛选

QString CategoryVm::BuildSlug() const
{
    if (categoryIndex_ < 0 || categoryIndex_ >= categories_.size())
        return QString();
    const QVariantMap cat = categories_.at(categoryIndex_).toMap();
    const QString parent = cat.value(QStringLiteral("slug")).toString();
    if (subIndex_ < 0)
        return parent;
    const QVariantList subs = cat.value(QStringLiteral("subs")).toList();
    if (subIndex_ >= subs.size())
        return parent;
    const QString sub = subs.at(subIndex_).toMap().value(QStringLiteral("slug")).toString();
    // Python GetSlug：子分类 slug 为空时退回父 slug
    return sub.isEmpty() ? parent : parent + QLatin1Char('_') + sub;
}

void CategoryVm::selectCategory(int index, int subIndex)
{
    if (categories_.isEmpty())
        return;
    categoryIndex_ = qBound(0, index, int(categories_.size()) - 1);
    const QVariantList subs =
        categories_.at(categoryIndex_).toMap().value(QStringLiteral("subs")).toList();
    subIndex_ = subs.isEmpty() ? -1 : qBound(-1, subIndex, int(subs.size()) - 1);
    FetchFilter(1);
}

void CategoryVm::selectSub(int subIndex)
{
    if (categoryIndex_ < 0 || categoryIndex_ >= categories_.size())
        return;
    const QVariantList subs =
        categories_.at(categoryIndex_).toMap().value(QStringLiteral("subs")).toList();
    const int next = subs.isEmpty() ? -1 : qBound(-1, subIndex, int(subs.size()) - 1);
    if (next == subIndex_)
        return;
    subIndex_ = next;
    FetchFilter(1);
}

void CategoryVm::setOrder(const QString &order)
{
    if (order.isEmpty() || order == order_)
        return;
    order_ = order;
    emit stateChanged();
    // 没选分类时只记排序，等用户选了分类再发请求
    if (categoryIndex_ >= 0)
        FetchFilter(1);
}

void CategoryVm::reload()
{
    if (categoryIndex_ < 0)
        return;
    FetchFilter(1);
}

void CategoryVm::loadMore()
{
    if (categoryIndex_ < 0 || !hasMore_ || resultLoading_ || resultLoadingMore_)
        return;
    FetchFilter(resultPage_ + 1);
}

void CategoryVm::FetchFilter(int page)
{
    slug_ = BuildSlug();
    resultLoading_ = page <= 1;
    resultLoadingMore_ = page > 1;
    resultError_.clear();
    // 换分类 / 换排序 / 换子分类必须先清空：否则会短暂显示上一个分类的作品，
    // 用户会以为"切成功了"其实只是列表还没回来。
    if (page <= 1) {
        results_->clear();
        resultPage_ = 0;
        resultTotal_ = 0;
        hasMore_ = false;
    }
    emit stateChanged();
    AppContext::I().api()->FetchCategoryFilter(slug_, qMax(1, page), order_);
}

void CategoryVm::HandleFilterReady(bool ok, const QVector<JmComicItem> &items, int total,
                                   int page, const QString &slug, const QString &err)
{
    // 迟到响应：快速切分类时旧 slug 的结果直接丢
    if (slug != slug_)
        return;
    resultLoading_ = false;
    resultLoadingMore_ = false;
    if (!ok) {
        resultError_ = err;
        emit stateChanged();
        return;
    }
    resultError_.clear();
    resultTotal_ = total;
    resultPage_ = qMax(1, page);
    QVector<Comic> list;
    for (const JmComicItem &it : items)
        list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
    if (page <= 1)
        results_->setComics(list);
    else
        results_->appendComics(list);
    // 本页一条都没回来时必须判定为到底：否则 total 还大于已加载条数，
    // 界面会对着一个空页无限触发 loadMore，永远转圈。
    hasMore_ = !items.isEmpty() && (total > 0 ? (results_->rowCount() < total) : true);
    emit stateChanged();
}

void CategoryVm::setCoverWidth(int w)
{
    weekly_->setCoverWidth(w);
    results_->setCoverWidth(w);
}
