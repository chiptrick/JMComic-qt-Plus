// 搜索（QML 单例 Search）：关键词 + 排序 + 分页 + 搜索历史。
//
// 旧层的搜索历史「最近搜索」组必须常驻（已取证的行为），这里保留：
// 搜索页一进入就能看到历史，点了直接搜。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVector>

class ComicListModel;
struct JmComicItem;

class SearchVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ComicListModel *results READ results CONSTANT)
    Q_PROPERTY(QString query READ query NOTIFY queryChanged)
    Q_PROPERTY(QString order READ order WRITE setOrder NOTIFY orderChanged)
    // 高级筛选（与 Python GetSearchReq2 的 search_type / y / m 对齐）：
    //   searchType site | work | author | tag | character；空串 = 不带该参数
    //   year / month  空串 = 不带该参数
    Q_PROPERTY(QString searchType READ searchType WRITE setSearchType NOTIFY filterChanged)
    Q_PROPERTY(QString year READ year WRITE setYear NOTIFY filterChanged)
    Q_PROPERTY(QString month READ month WRITE setMonth NOTIFY filterChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)
    Q_PROPERTY(int page READ page NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)
    Q_PROPERTY(QStringList history READ history NOTIFY historyChanged)

public:
    static SearchVm &I();

    ComicListModel *results() const { return results_; }
    QString query() const { return query_; }
    QString order() const { return order_; }
    QString searchType() const { return searchType_; }
    QString year() const { return year_; }
    QString month() const { return month_; }
    int total() const { return total_; }
    int page() const { return page_; }
    bool loading() const { return loading_; }
    bool loadingMore() const { return loadingMore_; }
    QString error() const { return error_; }
    bool hasMore() const { return hasMore_; }
    QStringList history() const;

    void setOrder(const QString &order);
    void setSearchType(const QString &type);
    void setYear(const QString &year);
    void setMonth(const QString &month);

    Q_INVOKABLE void search(const QString &keyword);
    // 进入新的搜索页（或清空搜索框）时回到初始态：清掉上次关键词/结果/错误，
    // 并使在途请求的 token 失效；最近搜索历史保留。
    Q_INVOKABLE void reset();
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void removeHistory(const QString &keyword);
    Q_INVOKABLE void setCoverWidth(int w);

    // 测试支撑：不触网地开始一次搜索 / 模拟一条 SearchReady（含 token）。
    Q_INVOKABLE int beginSearchForTest(const QString &keyword);
    Q_INVOKABLE void simulateSearchReady(int token, int total, int page, const QString &err);
    // 测试支撑：本次搜索实际会带上的筛选参数（不发请求）。
    Q_INVOKABLE QString lastQueryForTest() const;
    // 最小观测：当前搜索 generation（迟到 token 用例从页面入口发起搜索后读取）。
    Q_INVOKABLE int tokenForTest() const { return generation_; }

signals:
    void queryChanged();
    void orderChanged();
    void filterChanged();
    void stateChanged();
    void historyChanged();

private:
    SearchVm();
    void Wire();
    void HandleSearchReady(bool ok, const QVector<JmComicItem> &items, int total,
                           int page, const QString &err, int token);

    ComicListModel *results_ = nullptr;
    QString query_;
    QString order_ = QStringLiteral("mr");
    QString searchType_;
    QString year_;
    QString month_;
    int total_ = 0;
    int page_ = 0;
    bool loading_ = false;
    bool loadingMore_ = false;
    QString error_;
    bool hasMore_ = false;
    // 最近一次 search() 实际带上的筛选参数（测试断言用，不参与产品逻辑）
    QString lastQuery_;
    // 迟到响应丢弃：快速连点「搜索」时只有最后一次有效
    int generation_ = 0;
};
