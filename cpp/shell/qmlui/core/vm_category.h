// 分类与排行（QML 单例 Category）：真实分类树 + 分类筛选 + 每周必看。
//
// 分类树来自 GET /categories（Python GetCategoryReq2 / ToolUtil.ParseCategory2）：
//   categories[]（含 sub_categories[]）与 blocks[]（标题 + 关键词，等价于搜索）。
// 分类筛选走 GET /categories/filter?c=<slug>&o=<sort>&page=N（GetSearchCategoryReq2），
// slug 的组合规则照搬 Python CategoryView.GetSlug：子分类 slug 非空时是
// "<父 slug>_<子 slug>"，为空时退回父 slug。
//
// 每周必看仍走 GET /serialization（保留原有行为，不回退）。
#pragma once

#include <QObject>
#include <QVariantList>

#include "jm_api.h"

class ComicListModel;

class CategoryVm : public QObject
{
    Q_OBJECT
    // ---- 分类树 ----
    // [{id, name, slug, total, subs: [{id, name, slug}]}]
    Q_PROPERTY(QVariantList categories READ categories NOTIFY categoriesChanged)
    // [{title, keywords: [..]}]：点击关键词等价于搜索
    Q_PROPERTY(QVariantList blocks READ blocks NOTIFY categoriesChanged)
    Q_PROPERTY(bool treeLoading READ treeLoading NOTIFY stateChanged)
    Q_PROPERTY(QString treeError READ treeError NOTIFY stateChanged)
    // ---- 分类筛选 ----
    Q_PROPERTY(ComicListModel *results READ results CONSTANT)
    // 当前主分类下标；-1 = 未选（界面停在分类树 / 关键词页）
    Q_PROPERTY(int categoryIndex READ categoryIndex NOTIFY stateChanged)
    // 当前子分类下标；-1 = 「全部」
    Q_PROPERTY(int subIndex READ subIndex NOTIFY stateChanged)
    Q_PROPERTY(QString slug READ slug NOTIFY stateChanged)
    Q_PROPERTY(QString order READ order NOTIFY stateChanged)
    Q_PROPERTY(int resultTotal READ resultTotal NOTIFY stateChanged)
    Q_PROPERTY(int resultPage READ resultPage NOTIFY stateChanged)
    Q_PROPERTY(bool resultLoading READ resultLoading NOTIFY stateChanged)
    Q_PROPERTY(bool resultLoadingMore READ resultLoadingMore NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)
    Q_PROPERTY(QString resultError READ resultError NOTIFY stateChanged)
    // ---- 每周必看 ----
    Q_PROPERTY(ComicListModel *weekly READ weekly CONSTANT)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int day READ day NOTIFY stateChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)

public:
    static CategoryVm &I();

    QVariantList categories() const { return categories_; }
    QVariantList blocks() const { return blocks_; }
    bool treeLoading() const { return treeLoading_; }
    QString treeError() const { return treeError_; }

    ComicListModel *results() const { return results_; }
    int categoryIndex() const { return categoryIndex_; }
    int subIndex() const { return subIndex_; }
    QString slug() const { return slug_; }
    QString order() const { return order_; }
    int resultTotal() const { return resultTotal_; }
    int resultPage() const { return resultPage_; }
    bool resultLoading() const { return resultLoading_; }
    bool resultLoadingMore() const { return resultLoadingMore_; }
    bool hasMore() const { return hasMore_; }
    QString resultError() const { return resultError_; }

    ComicListModel *weekly() const { return weekly_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    int day() const { return day_; }
    int total() const { return total_; }

    // 拉分类树（页面首次进入时调用；已拉到过就不再重复发）
    Q_INVOKABLE void loadTree();
    // 选主分类并拉第 1 页；subIndex 传 -1 = 「全部」
    Q_INVOKABLE void selectCategory(int index, int subIndex = -1);
    // 只换子分类（当前主分类不变）
    Q_INVOKABLE void selectSub(int subIndex);
    // 换排序并重拉第 1 页
    Q_INVOKABLE void setOrder(const QString &order);
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE void reload();
    Q_INVOKABLE void setCoverWidth(int w);

    // day: 0 = 全部，1..7 = 周一..周日
    Q_INVOKABLE void loadWeekly(int day);
    // 测试支撑：注入一条指定 day 的响应。
    Q_INVOKABLE void simulateSerializationReadyForTest(int day, int total);

signals:
    void stateChanged();
    void categoriesChanged();

private:
    CategoryVm();
    void HandleSerializationReady(bool ok, const QVector<JmComicItem> &items, int total,
                                  int page, int day, const QString &err);
    void HandleCategoriesReady(bool ok, const QVector<JmCategory> &cats,
                               const QVector<JmCategoryBlock> &blocks, const QString &err);
    void HandleFilterReady(bool ok, const QVector<JmComicItem> &items, int total, int page,
                           const QString &slug, const QString &err);
    // 按 Python CategoryView.GetSlug 组合当前主/子分类的筛选值
    QString BuildSlug() const;
    void FetchFilter(int page);

    QVariantList categories_;
    QVariantList blocks_;
    bool treeLoading_ = false;
    QString treeError_;
    bool treeLoaded_ = false;

    ComicListModel *results_ = nullptr;
    int categoryIndex_ = -1;
    int subIndex_ = -1;
    QString slug_;
    QString order_ = QStringLiteral("mr");
    int resultTotal_ = 0;
    int resultPage_ = 0;
    bool resultLoading_ = false;
    bool resultLoadingMore_ = false;
    bool hasMore_ = false;
    QString resultError_;

    ComicListModel *weekly_ = nullptr;
    bool loading_ = false;
    QString error_;
    int day_ = 0;
    int total_ = 0;
};
