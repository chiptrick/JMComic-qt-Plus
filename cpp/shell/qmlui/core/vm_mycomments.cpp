#include "vm_mycomments.h"

#include "appcontext.h"
#include "jm_api.h"
#include "models.h"

MyCommentsVm &MyCommentsVm::I()
{
    static MyCommentsVm vm;
    return vm;
}

MyCommentsVm::MyCommentsVm()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::MyCommentsReady, this,
            [this](bool ok, const QVector<JmComment> &items, int total, int page,
                   const QString &err) {
                Handle(ok, items, total, page, err);
            });
}

void MyCommentsVm::load()
{
    Fetch(1);
}

void MyCommentsVm::loadMore()
{
    if (loading_ || loadingMore_ || !hasMore_)
        return;
    Fetch(page_ + 1);
}

void MyCommentsVm::Fetch(int page)
{
    if (!UserSession::User().loggedIn) {
        comments_.clear();
        total_ = 0;
        page_ = 0;
        hasMore_ = false;
        loading_ = false;
        loadingMore_ = false;
        error_ = QStringLiteral("未登录");
        emit changed();
        emit stateChanged();
        return;
    }
    ++generation_;
    loading_ = page <= 1;
    loadingMore_ = page > 1;
    error_.clear();
    if (page <= 1) {
        comments_.clear();
        page_ = 0;
        total_ = 0;
        hasMore_ = false;
    }
    emit changed();
    emit stateChanged();
    AppContext::I().api()->FetchMyComments(qMax(1, page));
}

void MyCommentsVm::Handle(bool ok, const QVector<JmComment> &items, int total, int page,
                          const QString &err)
{
    loading_ = false;
    loadingMore_ = false;
    if (!ok) {
        error_ = err;
        emit stateChanged();
        return;
    }
    error_.clear();
    total_ = total;
    page_ = qMax(1, page);
    for (const JmComment &c : items) {
        QVariantList replies;
        for (const JmCommentReply &r : c.replies) {
            replies.append(QVariantMap{
                {QStringLiteral("id"), r.id},
                {QStringLiteral("user"), r.user},
                {QStringLiteral("content"), r.content},
            });
        }
        comments_.append(QVariantMap{
            {QStringLiteral("id"), c.id},
            {QStringLiteral("user"), c.user},
            {QStringLiteral("levelName"), c.levelName},
            {QStringLiteral("content"), c.content},
            {QStringLiteral("likes"), c.likes},
            {QStringLiteral("addTime"), c.addTime},
            {QStringLiteral("albumId"), c.albumId},
            {QStringLiteral("albumName"), c.albumName},
            {QStringLiteral("replies"), replies},
        });
    }
    // 本页一条都没回来时必须判定为到底，否则会对着空页无限翻页
    hasMore_ = !items.isEmpty() && (total > 0 ? (comments_.size() < total) : true);
    emit changed();
    emit stateChanged();
}
