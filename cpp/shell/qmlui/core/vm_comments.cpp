#include "vm_comments.h"

#include "appcontext.h"
#include "jm_api.h"
#include "models.h"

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
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                total_ = total;
                if (page <= 1)
                    comments_.clear();
                for (const JmComment &c : items) {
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
                    comments_.append(QVariantMap{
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
                    });
                }
                emit changed();
                emit stateChanged();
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
                load(albumId_, 1);
            });
}

void CommentsVm::load(const QString &albumId, int page)
{
    if (albumId.isEmpty())
        return;
    if (albumId != albumId_) {
        // 换作品：回复目标属于上一部作品，必须清掉
        replyToId_.clear();
        replyToUser_.clear();
    }
    albumId_ = albumId;
    loading_ = true;
    error_.clear();
    if (page <= 1)
        comments_.clear();
    emit changed();
    emit stateChanged();
    AppContext::I().api()->FetchComments(albumId, qMax(1, page));
}

bool CommentsVm::send(const QString &text)
{
    return Send(text, QString());
}

bool CommentsVm::sendReply(const QString &text, const QString &commentId)
{
    const QString cid = commentId.trimmed();
    if (cid.isEmpty())
        return Send(text, QString());
    return Send(text, cid);
}

bool CommentsVm::Send(const QString &text, const QString &replyTo)
{
    const QString t = text.trimmed();
    if (t.isEmpty() || albumId_.isEmpty())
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
    AppContext::I().api()->SendComment(albumId_, t, replyTo);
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
