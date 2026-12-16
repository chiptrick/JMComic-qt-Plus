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
    // 回归离线模式（JM_REGRESS_OFFLINE=1，见 main.cpp / Regression::UseIsolatedConfig）：
    // SyncDohClient 只把 DohClient 收敛到关闭状态（不预热、不拉 ECH），
    // ApplyNetworkProxy 安装的工厂在离线模式下固定返回本机死端口 Socks5。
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

    // 离线回归（C-01）：接口/图床域名与节点覆盖、反代一律钉死本机死端口（与
    // Regression::blockNetwork 同一口径）。Init 早于 main.cpp 的 blockNetwork，
    // 这里先钉一次，消掉 Init 与 blockNetwork 之间若有早发请求触网的窗口；后续设置页 /
    // 代理页再次 ApplyProxySettings 也不会把域名改回真实主机。页面状态（proxyName 等）
    // 仍按配置计算，不受影响。
    const bool offlineRegress = qEnvironmentVariableIntValue("JM_REGRESS_OFFLINE") > 0;
    if (offlineRegress) {
        api_->SetDomains({QStringLiteral("127.0.0.1:1")});
        api_->SetImageDomains({QStringLiteral("127.0.0.1:1")});
        api_->SetProxyRoute(QString(), QString());
        api_->SetNodeOverride(QString(), false);
        return;
    }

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
