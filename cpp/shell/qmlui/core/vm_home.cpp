#include "vm_home.h"

#include "appcontext.h"
#include "comicmodel.h"
#include "jm_api.h"

#include <QTimer>

HomeVm &HomeVm::I()
{
    static HomeVm vm;
    return vm;
}

HomeVm::HomeVm()
{
    timeout_ = new QTimer(this);
    timeout_->setSingleShot(true);
    timeout_->setInterval(15000);
    connect(timeout_, &QTimer::timeout, this, &HomeVm::OnTimeout);
    Wire();
}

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
                    // 两个请求都回来（即使都失败）也必须收口，不能让 loading 永久为 true。
                    Rebuild();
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
                    Rebuild();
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
    ++loadCount_;
    if (!sections_.isEmpty())
        refreshing_ = true;
    else
        loading_ = true;
    latestDone_ = false;
    promoteDone_ = false;
    latestError_.clear();
    promoteError_.clear();
    if (timeout_)
        timeout_->start();
    emit stateChanged();

    AppContext::I().api()->FetchPromote(0);
    AppContext::I().api()->FetchLatestPage(0);
}

void HomeVm::refresh()
{
    if (loading_ || refreshing_)
        return;
    // 保留旧内容作为刷新覆盖态：等新数据齐了一次性替换，列表不先清空再重建。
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

    if (timeout_)
        timeout_->stop();
    loading_ = false;
    refreshing_ = false;

    QVector<QVector<Comic>> lists;
    QStringList titles;
    QStringList kinds;
    if (!latestItems_.isEmpty()) {
        lists.append(latestItems_);
        titles.append(QStringLiteral("最新上传"));
        kinds.append(QStringLiteral("latest"));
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
        lists.append(comics);
        titles.append(b.title);
        kinds.append(QStringLiteral("promo"));
    }

    // 区块数不变时复用模型：refresh 只发 dataChanged/insert，不整块 reset。
    if (models_.size() != lists.size()) {
        qDeleteAll(models_);
        models_.clear();
        for (int i = 0; i < lists.size(); ++i)
            models_.append(new ComicListModel(this));
    }

    sections_.clear();
    latestModel_ = nullptr;
    for (int i = 0; i < lists.size(); ++i) {
        ComicListModel *m = models_.at(i);
        m->setCoverWidth(coverW_);
        m->setComics(lists.at(i));
        const bool isLatest = kinds.at(i) == QLatin1String("latest");
        if (isLatest)
            latestModel_ = m;
        sections_.append(QVariantMap{
            {QStringLiteral("title"), titles.at(i)},
            {QStringLiteral("kind"), kinds.at(i)},
            {QStringLiteral("model"), QVariant::fromValue(m)},
            {QStringLiteral("hasMore"), isLatest ? latestHasMore_ : false},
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

void HomeVm::OnTimeout()
{
    if (!loading_ && !refreshing_)
        return;
    loading_ = false;
    refreshing_ = false;
    if (sections_.isEmpty() && error_.isEmpty())
        error_ = QStringLiteral("请求超时，请检查网络后重试。");
    emit stateChanged();
}
