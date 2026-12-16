#include "vm_proxy.h"

#include <QRegularExpression>

#include "appcontext.h"
#include "node_tester.h"
#include "proxy_config.h"

namespace {

// 旧层对自定义 IP 零校验（SetCustomIpText 原样落盘）。这里做真实校验：
// 只接受 IPv4 / IPv6 字面量，其余一律拒绝并说明原因。
bool IsIpLiteral(const QString &s)
{
    static const QRegularExpression ipv4(
        QStringLiteral("^((25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)\\.){3}"
                       "(25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)$"));
    static const QRegularExpression ipv6(
        QStringLiteral("^[0-9A-Fa-f:]+$"));
    if (ipv4.match(s).hasMatch())
        return true;
    // IPv6 至少要有两个冒号，且只含十六进制与冒号
    return ipv6.match(s).hasMatch() && s.count(QLatin1Char(':')) >= 2;
}

}  // namespace

ProxyVm &ProxyVm::I()
{
    static ProxyVm vm;
    return vm;
}

ProxyVm::ProxyVm()
{
    Wire();
    Rebuild();
}

void ProxyVm::Wire()
{
    NodeTester *t = AppContext::I().nodes();
    if (!t)
        return;

    connect(t, &NodeTester::LinesFinished, this, [this] {
        if (!testingLines_)
            return;   // 已取消：在飞结果作废
        testingLines_ = false;
        Rebuild();
        emit stateChanged();
    });
    connect(t, &NodeTester::LineResult, this, [this](int, const LineTestResult &) { Rebuild(); });
    connect(t, &NodeTester::LineResultsReady, this,
            [this](const QVector<LineTestResult> &) { Rebuild(); });

    // 节点列表就绪：直接采用测速器给出的快照，而不是等 FinishNodes 写回
    // Results()。否则“点了节点测速但列表一直空着”，在 Android 上尤其明显。
    connect(t, &NodeTester::NodeListReady, this, [this](const QVector<NodeResult> &nodes) {
        liveNodes_ = nodes;
        Rebuild();
    });
    connect(t, &NodeTester::NodeUpdated, this, [this](const NodeResult &r) {
        for (NodeResult &n : liveNodes_) {
            if (n.ip == r.ip) {
                n = r;
                break;
            }
        }
        Rebuild();
    });
    connect(t, &NodeTester::NodesFinished, this,
            [this](const QVector<NodeResult> &sorted, const QString &selected) {
                if (!testingNodes_)
                    return;   // 已取消：不选节点、不弹成功 toast
                liveNodes_ = sorted;
                testingNodes_ = false;
                ProxyConfig::SetSelectedIp(selected);
                Rebuild();
                emit stateChanged();
                emit toast(QStringLiteral("节点测速完成，已选最优"), QStringLiteral("success"));
            });
}

void ProxyVm::Rebuild()
{
    lines_.clear();
    for (int idx : ProxyConfig::DisplayOrder()) {
        const ProxyLine l = ProxyConfig::LineAt(idx);
        lines_.append(QVariantMap{
            {QStringLiteral("index"), l.index},
            {QStringLiteral("name"), l.name},
            {QStringLiteral("apiBase"), l.apiBase},
            {QStringLiteral("imgBase"), l.imgBase},
            {QStringLiteral("cdn"), l.cdn},
            {QStringLiteral("proxy"), l.proxy},
        });
    }

    lineResults_.clear();
    const QVector<LineTestResult> lr = ProxyConfig::LineResults();
    for (const LineTestResult &r : lr) {
        // IP分流（5）由节点列表单独展示；旧版本写回的结果也要过滤掉。
        if (r.index == 5)
            continue;
        lineResults_.append(QVariantMap{
            {QStringLiteral("index"), r.index},
            {QStringLiteral("name"), ProxyConfig::LineAt(r.index).name},
            {QStringLiteral("pingOk"), r.pingOk},
            {QStringLiteral("delayMs"), r.delayMs},
            {QStringLiteral("pingText"), r.pingText},
            {QStringLiteral("speedOk"), r.speedOk},
            {QStringLiteral("speedText"), r.speedText},
            {QStringLiteral("error"), r.error},
        });
    }

    nodes_.clear();
    const QString sel = ProxyConfig::SelectedIp();
    // 三级回落：本轮/上次测速快照 → 已保存的测速结果 → 内置 + 自定义 + 优选全量。
    // 最后一级是 Android 首次启动能看到节点列表的关键（此时 ui.ini 还没有
    // proxy/results，旧实现会直接显示“还没有节点数据”）。
    QVector<NodeResult> all;
    if (!liveNodes_.isEmpty())
        all = liveNodes_;
    else if (!ProxyConfig::Results().isEmpty())
        all = ProxyConfig::Results();
    else
        all = ProxyConfig::AllNodes();
    nodeTotal_ = all.size();
    regions_ = ProxyConfig::RegionNames(all);
    asns_ = ProxyConfig::AsnList(all);
    // 地区 / ASN 筛选只影响展示：测速结果与选中节点都原样保留，
    // 否则用户一筛就把自己选中的节点筛没了。
    QVector<NodeResult> shown = all;
    if (!regionFilter_.isEmpty())
        shown = ProxyConfig::FilterByRegion(shown, regionFilter_);
    if (!asnFilter_.isEmpty())
        shown = ProxyConfig::FilterByAsn(shown, asnFilter_);
    for (const NodeResult &n : shown) {
        nodes_.append(QVariantMap{
            {QStringLiteral("ip"), n.ip},
            {QStringLiteral("name"), n.name},
            {QStringLiteral("shortName"), n.ShortName()},
            {QStringLiteral("delayMs"), n.delayMs},
            {QStringLiteral("downloadMs"), n.downloadMs},
            {QStringLiteral("score"), n.Score()},
            {QStringLiteral("failed"), n.IsFail()},
            {QStringLiteral("country"), n.country},
            {QStringLiteral("asn"), n.asn},
            {QStringLiteral("selected"), n.ip == sel},
            // 未测速节点（内置列表）没有延迟/失败信息，界面显示“未测速”
            // 而不是“0 ms”。
            {QStringLiteral("tested"), n.delayMs > 0 || n.failed || n.downloadFailed},
        });
    }

    customIpText_ = ProxyConfig::CustomIpText();
    emit changed();
}

int ProxyVm::apiLine() const { return ProxyConfig::ApiLine(); }
int ProxyVm::imgLine() const { return ProxyConfig::ImgLine(); }
QString ProxyVm::selectedIp() const { return ProxyConfig::SelectedIp(); }
bool ProxyVm::echEnabled() const { return ProxyConfig::EchEnabled(); }
bool ProxyVm::http3Enabled() const { return ProxyConfig::Http3Enabled(); }
bool ProxyVm::dohEnabled() const { return ProxyConfig::DohEnabled(); }
QString ProxyVm::dohAddress() const { return ProxyConfig::DohAddress(); }
int ProxyVm::speedThreads() const { return ProxyConfig::SpeedThreads(); }
int ProxyVm::proxyMode() const { return int(ProxyConfig::Mode()); }
QString ProxyVm::proxyHost() const { return ProxyConfig::ProxyHost(); }
int ProxyVm::proxyPort() const { return ProxyConfig::ProxyPort(); }
QString ProxyVm::proxyUser() const { return ProxyConfig::ProxyUser(); }
QString ProxyVm::proxyPass() const { return ProxyConfig::ProxyPass(); }
QString ProxyVm::proxySummary() const { return ProxyConfig::ProxySummary(); }
QString ProxyVm::customApiDomain() const { return ProxyConfig::CustomApiDomain(); }
QString ProxyVm::customImgDomain() const { return ProxyConfig::CustomImgDomain(); }

void ProxyVm::setApiLine(int index)
{
    ProxyConfig::SetApiLine(index);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    Rebuild();
}

void ProxyVm::setImgLine(int index)
{
    ProxyConfig::SetImgLine(index);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    Rebuild();
}

void ProxyVm::setEchEnabled(bool on)
{
    ProxyConfig::SetEchEnabled(on);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    emit changed();
}

void ProxyVm::setHttp3Enabled(bool on)
{
    ProxyConfig::SetHttp3Enabled(on);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    emit changed();
}

void ProxyVm::setDohEnabled(bool on)
{
    ProxyConfig::SetDohEnabled(on);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    emit changed();
}

void ProxyVm::setDohAddress(const QString &url)
{
    const QString u = url.trimmed();
    // 旧层只查空值。这里要求是 https URL，避免把无效地址写进配置。
    if (!u.isEmpty() && !u.startsWith(QLatin1String("https://"))) {
        emit toast(QStringLiteral("DoH 地址必须以 https:// 开头"), QStringLiteral("danger"));
        return;
    }
    ProxyConfig::SetDohAddress(u);
    ProxyConfig::Save();
    emit changed();
}

void ProxyVm::setSpeedThreads(int n)
{
    ProxyConfig::SetSpeedThreads(ProxyConfig::ClampSpeedThreads(n));
    ProxyConfig::Save();
    emit changed();
}

void ProxyVm::refresh()
{
    ProxyConfig::Load();
    liveNodes_.clear();
    Rebuild();
}

void ProxyVm::testLines()
{
    if (testingLines_ || testingNodes_)
        return;
    testingLines_ = true;
    emit stateChanged();
    AppContext::I().nodes()->TestLines();
}

void ProxyVm::testNodes()
{
    if (testingLines_ || testingNodes_)
        return;
    testingNodes_ = true;
    emit stateChanged();
    AppContext::I().nodes()->TestNodes();
}

void ProxyVm::cancel()
{
    AppContext::I().nodes()->Cancel();
    testingLines_ = false;
    testingNodes_ = false;
    emit stateChanged();
}

void ProxyVm::beginNodeTestForTest()
{
    // 只用于进入「测速进行中」状态（真实测速会发网络请求，离线门禁用它做前置）。
    testingNodes_ = true;
    emit stateChanged();
}

void ProxyVm::simulateNodesFinishedForTest(const QString &selected)
{
    // 测试支撑：把一轮节点测速结果以真实的 NodeTester::NodesFinished 信号投递，
    // 由 Wire() 里的产品守卫决定「已取消则丢弃 / 未取消才选节点并弹 toast」。
    // 这里刻意不再自带 `if (!testingNodes_) return` 早退：否则删掉产品侧守卫
    // 用例仍然会绿，取消语义失去回归保护。
    NodeTester *t = AppContext::I().nodes();
    if (!t)
        return;
    NodeResult best;
    best.ip = selected;
    best.name = QStringLiteral("模拟优选节点");
    best.delayMs = 20;
    best.downloadMs = 50;
    QVector<NodeResult> sorted;
    sorted.append(best);
    t->NodesFinished(sorted, selected);
}

void ProxyVm::selectNode(const QString &ip)
{
    ProxyConfig::SetSelectedIp(ip);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    Rebuild();
}

bool ProxyVm::applyCustomIps(const QString &text)
{
    const QStringList parts =
        text.split(QRegularExpression(QStringLiteral("[、，；;,\\s]+")), Qt::SkipEmptyParts);
    QStringList bad;
    for (const QString &p : parts) {
        if (!IsIpLiteral(p))
            bad << p;
    }
    if (!bad.isEmpty()) {
        customIpError_ = QStringLiteral("不是合法的 IP：%1").arg(bad.join(QStringLiteral("、")));
        emit stateChanged();
        return false;
    }
    customIpError_.clear();
    ProxyConfig::SetCustomIpText(parts.join(QStringLiteral("、")));
    ProxyConfig::Save();
    // 自定义节点变了：丢掉旧快照，让 AllNodes() 重新按新列表拼三类节点。
    liveNodes_.clear();
    Rebuild();
    emit stateChanged();
    emit toast(QStringLiteral("自定义节点已保存（%1 个）").arg(parts.size()),
               QStringLiteral("success"));
    return true;
}

bool ProxyVm::applyProxy(int mode, const QString &host, int port, const QString &user,
                         const QString &pass)
{
    if (mode < 0 || mode > 3) {
        emit toast(QStringLiteral("代理类型无效"), QStringLiteral("danger"));
        return false;
    }
    const QString h = host.trimmed();
    // HTTP / Socks5 必须真的给得出代理服务器，否则「选了类型但没生效」，
    // 用户会以为软件坏了。
    if ((mode == 1 || mode == 2) && (h.isEmpty() || port <= 0 || port > 65535)) {
        emit toast(QStringLiteral("请填写代理主机与端口（1-65535）"), QStringLiteral("danger"));
        return false;
    }
    ProxyConfig::SetMode(mode);
    ProxyConfig::SetProxyHost(h);
    ProxyConfig::SetProxyPort(port);
    ProxyConfig::SetProxyUser(user.trimmed());
    ProxyConfig::SetProxyPass(pass);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    Rebuild();
    emit toast(QStringLiteral("代理已更新：%1").arg(ProxyConfig::ProxySummary()),
               QStringLiteral("success"));
    return true;
}

bool ProxyVm::applyCustomDomains(const QString &api, const QString &img)
{
    const QString a = api.trimmed();
    const QString i = img.trimmed();
    // 只接受「域名或带 scheme 的域名」：带路径/空格/协议外的怪东西一律拒绝，
    // 避免把请求引到构造出来的奇怪 URL 上。
    static const QRegularExpression ok(
        QStringLiteral("^(https?://)?[A-Za-z0-9._\\-]+(:\\d+)?$"));
    if (!a.isEmpty() && !ok.match(a).hasMatch()) {
        emit toast(QStringLiteral("接口域名格式不对：%1").arg(a), QStringLiteral("danger"));
        return false;
    }
    if (!i.isEmpty() && !ok.match(i).hasMatch()) {
        emit toast(QStringLiteral("图床域名格式不对：%1").arg(i), QStringLiteral("danger"));
        return false;
    }
    ProxyConfig::SetCustomApiDomain(a);
    ProxyConfig::SetCustomImgDomain(i);
    ProxyConfig::Save();
    AppContext::I().ApplyProxySettings();
    Rebuild();
    emit toast(a.isEmpty() && i.isEmpty()
                   ? QStringLiteral("已恢复线路域名")
                   : QStringLiteral("自定义域名已生效"),
               QStringLiteral("success"));
    return true;
}

void ProxyVm::setRegionFilter(const QString &region)
{
    const QString r = region.trimmed();
    if (r == regionFilter_)
        return;
    regionFilter_ = r;
    Rebuild();
}

void ProxyVm::setAsnFilter(const QString &asn)
{
    const QString a = asn.trimmed();
    if (a == asnFilter_)
        return;
    asnFilter_ = a;
    Rebuild();
}

int ProxyVm::keepBest(int n)
{
    const int kept = ProxyConfig::KeepBestNodes(n);
    if (kept <= 0) {
        emit toast(QStringLiteral("没有可优选的节点（先跑一次节点测速）"), QStringLiteral("text"));
        return 0;
    }
    // 优选后原来的筛选条件可能把全部节点都筛掉：一并清掉，避免界面突然空了
    regionFilter_.clear();
    asnFilter_.clear();
    Rebuild();
    emit toast(QStringLiteral("已保留综合分最好的 %1 个节点").arg(kept), QStringLiteral("success"));
    return kept;
}
