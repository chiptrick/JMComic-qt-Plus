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

    connect(t, &NodeTester::NodeListReady, this, [this](const QVector<NodeResult> &) { Rebuild(); });
    connect(t, &NodeTester::NodeUpdated, this, [this](const NodeResult &) { Rebuild(); });
    connect(t, &NodeTester::NodesFinished, this,
            [this](const QVector<NodeResult> &, const QString &selected) {
                if (!testingNodes_)
                    return;   // 已取消：不选节点、不弹成功 toast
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
        lineResults_.append(QVariantMap{
            {QStringLiteral("index"), r.index},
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
    const QVector<NodeResult> all = ProxyConfig::Results();
    for (const NodeResult &n : all) {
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
    testingNodes_ = true;
    emit stateChanged();
}

void ProxyVm::simulateNodesFinishedForTest(const QString &selected)
{
    if (!testingNodes_)
        return;
    testingNodes_ = false;
    ProxyConfig::SetSelectedIp(selected);
    Rebuild();
    emit stateChanged();
    emit toast(QStringLiteral("节点测速完成，已选最优"), QStringLiteral("success"));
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
    Rebuild();
    emit stateChanged();
    emit toast(QStringLiteral("自定义节点已保存（%1 个）").arg(parts.size()),
               QStringLiteral("success"));
    return true;
}
