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
    int total() const { return total_; }
    int page() const { return page_; }
    bool loading() const { return loading_; }
    bool loadingMore() const { return loadingMore_; }
    QString error() const { return error_; }
    bool hasMore() const { return hasMore_; }
    QStringList history() const;

    void setOrder(const QString &order);

    Q_INVOKABLE void search(const QString &keyword);
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE void clearHistory();
    Q_INVOKABLE void removeHistory(const QString &keyword);
    Q_INVOKABLE void setCoverWidth(int w);

    // 测试支撑：不触网地开始一次搜索 / 模拟一条 SearchReady（含 token）。
    Q_INVOKABLE int beginSearchForTest(const QString &keyword);
    Q_INVOKABLE void simulateSearchReady(int token, int total, int page, const QString &err);

signals:
    void queryChanged();
    void orderChanged();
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
    int total_ = 0;
    int page_ = 0;
    bool loading_ = false;
    bool loadingMore_ = false;
    QString error_;
    bool hasMore_ = false;
    // 迟到响应丢弃：快速连点「搜索」时只有最后一次有效
    int generation_ = 0;
};
