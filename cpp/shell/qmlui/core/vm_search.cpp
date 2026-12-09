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
                   const QString &err) {
                // 迟到响应：只有最后一次发起的搜索算数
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
            });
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

    generation_ += 1;
    loading_ = true;
    loadingMore_ = false;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->Search(kw, 1, order_);
}

void SearchVm::loadMore()
{
    if (loading_ || loadingMore_ || !hasMore_ || query_.isEmpty())
        return;
    loadingMore_ = true;
    emit stateChanged();
    AppContext::I().api()->Search(query_, page_ + 1, order_);
}

void SearchVm::clearHistory()
{
    SearchHistory::Clear();
    emit historyChanged();
}

void SearchVm::removeHistory(const QString &keyword)
{
    QStringList items = SearchHistory::Items();
    items.removeAll(keyword);
    SearchHistory::Clear();
    for (const QString &it : items)
        SearchHistory::Add(it);
    emit historyChanged();
}

void SearchVm::setCoverWidth(int w)
{
    results_->setCoverWidth(w);
}
