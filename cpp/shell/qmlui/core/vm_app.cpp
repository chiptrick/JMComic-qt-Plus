#include "vm_app.h"

#include "appcontext.h"
#include "jm_api.h"
#include "models.h"
#include "session.h"

AppVm &AppVm::I()
{
    static AppVm vm;
    return vm;
}

AppVm::AppVm() { Wire(); }

bool AppVm::loggedIn() const { return UserSession::User().loggedIn; }
QString AppVm::userName() const { return UserSession::User().name; }
QString AppVm::userTitle() const { return UserSession::User().title; }
int AppVm::coins() const { return UserSession::User().coins; }
int AppVm::level() const { return UserSession::User().level; }
int AppVm::favorites() const { return UserSession::User().favorites; }
int AppVm::favoritesMax() const { return UserSession::User().favoritesMax; }
bool AppVm::signedToday() const { return UserSession::User().signedToday; }
QString AppVm::expiredReason() const { return UserSession::User().expiredReason; }
QString AppVm::proxyName() const { return UserSession::User().proxy; }
QString AppVm::proxyImgName() const { return UserSession::User().proxyImg; }

void AppVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::LoginReady, this,
            [this](bool ok, const JmUserInfo &user, const QString &err) {
                busy_ = false;
                emit busyChanged();
                if (!ok) {
                    emit loginFailed(err);
                    emit toast(QStringLiteral("登录失败：%1").arg(err), QStringLiteral("danger"));
                    return;
                }
                UserState &u = UserSession::Ref();
                u.loggedIn = true;
                if (!user.name.isEmpty())
                    u.name = user.name;
                u.avs = QString::fromLatin1(AppContext::I().api()->Avs());
                u.uid = AppContext::I().api()->Uid() != 0 ? AppContext::I().api()->Uid()
                                                         : user.uid;
                u.signedToday = false;
                if (user.hasProfile) {
                    u.title = user.levelName.isEmpty() ? QStringLiteral("已登录")
                                                       : user.levelName;
                    u.coins = user.coins;
                    u.level = user.level;
                    u.favorites = user.favorites;
                    u.favoritesMax = user.favoritesMax;
                    u.exp = user.exp;
                    u.nextExp = user.nextExp;
                } else if (u.title.isEmpty()) {
                    u.title = QStringLiteral("已登录");
                }
                SessionStore::Save();
                SessionStore::ClearExpiredFlag();
                emit userChanged();
                emit loginSucceeded();
                emit toast(QStringLiteral("登录成功"), QStringLiteral("success"));

                AppContext::I().api()->FetchDailySign();
                // 登录响应里的收藏数可能是快照：拉一次列表校准并预热书架
                if (AppContext::I().api()->LoggedIn())
                    AppContext::I().api()->FavoriteFolder(1);
            });

    connect(api, &JmApi::DailyReady, this,
            [this](bool ok, bool signedToday, int, const QString &, const QString &err) {
                if (!ok) {
                    qWarning("sign: daily fail err=%s", qPrintable(err));
                    return;
                }
                UserSession::Ref().signedToday = signedToday;
                emit userChanged();
            });

    connect(api, &JmApi::SignReady, this,
            [this](bool ok, const QString &msg, const QString &err) {
                busy_ = false;
                emit busyChanged();
                if (!ok) {
                    emit toast(err.isEmpty() ? msg : err, QStringLiteral("danger"));
                    return;
                }
                UserSession::Ref().signedToday = true;
                emit userChanged();
                emit toast(msg.isEmpty() ? QStringLiteral("签到成功") : msg,
                           QStringLiteral("success"));
            });

    connect(api, &JmApi::SessionExpired, this, [this](const QString &message) {
        // 401 不等于用户想退出：保留凭证，只标记失效（SessionStore::MarkExpired）。
        // 任何在飞的登录/签到都必须收口，否则按钮会永久转圈。
        busy_ = false;
        emit busyChanged();
        SessionStore::MarkExpired(message);
        UserSession::Ref().loggedIn = false;
        emit userChanged();
        emit toast(QStringLiteral("登录态已失效，请重新登录"), QStringLiteral("danger"));
    });
}

void AppVm::login(const QString &user, const QString &password)
{
    if (busy_)
        return;
    busy_ = true;
    emit busyChanged();
    AppContext::I().api()->Login(user, password);
}

void AppVm::logout()
{
    busy_ = false;
    emit busyChanged();
    // 退出登录是危险操作：调用方（页面）必须先弹确认框，这里只做执行。
    // 必须同时清 API 侧凭证，否则进程内请求仍会带旧 AVS，LoggedIn() 仍为 true。
    if (JmApi *api = AppContext::I().api())
        api->ClearSession();
    SessionStore::Clear();
    UserSession::Ref().loggedIn = false;
    emit userChanged();
    emit toast(QStringLiteral("已退出登录"), QStringLiteral("text"));
}

void AppVm::sign()
{
    if (busy_)
        return;
    busy_ = true;
    emit busyChanged();
    AppContext::I().api()->SignDaily();
}

void AppVm::refreshDaily()
{
    if (UserSession::User().loggedIn)
        AppContext::I().api()->FetchDailySign();
}
