#include "vm_search.h"

#include <algorithm>

#include "appcontext.h"
#include "comicmodel.h"
#include "jm_api.h"
#include "search_history.h"

SearchVm &SearchVm::I()
{
    static SearchVm vm;
    return vm;
}

SearchVm::SearchVm()
{
    results_ = new ComicListModel(this);
    Wire();
}

void SearchVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::SearchReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, int page,
                   const QString &err, int token) {
                HandleSearchReady(ok, items, total, page, err, token);
            });
}

void SearchVm::HandleSearchReady(bool ok, const QVector<JmComicItem> &items, int total,
                                int page, const QString &err, int token)
{
    // 迟到响应：token 与当前 generation 不符时整条丢弃，连 loading 标志都不能动
    // （否则旧请求会把新请求的 loading 清掉）。
    if (token != generation_)
        return;
    if (page == 1)
        loading_ = false;
    else
        loadingMore_ = false;

    if (!ok) {
        error_ = err;
        emit stateChanged();
        return;
    }
    error_.clear();
    total_ = total;
    page_ = page;

    QVector<Comic> list;
    for (const JmComicItem &it : items)
        list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
    if (page <= 1)
        results_->setComics(list);
    else
        results_->appendComics(list);

    hasMore_ = results_->rowCount() < total_;
    emit stateChanged();
}

int SearchVm::beginSearchForTest(const QString &keyword)
{
    const QString kw = keyword.trimmed();
    if (kw.isEmpty())
        return generation_;
    query_ = kw;
    emit queryChanged();
    SearchHistory::Add(kw);
    emit historyChanged();
    const int token = ++generation_;
    loading_ = true;
    loadingMore_ = false;
    error_.clear();
    lastQuery_ = QStringLiteral("o=%1;type=%2;y=%3;m=%4")
                     .arg(order_, searchType_, year_, month_);
    emit stateChanged();
    return token;
}

void SearchVm::simulateSearchReady(int token, int total, int page, const QString &err)
{
    HandleSearchReady(err.isEmpty(), {}, total, page, err, token);
}

QStringList SearchVm::history() const
{
    return SearchHistory::Items();
}

void SearchVm::setOrder(const QString &order)
{
    if (order == order_)
        return;
    order_ = order;
    emit orderChanged();
}

void SearchVm::setSearchType(const QString &type)
{
    // 只接受 Python GetSearchReq2 注释里列出的 5 种；其它值一律当「不筛选」。
    static const QStringList kTypes = {QStringLiteral("site"), QStringLiteral("work"),
                                       QStringLiteral("author"), QStringLiteral("tag"),
                                       QStringLiteral("character")};
    const QString t = kTypes.contains(type) ? type : QString();
    if (t == searchType_)
        return;
    searchType_ = t;
    emit filterChanged();
}

void SearchVm::setYear(const QString &year)
{
    // 年份只接受 4 位数字；脏值（"abc" / "20x4" / 超长）一律按「不限」处理，
    // 不能把脏值原样发给服务端。
    const QString y = year.trimmed();
    const bool ok = y.size() == 4 && std::all_of(y.cbegin(), y.cend(),
                                                 [](QChar c) { return c.isDigit(); });
    const QString next = ok ? y : QString();
    if (next == year_)
        return;
    year_ = next;
    emit filterChanged();
}

void SearchVm::setMonth(const QString &month)
{
    // 月份只接受 1..12（可带前导零）；其余按「不限」处理。
    const QString m = month.trimmed();
    bool ok = false;
    const int v = m.toInt(&ok);
    const QString next = (ok && v >= 1 && v <= 12) ? QString::number(v) : QString();
    if (next == month_)
        return;
    month_ = next;
    emit filterChanged();
}

QString SearchVm::lastQueryForTest() const
{
    return lastQuery_;
}

void SearchVm::search(const QString &keyword)
{
    const QString kw = keyword.trimmed();
    if (kw.isEmpty())
        return;
    query_ = kw;
    emit queryChanged();

    SearchHistory::Add(kw);
    emit historyChanged();

    const int token = ++generation_;
    loading_ = true;
    loadingMore_ = false;
    error_.clear();
    lastQuery_ = QStringLiteral("o=%1;type=%2;y=%3;m=%4")
                     .arg(order_, searchType_, year_, month_);
    emit stateChanged();
    AppContext::I().api()->Search(kw, 1, order_, token, searchType_, year_, month_);
}

void SearchVm::reset()
{
    ++generation_;   // 丢弃在途旧请求的迟到响应
    const bool hadQuery = !query_.isEmpty();
    query_.clear();
    total_ = 0;
    page_ = 0;
    loading_ = false;
    loadingMore_ = false;
    error_.clear();
    hasMore_ = false;
    lastQuery_.clear();
    if (results_)
        results_->setComics({});
    if (hadQuery)
        emit queryChanged();
    emit stateChanged();
}

void SearchVm::loadMore()
{
    if (loading_ || loadingMore_ || !hasMore_ || query_.isEmpty())
        return;
    loadingMore_ = true;
    emit stateChanged();
    AppContext::I().api()->Search(query_, page_ + 1, order_, generation_, searchType_, year_,
                                  month_);
}

void SearchVm::clearHistory()
{
    SearchHistory::Clear();
    emit historyChanged();
}

void SearchVm::removeHistory(const QString &keyword)
{
    SearchHistory::Remove(keyword);
    emit historyChanged();
}

void SearchVm::setCoverWidth(int w)
{
    results_->setCoverWidth(w);
}
