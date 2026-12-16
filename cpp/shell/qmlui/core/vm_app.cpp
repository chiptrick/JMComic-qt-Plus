#include "vm_app.h"

#include <QDate>
#include <QVariantMap>

#include "account_store.h"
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

void AppVm::startupWarmup()
{
    if (startupWarmupQueued_)
        return;
    startupWarmupQueued_ = true;
    emit userChanged();
    // 启动预热由 Main.qml 的 Qt.callLater 在首屏请求入队之后调用一次；重复调用
    // 幂等。回归门禁同样走这条真实路径（/setting 落到本机死端口，不触网）。
    if (startupWarmupEnabled_) {
        if (JmApi *api = AppContext::I().api())
            api->FetchSetting();
    }
}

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

QVariantList AppVm::accounts() const
{
    QVariantList out;
    const QString active = AccountStore::Active();
    const QVector<AccountStore::Account> all = AccountStore::All();
    for (const AccountStore::Account &a : all) {
        out.append(QVariantMap{
            {QStringLiteral("name"), a.name},
            {QStringLiteral("title"), a.title},
            {QStringLiteral("level"), a.level},
            {QStringLiteral("coins"), a.coins},
            {QStringLiteral("active"), a.name == active},
        });
    }
    return out;
}

int AppVm::makeupLimit() const
{
    return makeupLimit_;
}

int AppVm::makeupUsed() const
{
    return makeupUsed_;
}

QVariantList AppVm::signRecord() const
{
    QVariantList out;
    for (auto it = signRecord_.constBegin(); it != signRecord_.constEnd(); ++it) {
        out.append(QVariantMap{
            {QStringLiteral("day"), it.key()},
            {QStringLiteral("signed"), it.value()},
        });
    }
    return out;
}

bool AppVm::canSignAgain() const
{
    if (!UserSession::User().loggedIn)
        return false;
    if (makeupLimit_ > 0 && makeupUsed_ >= makeupLimit_)
        return false;
    return JmApi::PickMakeupDay(signRecord_, QDate::currentDate().day()) > 0;
}

void AppVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    // 会话恢复探测：启动时 /favorite 成功 = session.ini 里的 AVS 仍然有效。
    // AppContext 只在 loggedIn=false 且 avs 非空时发一次探测；旧实现只恢复了
    // JmApi 的 Cookie，没有把 UI 的 loggedIn 写回——表现就是「登录信息还在，
    // 但重启后仍显示未登录」。这里真正恢复内存/磁盘状态。
    connect(api, &JmApi::FavoriteFolderListReady, this,
            [this](bool ok, const QVector<JmComicItem> &, int, const QString &,
                   const QVector<JmFavoriteFolder> &, const QString &) {
                if (!ok)
                    return;
                UserState &u = UserSession::Ref();
                if (u.loggedIn || u.avs.isEmpty())
                    return;
                u.loggedIn = true;
                u.expiredReason.clear();
                u.expiredAt.clear();
                SessionStore::Save();
                SessionStore::ClearExpiredFlag();
                emit userChanged();
                emit toast(u.name.isEmpty()
                               ? QStringLiteral("已恢复登录状态")
                               : QStringLiteral("已恢复登录：%1").arg(u.name),
                           QStringLiteral("success"));
                AppContext::I().api()->FetchDailySign();
            });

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

        // 多账号：登录成功就把凭证存进账号表（上限 5 个，满了只提示不覆盖）
        AccountStore::Account acc;
        acc.name = u.name;
        acc.uid = u.uid;
        acc.avs = u.avs;
        acc.title = u.title;
        acc.coins = u.coins;
        acc.level = u.level;
        acc.favorites = u.favorites;
        acc.favoritesMax = u.favoritesMax;
        acc.exp = u.exp;
        acc.nextExp = u.nextExp;
        QString accErr;
        if (!acc.avs.isEmpty() && AccountStore::Save(acc, &accErr))
            AccountStore::SetActive(acc.name);
        else if (!accErr.isEmpty())
            emit toast(accErr, QStringLiteral("danger"));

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

    connect(api, &JmApi::DailyDetailReady, this,
            [this](bool ok, int, int limit, int used, const QMap<int, bool> &record,
                   const QString &) {
        if (ok) {
            makeupLimit_ = limit;
            makeupUsed_ = used;
            signRecord_ = record;
        }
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

    connect(api, &JmApi::SignAgainReady, this,
            [this](bool ok, const QString &msg, const QString &err) {
        busy_ = false;
        emit busyChanged();
        if (!ok) {
            emit toast(err.isEmpty() ? msg : err, QStringLiteral("danger"));
            // 失败后额度/记录以服务端为准：重新拉一次
            AppContext::I().api()->FetchDailySign();
            return;
        }
        emit userChanged();
        emit toast(msg.isEmpty() ? QStringLiteral("补签成功") : msg, QStringLiteral("success"));
        AppContext::I().api()->FetchDailySign();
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
    // 补签额度与签到记录属于上一个账号：退出后必须清掉
    makeupLimit_ = 0;
    makeupUsed_ = 0;
    signRecord_.clear();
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

void AppVm::signAgain()
{
    if (busy_)
        return;
    JmApi *api = AppContext::I().api();
    if (!api || !UserSession::User().loggedIn) {
        emit toast(QStringLiteral("请先登录"), QStringLiteral("danger"));
        return;
    }
    const QDate today = QDate::currentDate();
    const int day = JmApi::PickMakeupDay(signRecord_, today.day());
    if (day <= 0) {
        emit toast(QStringLiteral("本月没有可补签的日子"), QStringLiteral("text"));
        return;
    }
    if (makeupLimit_ > 0 && makeupUsed_ >= makeupLimit_) {
        emit toast(QStringLiteral("本月补签次数已用完（%1/%2）")
                       .arg(makeupUsed_).arg(makeupLimit_),
                   QStringLiteral("danger"));
        return;
    }
    busy_ = true;
    emit busyChanged();
    api->SignDailyAgain(JmApi::MakeupDate(today.year(), today.month(), day));
}

void AppVm::refreshDaily()
{
    if (UserSession::User().loggedIn)
        AppContext::I().api()->FetchDailySign();
}

bool AppVm::switchAccount(const QString &name)
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return false;
    const AccountStore::Account acc = AccountStore::Get(name);
    if (acc.name.isEmpty() || acc.avs.isEmpty()) {
        emit toast(QStringLiteral("账号不存在或凭证已失效"), QStringLiteral("danger"));
        return false;
    }
    // 换账号 = 换凭证：必须先清掉进程内旧 AVS，否则后续请求会带错会话
    api->ClearSession();
    api->RestoreSession(acc.avs.toLatin1(), acc.name);
    api->SetUid(acc.uid);
    // 补签额度与签到记录同样属于旧账号
    makeupLimit_ = 0;
    makeupUsed_ = 0;
    signRecord_.clear();

    UserState &u = UserSession::Ref();
    u.loggedIn = true;
    u.name = acc.name;
    u.title = acc.title.isEmpty() ? QStringLiteral("已登录") : acc.title;
    u.avs = acc.avs;
    u.uid = acc.uid;
    u.coins = acc.coins;
    u.level = acc.level;
    u.favorites = acc.favorites;
    u.favoritesMax = acc.favoritesMax;
    u.exp = acc.exp;
    u.nextExp = acc.nextExp;
    u.signedToday = false;
    u.expiredReason.clear();
    u.expiredAt.clear();

    SessionStore::Save();
    SessionStore::ClearExpiredFlag();
    AccountStore::SetActive(acc.name);
    emit userChanged();
    emit toast(QStringLiteral("已切换到 %1").arg(acc.name), QStringLiteral("success"));
    api->FetchDailySign();
    api->FavoriteFolder(1);
    return true;
}

bool AppVm::removeAccount(const QString &name)
{
    if (!AccountStore::Remove(name)) {
        emit toast(QStringLiteral("账号不存在"), QStringLiteral("danger"));
        return false;
    }
    emit userChanged();
    emit toast(QStringLiteral("已删除账号 %1").arg(name), QStringLiteral("text"));
    return true;
}
