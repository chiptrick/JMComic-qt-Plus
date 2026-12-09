#include "vm_home.h"

#include "appcontext.h"
#include "comicmodel.h"
#include "jm_api.h"

HomeVm &HomeVm::I()
{
    static HomeVm vm;
    return vm;
}

HomeVm::HomeVm() { Wire(); }

void HomeVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::LatestReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int page, const QString &err) {
                if (page > 0) {
                    // 「加载更多」：只追加到最新上传分区，不影响首屏完成判定
                    if (ok && latestModel()) {
                        QVector<Comic> more;
                        for (const JmComicItem &it : items)
                            more.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                        latestModel()->appendComics(more);
                        if (items.isEmpty())
                            latestHasMore_ = false;
                    } else if (!ok) {
                        latestHasMore_ = false;
                    }
                    emit stateChanged();
                    return;
                }
                latestDone_ = true;
                if (!ok) {
                    latestError_ = err;
                    emit stateChanged();
                    return;
                }
                latestPage_ = 0;
                latestHasMore_ = !items.isEmpty();
                latestItems_.clear();
                for (const JmComicItem &it : items)
                    latestItems_.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                Rebuild();
            });

    connect(api, &JmApi::PromoteReady, this,
            [this](bool ok, const QVector<JmHomeBlock> &blocks, const QString &err) {
                promoteDone_ = true;
                if (!ok) {
                    promoteError_ = err;
                    emit stateChanged();
                    return;
                }
                promoteBlocks_ = blocks;
                Rebuild();
            });
}

void HomeVm::load()
{
    if (loading_ || refreshing_)
        return;
    if (!sections_.isEmpty())
        refreshing_ = true;
    else
        loading_ = true;
    latestDone_ = false;
    promoteDone_ = false;
    latestError_.clear();
    promoteError_.clear();
    emit stateChanged();

    AppContext::I().api()->FetchPromote(0);
    AppContext::I().api()->FetchLatestPage(0);
}

void HomeVm::refresh()
{
    if (loading_ || refreshing_)
        return;
    sections_.clear();
    qDeleteAll(models_);
    models_.clear();
    latestItems_.clear();
    promoteBlocks_.clear();
    latestModel_ = nullptr;
    emit sectionsChanged();
    load();
}

void HomeVm::loadMoreLatest()
{
    if (!latestHasMore_ || loading_ || refreshing_)
        return;
    AppContext::I().api()->FetchLatestPage(latestPage_ + 1);
    latestPage_ += 1;
}

void HomeVm::setCoverWidth(int w)
{
    coverW_ = qMax(96, w);
    for (ComicListModel *m : models_)
        m->setCoverWidth(coverW_);
}

void HomeVm::Rebuild()
{
    if (!latestDone_ || !promoteDone_)
        return;

    loading_ = false;
    refreshing_ = false;

    qDeleteAll(models_);
    models_.clear();
    sections_.clear();
    latestModel_ = nullptr;

    if (!latestItems_.isEmpty()) {
        auto *m = new ComicListModel(this);
        m->setCoverWidth(coverW_);
        m->setComics(latestItems_);
        models_.append(m);
        latestModel_ = m;
        sections_.append(QVariantMap{
            {QStringLiteral("title"), QStringLiteral("最新上传")},
            {QStringLiteral("kind"), QStringLiteral("latest")},
            {QStringLiteral("model"), QVariant::fromValue(m)},
            {QStringLiteral("hasMore"), latestHasMore_},
        });
    }

    for (const JmHomeBlock &b : promoteBlocks_) {
        // 与 Python filterTypes 一致：小说 / 文库区块不进首页
        if (b.type == QLatin1String("novels") || b.type == QLatin1String("library"))
            continue;
        QVector<Comic> comics;
        for (const JmComicItem &it : b.items)
            comics.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
        if (comics.isEmpty())
            continue;
        auto *m = new ComicListModel(this);
        m->setCoverWidth(coverW_);
        m->setComics(comics);
        models_.append(m);
        sections_.append(QVariantMap{
            {QStringLiteral("title"), b.title},
            {QStringLiteral("kind"), QStringLiteral("promo")},
            {QStringLiteral("model"), QVariant::fromValue(m)},
            {QStringLiteral("hasMore"), false},
        });
    }

    if (sections_.isEmpty()) {
        // 接口没给内容就如实报错：首页不保留任何本地样例条目。
        error_ = latestError_.isEmpty()
                     ? (promoteError_.isEmpty() ? QStringLiteral("接口没有返回首页内容，请稍后重试。")
                                                : promoteError_)
                     : latestError_;
    } else {
        error_.clear();
    }

    emit sectionsChanged();
    emit stateChanged();
}
