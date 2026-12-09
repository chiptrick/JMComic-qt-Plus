#include "appcontext.h"

#include <QTimer>

#include "download_manager.h"
#include "jm_account.h"
#include "jm_api.h"
#include "models.h"
#include "net_client.h"
#include "node_tester.h"
#include "page_loader.h"
#include "proxy_config.h"
#include "session.h"
#include "update_checker.h"

AppContext &AppContext::I()
{
    static AppContext ctx;
    return ctx;
}

void AppContext::Init()
{
    if (api_)
        return;

    net_ = new NetClient(this);
    api_ = new JmApi(net_, this);
    pages_ = new PageLoader(api_, this);
    downloads_ = new DownloadManager(api_, this);
    updates_ = new UpdateChecker(this);
    account_ = new JmAccount(this);
    nodes_ = new NodeTester(this);

    connect(api_, &JmApi::Log, this, [](const QString &line) {
        qWarning("api: %s", qPrintable(line));
    });

    RestoreSession();
    ApplyProxySettings();
    downloads_->LoadPersisted();
}

void AppContext::RestoreSession()
{
    if (!api_)
        return;
    const UserState u = UserSession::User();
    if (!u.avs.isEmpty())
        api_->RestoreSession(u.avs.toLatin1(), u.name);
    api_->SetUid(u.uid);

    // 上次被标记失效但凭证还在：主动试一次鉴权接口做恢复探测。
    // 成功 → 收藏回调里自动恢复登录态；失败 → 维持未登录并保留凭证。
    if (!u.avs.isEmpty() && !u.loggedIn) {
        QTimer::singleShot(1200, this, [this] {
            if (api_ && !UserSession::User().avs.isEmpty())
                api_->FavoriteFolder(0);
        });
    }
}

void AppContext::ApplyProxySettings()
{
    ProxyConfig::Load();
    ProxyConfig::SyncDohClient();
    if (!api_)
        return;

    const ProxyLine api = ProxyConfig::LineAt(ProxyConfig::ApiLine());
    const ProxyLine img = ProxyConfig::LineAt(ProxyConfig::ImgLine());
    UserState &u = UserSession::Ref();
    u.proxy = api.name;
    u.proxyImg = img.name;

    // 路由优先级集中在 ProxyConfig::ResolveRoute（反代 > 系统代理 > IP 覆盖 > 直连）
    const RoutePlan apiPlan =
        ProxyConfig::ResolveRoute(QUrl(api.apiBase + QStringLiteral("/")), true);
    api_->SetDomains({QUrl(api.apiBase).host()});
    api_->SetImageDomains({QUrl(img.imgBase).host()});
    if (apiPlan.line == 6)
        api_->SetProxyRoute(ProxyConfig::ProxyApiDomain2(), QUrl(api.apiBase).host());
    else
        api_->SetProxyRoute(QString(), QString());
    api_->SetNodeOverride(apiPlan.viaDoh ? QString() : apiPlan.connectIp,
                          apiPlan.viaNode && !apiPlan.viaDoh);
}
