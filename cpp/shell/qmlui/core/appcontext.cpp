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
#include "ua_pool.h"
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
    // UA 池：默认固定一条（与改造前逐字节一致），开了 round / random 之后每次请求换一条
    api_->SetUserAgentProvider([] { return UaPool::Next(); });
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
                // page=1：page=0 在部分边缘节点会直接 500，且 Python 默认也是 1
                api_->FavoriteFolder(1);
        });
    }
}

void AppContext::ApplyProxySettings()
{
    ProxyConfig::Load();
    ProxyConfig::SyncDohClient();
    // 代理类型（无 / HTTP / Socks5 / 系统）是进程级的：必须在任何请求发出前装好，
    // 而且每次改设置都要重新装一次（工厂每次请求都会重新读配置）。
    ProxyConfig::ApplyNetworkProxy();
    if (!api_)
        return;

    const ProxyLine api = ProxyConfig::LineAt(ProxyConfig::ApiLine());
    const ProxyLine img = ProxyConfig::LineAt(ProxyConfig::ImgLine());
    const bool customApi = !ProxyConfig::CustomApiDomain().isEmpty();
    const bool customImg = !ProxyConfig::CustomImgDomain().isEmpty();
    const QString apiBase = ProxyConfig::EffectiveApiBase(ProxyConfig::ApiLine());
    const QString imgBase = ProxyConfig::EffectiveImgBase(ProxyConfig::ImgLine());
    UserState &u = UserSession::Ref();
    u.proxy = customApi ? QStringLiteral("自定义域名") : api.name;
    u.proxyImg = customImg ? QStringLiteral("自定义域名") : img.name;

    // 路由优先级集中在 ProxyConfig::ResolveRoute（反代 > 系统代理 > IP 覆盖 > 直连）
    const RoutePlan apiPlan =
        ProxyConfig::ResolveRoute(QUrl(apiBase + QStringLiteral("/")), true);
    api_->SetDomains({QUrl(apiBase).host()});
    api_->SetImageDomains({QUrl(imgBase).host()});
    // 自定义域名是用户自己填的入口：不再叠加线路 6 的反代改写与节点 IP 覆盖，
    // 否则会把请求引到用户没选过的主机上。
    if (customApi) {
        api_->SetProxyRoute(QString(), QString());
        api_->SetNodeOverride(QString(), false);
        return;
    }
    if (apiPlan.line == 6)
        api_->SetProxyRoute(ProxyConfig::ProxyApiDomain2(), QUrl(apiBase).host());
    else
        api_->SetProxyRoute(QString(), QString());
    api_->SetNodeOverride(apiPlan.viaDoh ? QString() : apiPlan.connectIp,
                          apiPlan.viaNode && !apiPlan.viaDoh);
}
