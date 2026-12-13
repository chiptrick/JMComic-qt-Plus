#include "vm_comments.h"

#include "appcontext.h"
#include "jm_api.h"
#include "models.h"

namespace {

// 一条评论（父）→ QML 可用的 map；回复列表单独由 ReplyList 取。
QVariantMap CommentMap(const JmComment &c)
{
    QVariantList replies;
    for (const JmCommentReply &r : c.replies) {
        replies.append(QVariantMap{
            {QStringLiteral("id"), r.id},
            {QStringLiteral("uid"), r.uid},
            {QStringLiteral("user"), r.user},
            {QStringLiteral("levelName"), r.levelName},
            {QStringLiteral("content"), r.content},
            {QStringLiteral("likes"), r.likes},
            {QStringLiteral("addTime"), r.addTime},
        });
    }
    return QVariantMap{
        {QStringLiteral("id"), c.id},
        {QStringLiteral("uid"), c.uid},
        {QStringLiteral("user"), c.user},
        {QStringLiteral("levelName"), c.levelName},
        {QStringLiteral("content"), c.content},
        {QStringLiteral("likes"), c.likes},
        {QStringLiteral("addTime"), c.addTime},
        {QStringLiteral("albumId"), c.albumId},
        {QStringLiteral("albumName"), c.albumName},
        {QStringLiteral("replies"), replies},
    };
}

}  // namespace

CommentsVm &CommentsVm::I()
{
    static CommentsVm vm;
    return vm;
}

CommentsVm::CommentsVm()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::CommentsReady, this,
            [this](bool ok, const QVector<JmComment> &items, int total, int page,
                   const QString &albumId, const QString &err) {
                // 迟到响应：切作品后回来的旧评论直接丢
                if (albumId != albumId_)
                    return;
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
                if (page <= 1)
                    comments_.clear();
                for (const JmComment &c : items)
                    comments_.append(CommentMap(c));
                // 本页一条都没回来时必须判定为到底，否则会对着空页无限翻页
                hasMore_ =
                    !items.isEmpty() && (total > 0 ? (comments_.size() < total) : true);
                emit changed();
                emit stateChanged();
                ResolveSub();
            });

    connect(api, &JmApi::ForumReady, this,
            [this](bool ok, const QVector<JmComment> &items, int total, int page,
                   const QString &mode, const QString &err) {
                // 迟到响应：快速切「所有/漫画/闲聊」时旧 mode 的结果直接丢
                if (mode != forumMode_)
                    return;
                forumLoading_ = false;
                forumLoadingMore_ = false;
                if (!ok) {
                    forumError_ = err;
                    emit forumStateChanged();
                    return;
                }
                forumError_.clear();
                forumTotal_ = total;
                forumPage_ = qMax(1, page);
                if (page <= 1)
                    forumComments_.clear();
                for (const JmComment &c : items)
                    forumComments_.append(CommentMap(c));
                // 本页一条都没回来时必须判定为到底，否则会对着空页无限翻页
                forumHasMore_ = !items.isEmpty()
                    && (total > 0 ? (forumComments_.size() < total) : true);
                emit forumChanged();
                emit forumStateChanged();
                ResolveSub();
            });

    connect(api, &JmApi::CommentSendReady, this,
            [this](bool ok, const QString &message, const QString &err) {
                sending_ = false;
                // 回复目标在本次发送结束（无论成败）后都清掉：留着会让用户
                // 以为下一条还是回复同一个人。
                replyToId_.clear();
                replyToUser_.clear();
                emit stateChanged();
                if (!ok) {
                    emit toast(err.isEmpty() ? QStringLiteral("发送失败") : err,
                               QStringLiteral("danger"));
                    return;
                }
                emit toast(message.isEmpty() ? QStringLiteral("评论已发送") : message,
                           QStringLiteral("success"));
                // 子评论页里发的回复：服务端没有「按父评论拉回复」的接口，
                // 只能重拉它所属的列表再重新定位父评论。
                if (!subCommentId_.isEmpty()) {
                    if (subFromForum_)
                        loadForum(forumMode_, 1);
                    else
                        load(albumId_, 1);
                    return;
                }
                load(albumId_, 1);
            });
}

QVariantList CommentsVm::ReplyList(const QVariantMap &parent)
{
    return parent.value(QStringLiteral("replies")).toList();
}

void CommentsVm::load(const QString &albumId, int page)
{
    if (albumId.isEmpty()) {
        // 空作品 id 不会发请求，但上一部作品留下的 loading 必须收口，
        // 否则界面会对着一个永远不会回来的请求永久转圈。
        loading_ = false;
        loadingMore_ = false;
        error_ = QStringLiteral("缺少作品 ID");
        emit stateChanged();
        return;
    }
    if (albumId != albumId_) {
        // 换作品：回复目标属于上一部作品，必须清掉
        replyToId_.clear();
        replyToUser_.clear();
    }
    albumId_ = albumId;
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
    AppContext::I().api()->FetchComments(albumId, qMax(1, page));
}

void CommentsVm::loadMore()
{
    if (albumId_.isEmpty() || loading_ || loadingMore_ || !hasMore_)
        return;
    load(albumId_, page_ + 1);
}

void CommentsVm::loadForum(const QString &mode, int page)
{
    // 只接受 Python readMode 列表里的三种；脏值按「所有」处理，不能原样发给服务端。
    static const QStringList kModes = {QStringLiteral("all"), QStringLiteral("manhua"),
                                       QStringLiteral("chat")};
    const QString m = kModes.contains(mode) ? mode : QStringLiteral("all");
    forumMode_ = m;
    forumLoading_ = page <= 1;
    forumLoadingMore_ = page > 1;
    forumError_.clear();
    if (page <= 1) {
        forumComments_.clear();
        forumPage_ = 0;
        forumTotal_ = 0;
        forumHasMore_ = false;
    }
    emit forumChanged();
    emit forumStateChanged();
    AppContext::I().api()->FetchForum(qMax(1, page), m);
}

void CommentsVm::loadMoreForum()
{
    if (forumLoading_ || forumLoadingMore_ || !forumHasMore_)
        return;
    loadForum(forumMode_, forumPage_ + 1);
}

bool CommentsVm::loadSub(const QString &commentId)
{
    const QString cid = commentId.trimmed();
    subCommentId_ = cid;
    subParent_.clear();
    subReplies_.clear();
    subError_.clear();
    if (cid.isEmpty()) {
        subError_ = QStringLiteral("缺少评论 ID");
        emit subChanged();
        return false;
    }
    if (ResolveSub())
        return true;
    subError_ = QStringLiteral("这条评论不在已加载的列表里");
    emit subChanged();
    return false;
}

void CommentsVm::clearSub()
{
    if (subCommentId_.isEmpty() && subParent_.isEmpty() && subReplies_.isEmpty())
        return;
    subCommentId_.clear();
    subParent_.clear();
    subReplies_.clear();
    subError_.clear();
    emit subChanged();
}

bool CommentsVm::ResolveSub()
{
    if (subCommentId_.isEmpty())
        return false;
    // 先在作品评论里找，再在全站评论里找：两个列表都可能带这条父评论。
    for (int pass = 0; pass < 2; ++pass) {
        const QVariantList &list = pass == 0 ? comments_ : forumComments_;
        for (const QVariant &v : list) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString() != subCommentId_)
                continue;
            subFromForum_ = pass == 1;
            subParent_ = m;
            subReplies_ = ReplyList(m);
            subError_.clear();
            emit subChanged();
            return true;
        }
    }
    return false;
}

bool CommentsVm::send(const QString &text)
{
    return Send(text, QString(), albumId_);
}

bool CommentsVm::sendReply(const QString &text, const QString &commentId)
{
    const QString cid = commentId.trimmed();
    if (cid.isEmpty())
        return Send(text, QString(), albumId_);
    return Send(text, cid, albumId_);
}

bool CommentsVm::sendSubReply(const QString &text)
{
    if (subCommentId_.isEmpty())
        return false;
    // 全站评论里的父评论属于另一部作品：aid 必须取它自己的 albumId，
    // 用当前作品页的 albumId_ 会把回复发到别的作品下面。
    QString aid = subParent_.value(QStringLiteral("albumId")).toString().trimmed();
    if (aid.isEmpty())
        aid = albumId_;
    return Send(text, subCommentId_, aid);
}

bool CommentsVm::Send(const QString &text, const QString &replyTo, const QString &albumId)
{
    const QString t = text.trimmed();
    const QString aid = albumId.trimmed();
    if (t.isEmpty() || aid.isEmpty())
        return false;
    // 防连点：一次只允许一条在飞（回复同样走这条通道）
    if (sending_)
        return false;
    if (!UserSession::User().loggedIn) {
        emit toast(QStringLiteral("请先登录"), QStringLiteral("danger"));
        return false;
    }
    sending_ = true;
    emit stateChanged();
    AppContext::I().api()->SendComment(aid, t, replyTo);
    return true;
}

void CommentsVm::setReplyTarget(const QString &commentId, const QString &user)
{
    const QString cid = commentId.trimmed();
    if (cid.isEmpty())
        return;
    replyToId_ = cid;
    replyToUser_ = user.trimmed();
    emit stateChanged();
}

void CommentsVm::clearReplyTarget()
{
    if (replyToId_.isEmpty() && replyToUser_.isEmpty())
        return;
    replyToId_.clear();
    replyToUser_.clear();
    emit stateChanged();
}
