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
                    comments_.append(QVariantMap{
                        {QStringLiteral("id"), c.id},
                        {QStringLiteral("user"), c.user},
                        {QStringLiteral("levelName"), c.levelName},
                        {QStringLiteral("content"), c.content},
                        {QStringLiteral("likes"), c.likes},
                        {QStringLiteral("addTime"), c.addTime},
                    });
                }
                emit changed();
                emit stateChanged();
            });

    connect(api, &JmApi::CommentSendReady, this,
            [this](bool ok, const QString &message, const QString &err) {
                sending_ = false;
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
    const QString t = text.trimmed();
    if (t.isEmpty() || albumId_.isEmpty() || sending_)
        return false;
    if (!UserSession::User().loggedIn) {
        emit toast(QStringLiteral("请先登录"), QStringLiteral("danger"));
        return false;
    }
    sending_ = true;
    emit stateChanged();
    AppContext::I().api()->SendComment(albumId_, t);
    return true;
}
