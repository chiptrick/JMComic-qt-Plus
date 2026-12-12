#include "vm_search.h"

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
    emit stateChanged();
    AppContext::I().api()->Search(kw, 1, order_, token);
}

void SearchVm::loadMore()
{
    if (loading_ || loadingMore_ || !hasMore_ || query_.isEmpty())
        return;
    loadingMore_ = true;
    emit stateChanged();
    AppContext::I().api()->Search(query_, page_ + 1, order_, generation_);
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
