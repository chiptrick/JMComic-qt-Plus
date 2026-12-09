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

    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::SerializationReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, int page,
                   const QString &err) {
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
            });
}

void CategoryVm::loadWeekly(int day)
{
    day_ = qBound(0, day, 7);
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FetchSerialization(day_, QStringLiteral("all"), 1);
}

void CategoryVm::setCoverWidth(int w)
{
    weekly_->setCoverWidth(w);
}
