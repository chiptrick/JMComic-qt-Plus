#include "vm_comicactions.h"

#include "appcontext.h"
#include "jm_api.h"
#include "models.h"

ComicActions &ComicActions::I()
{
    static ComicActions a;
    return a;
}

ComicActions::ComicActions()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::FavoriteAddReady, this,
            [this](bool ok, const QString &albumId, const QString &err) {
        // 只释放本作品：并发收藏另一本时不能被一次响应整体放行。
        pending_.remove(albumId);
        if (ok) {
            emit toast(QStringLiteral("已加入收藏"), QStringLiteral("success"));
            // 收藏数会变：刷新一次列表校准
            if (AppContext::I().api()->LoggedIn())
                AppContext::I().api()->FavoriteFolder(1);
            return;
        }
        emit toast(err.isEmpty() ? QStringLiteral("收藏失败") : err, QStringLiteral("danger"));
    });
}

void ComicActions::addFavorite(const QString &albumId, const QString &folderId)
{
    if (albumId.isEmpty())
        return;
    if (!UserSession::User().loggedIn) {
        emit loginRequired();
        return;
    }
    // 防连点：旧层连点会重复发 /favorite
    if (pending_.contains(albumId))
        return;
    pending_.insert(albumId);
    ++addRequests_;
    AppContext::I().api()->FavoriteAdd(albumId, folderId);
}
