// C1 网络层宿主闭环：直接链接 net_client.cpp（与 Android 同一份实现），
// 覆盖 200 / 404 / 超时 / 截断 / 非法 URL / 连接失败 + 重试次数 / 单通道 / POST /
// DNS 失败（注入钩子）/ TLS 握手失败；
// D-05 运行时故障矩阵（全部本地服务端，不触网）：
//   * 连接拒绝重试次数 = 1+retries（含退避下界）与超时预算按尝试均分（含重试后成功、
//     PerAttemptMs 200ms 下限、NodeHttp 单次 1000ms 下限）；
//   * 重定向：NodeHttp 3 次上限（3 次可跟随成功、第 4 次停在上一个 302 原样返回）、
//     跨 host 重定向放弃 connectIp 回直连、QNAM 5 次上限超出报错、HTTPS→HTTP 降级被拒；
//   * chunked：多块 + 扩展 + trailer 拼装、chunked/Content-Length 提前断开报错；
//   * 节点覆盖 connectIp / peerName：明文 Host 保持、HTTPS SNI/证书校验名、失败不静默
//     回退直连、禁用节点（connectIp 空）回归 QNAM 直连；
//   * HTTP 代理路由：代理收到绝对 URL 与 Host；NoProxy 直连不走代理；
//   * TLS 证书失败（自签未信任 / 主机名不匹配）：SSLErr && attempts==1，不重试、不回退
//     QNAM（以 TLS 服务端仅收到 1 次 TCP 连接为证）；
//   * 本地 HTTPS 成功：通过 NetClient::EnsureCaCertificates(pemPath) 注入测试自签 CA 后，
//     QNAM 直连与 connectIp+peerName(SNI) 路径均拿到 200；
//   * H3：host 构建未编译 QUIC（quic::Available()==false）时验证 H3 开关开启仍走 QNAM、
//     强制 H3 探针返回 kH3Unavailable 后回退 QNAM 成功且 attempts==1、NodeHttp quicOnly
//     哨兵为 "h3-unavailable"（真 QUIC 握手失败分支需 JM_WITH_QUIC，本目标不编译）。
//
// 为什么用本地 QTcpServer 而不是打外网：判据是"一次真实请求返回预期结果"，
// 只有本地服务端才能确定性地复现 200/404/慢响应/连接拒绝这些分支；
// 打外网会把"网络是否可达"混进结论里。
// DNS 失败用例通过 NetClient::SetDnsResolveHookForTest 注入确定性 DnsError，
// 不发起任何系统 DNS 查询或外网连接；配置/数据目录隔离到系统临时目录。
// TLS 用例的证书是仅测试用的自签证书（CN=jm-local.test，SAN jm-local.test/
// localhost/127.0.0.1），只用于本地回环；受信任用例通过产品既有
// EnsureCaCertificates(pemPath) 注入，不引入任何跳过校验的开关。
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <cstdio>
#include <cstdlib>
#include <functional>

#include "../ui/app_paths.h"
#include "net_client.h"
#include "node_http.h"
#include "quic/quic_http.h"
#include "ui/proxy_config.h"

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;
QString g_step;
QTimer g_guard;

void Check(const QString &name, bool ok, const QString &detail = QString())
{
    if (ok) {
        ++g_pass;
        std::printf("[PASS] %s\n", name.toUtf8().constData());
    } else {
        ++g_fail;
        std::printf("[FAIL] %s  <- %s\n", name.toUtf8().constData(),
                    detail.toUtf8().constData());
    }
    std::fflush(stdout);
}

void Skip(const QString &name, const QString &detail)
{
    ++g_skip;
    std::printf("[SKIP] %s  <- %s\n", name.toUtf8().constData(),
                detail.toUtf8().constData());
    std::fflush(stdout);
}

void PrintSummary()
{
    std::printf("\n%d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
    std::fflush(stdout);
}

// 退出码约定：0=全通过；1=有失败；3=无失败但存在环境缺失 SKIP。
int ExitCode()
{
    return g_fail > 0 ? 1 : (g_skip > 0 ? 3 : 0);
}

QByteArray HeaderValue(const QByteArray &head, const QByteArray &name)
{
    const QList<QByteArray> lines = head.split('\n');
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        if (line.left(colon).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            return line.mid(colon + 1).trimmed();
    }
    return QByteArray();
}

// chunked 分段写出：每段间隔 12ms，确保客户端按多块增量解析而不是一包里读全。
void WriteChunkParts(QTcpSocket *sock, const QSharedPointer<QVector<QByteArray>> &parts,
                     const QSharedPointer<int> &idx)
{
    if (!sock || sock->state() != QAbstractSocket::ConnectedState)
        return;
    if (*idx >= parts->size()) {
        sock->flush();
        sock->disconnectFromHost();
        return;
    }
    sock->write(parts->at(*idx));
    sock->flush();
    ++(*idx);
    QTimer::singleShot(12, sock, [sock, parts, idx] { WriteChunkParts(sock, parts, idx); });
}

// 仅测试用的本地自签证书/私钥（CN=jm-local.test，SAN jm-local.test/localhost/127.0.0.1，
// 有效期至 2126 年）。只用于本地回环 TLS 夹具，不用于任何真实服务。
const char *kTestCertPem = R"PEM(-----BEGIN CERTIFICATE-----
MIIDLTCCAhWgAwIBAgIUakE4xjhg7w9AXZR0EXp+i6qr5+cwDQYJKoZIhvcNAQEL
BQAwGDEWMBQGA1UEAwwNam0tbG9jYWwudGVzdDAgFw0yNjEyMTUxMzM5MTZaGA8y
MTI2MTEyMTEzMzkxNlowGDEWMBQGA1UEAwwNam0tbG9jYWwudGVzdDCCASIwDQYJ
KoZIhvcNAQEBBQADggEPADCCAQoCggEBAJ5JxWqas8GklqebUMwHZ89lsECU2F2A
Tpk+U2jXJNc+FMn+8k1zfIkLNHZ9O9BviTuZ8vQZxXgyyrUesEkqji+eumkP7zQm
aILXNTFSXe+b5ybaFHmqSkEhDFl/K++Gvzo4y6rANkuvLfx5Xj8dErHRQ0ylLkl0
GkrokkMJZAP1WOpwiFURAqgkpLvAeDG4euiVIf+YsP42jUuN4bUjh6Pf1mM5FJwC
sWbvHmWZBtcJ0r7KzzKaqpl3bmbW5B8IN8TqCgbczqJAzOS4Aq1ouO/539ouwTS7
Oyj48WRCXZM5Ldkm5RwEedaMft+bgF1ihdzDutrxYGuZXgwIK+GMF4sCAwEAAaNt
MGswKQYDVR0RBCIwIIINam0tbG9jYWwudGVzdIIJbG9jYWxob3N0hwR/AAABMA8G
A1UdEwEB/wQFMAMBAf8wDgYDVR0PAQH/BAQDAgKkMB0GA1UdDgQWBBRCCIkcNbz/
MmqS5ty83D7fHzzXJjANBgkqhkiG9w0BAQsFAAOCAQEAI7/HaabQxCa/3LMEzwA6
7fj4/xzipcmqM+tODcCAdLGonaMvSXOz04HE2L6DUiAOvUFDDORweKtxOE3LquD1
T0qlQPNN0oHHY031zu2BRFWsGz3HgOmn1Sfh/QQQs5E/LfOZFam/Mpn7+n2aWcPM
Ri1zBinKjHi7vsFMehzIFaB2IyBYv9Uo1V1NhAR0H7NSYA+QAEYFG2jiP5WeZ1uw
9AqZ7WKrJD54/RlFviQf/sxlOvv4pgWgHviwYtlRiYVJ4p6Ow8BtA93sFDRMcwQQ
WWUdp6t7eGBDolz0wNaFn3eZRtEl2MCDEZZb+D9zbAR4zFHhRVqYmGwyIA1Dlw36
pQ==
-----END CERTIFICATE-----
)PEM";

const char *kTestKeyPem = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQCeScVqmrPBpJan
m1DMB2fPZbBAlNhdgE6ZPlNo1yTXPhTJ/vJNc3yJCzR2fTvQb4k7mfL0GcV4Msq1
HrBJKo4vnrppD+80JmiC1zUxUl3vm+cm2hR5qkpBIQxZfyvvhr86OMuqwDZLry38
eV4/HRKx0UNMpS5JdBpK6JJDCWQD9VjqcIhVEQKoJKS7wHgxuHrolSH/mLD+No1L
jeG1I4ej39ZjORScArFm7x5lmQbXCdK+ys8ymqqZd25m1uQfCDfE6goG3M6iQMzk
uAKtaLjv+d/aLsE0uzso+PFkQl2TOS3ZJuUcBHnWjH7fm4BdYoXcw7ra8WBrmV4M
CCvhjBeLAgMBAAECggEAKgU/iVtkWQXOkNQkkOVuY5qFPb/F6JyFQR1Qm0ZyG0n5
zt4FiRYde2wkE0iPtnfFoLLv0ml9CLnDIm3xMps/f9jNd9KpF9kSaZmkH2HUWiWz
KZc/VEUmzT9uvduK2F2XKmelecDpKRJqTNoTcQHQ0q/RA+nd7dYKnNQ879rwWDRA
6MWpc/dLkaEe2rYInYkKXwN4ZP1xDglgyNOJVWo7TcCRZGoy/wGfaHWMncgkbvdf
wWU/UjRCJ/1Ltk2ttePZJp5ZP/afa4XjPkJF2Qc82la28XXbyT6FeKFundtrNXic
mlGJk2EJxlqq0lJgzbCUNyH3uqHbms+ru7p+3CGK0QKBgQDPAH2iBULPeH4qxJw/
06MvKPVOAstmvS8/0aIPhWTxXtqkP2TL2hLGc7r0kTx6S+uOYyLRq+31h+3jmY4J
Yhw3c5geODgM+JwHK3mqaunZmy9h9S2GmtWSwaSO2laGh0IwgZS7E5UoDQQZKjV9
0qEUaVo4LZcitoNS86isa5mRRQKBgQDDwWrJ6yX+FU0uxxJHUti0IZg+gzR+6NqW
ogcZXEbFtXgZFOo3nMJ5S5fpJ7jGeOAS2QHxd+hameNr929286LilnwYJtBR63xb
A1oftUfmwOOLz83qmQoFaSQS+V36aCrfC9lTA3tWvX1uuoflK9Ps/yMEIAM/FKbT
CtymPQ5KjwKBgH8dqQi2vFlVf/zZca4MU9hhCYqXUrrLkFlbbW6kluFWQ2O7fjVk
vETbysHm8kGTn5p3rGkfcGhnyaELqdp/Qh6XQKHGGj106bPJcdRCBUrY7lb0Tbms
GV0exuPmll3Ub8QDvwbGtsC6hXrCncifcMVtELcQ4A+0Dp8A++KtzMcVAoGAGlU6
eE8ZnURgTZqZ6t5KKHEcecxMk4XfYcQKEG9JVe9DaJxXpYOA5bA1jze4s3ovKlnm
2QS4TPfGkA+I/wdnMfPsXZNbEqoK4HNi/ED2myP3eCdMG/LaVj/+ik7hRX4dxkNh
yLj/LnvvE6YkAcATkh4AJ93mkeXFSz560CIGeiECgYAWEG9/F/RQSunjUkMb/j1q
6ggAha3gasj1MYsOoTCYn0pKSWOJ08r9Hvj46DEKcU40OfzvZF/qceCdbQQ+6AQY
3gxnDQLLs08OdBG+y3sSvBuj+C+wJWFY7B0k+CuhRig7z+zZPflxT8cbJJ87Y1Gi
IqMBnpQhkpm3ZzM7UOulfQ==
-----END PRIVATE KEY-----
)PEM";

// 未注入信任库的阴性证书（同样覆盖 jm-local.test/localhost/127.0.0.1，确保失败只因
// "CA 不受信任"而不是名字问题）。仅测试用。
const char *kUntrustedCertPem = R"PEM(-----BEGIN CERTIFICATE-----
MIIDNTCCAh2gAwIBAgIUS8rgdLsRHFkyhC3e8HAU1av2Ei0wDQYJKoZIhvcNAQEL
BQAwHDEaMBgGA1UEAwwRam0tdW50cnVzdGVkLnRlc3QwIBcNMjYxMjE1MTM0NjM3
WhgPMjEyNjExMjExMzQ2MzdaMBwxGjAYBgNVBAMMEWptLXVudHJ1c3RlZC50ZXN0
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEA0yWfqlczFzZQieJrbHUC
5uigEt7Yvf0hqp9zBY+m21wNbFzBB00yPgsQN6IHVBVIEp3nsTkrGlDdUzhtYPRt
5NFbAK7o/yP9ZLttHoZ4QaDvPNnfhH6dAw79TIohRXYRHtRvWwY2TCJDsBpKtVaU
VooJQ/9p+RnQ5u5YALL66DtnG2AQJ/1g+b4HYo4mNuHNfnoF1pQajUzItVceq376
dyt+VAWvFu61K2dXjiiXbW3G2qevUH+2ti2A05te3/E2tr5sdK0xua2EaIH8H52z
vr4894/FH+Y9sLQ64aEycd0CMNFUcp5kXkzTI1/06B39ie72Zrd+RCh6twM2OEEk
VQIDAQABo20wazApBgNVHREEIjAggg1qbS1sb2NhbC50ZXN0gglsb2NhbGhvc3SH
BH8AAAEwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAqQwHQYDVR0OBBYE
FP9UNb6ypfG1rDUTOdw9feMn0YUnMA0GCSqGSIb3DQEBCwUAA4IBAQBh0R9m7zd4
a61HSTqqoHCzhWGgBG6Hacbgk0iPOkmGinaXkpB+4rl/IIkpJJxQPyZUWM38XYkP
On/dLgKrawFzDjtPo8//4KIHScxOUQgyGyx1xw3qIszWt9zdGp3xrkbh4KTf6Al+
yniLX7inC8wn/3TIE8/epAiGzhCzrvA37B397TNQBYWC7NGObQ1K3a53By3dK3zQ
0WLUKgdsjlBPe93cigRq8kz7e9Or8MGvL+yj1gROMmtZXYYerzFCtPuNqrZSSvo7
GKGq4/+4NHUTyXwl0nt26Lh05hImyEWKu8D1d0lYsacWAVNeUnJRjJzpYf3cC9Gs
CW49Hyp4/gIv
-----END CERTIFICATE-----
)PEM";

const char *kUntrustedKeyPem = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQDTJZ+qVzMXNlCJ
4mtsdQLm6KAS3ti9/SGqn3MFj6bbXA1sXMEHTTI+CxA3ogdUFUgSneexOSsaUN1T
OG1g9G3k0VsAruj/I/1ku20ehnhBoO882d+Efp0DDv1MiiFFdhEe1G9bBjZMIkOw
Gkq1VpRWiglD/2n5GdDm7lgAsvroO2cbYBAn/WD5vgdijiY24c1+egXWlBqNTMi1
Vx6rfvp3K35UBa8W7rUrZ1eOKJdtbcbap69Qf7a2LYDTm17f8Ta2vmx0rTG5rYRo
gfwfnbO+vjz3j8Uf5j2wtDrhoTJx3QIw0VRynmReTNMjX/ToHf2J7vZmt35EKHq3
AzY4QSRVAgMBAAECggEAHOjA1KS9xQbVvhs3FBFtRUpCaHMEf/bBfkf4iqFhehU/
bT/B2gsSvvXq0YMot7V2Ob5O86/dG+xIcVV/fE/bIAIeEJjiI9S8o+cZiJ1mp62u
M8ms1co0GzAZNDqRVZ5Vt7/kQzU1h/UFCX6ADhX9l1+s5xd4XffP515oxCe9PMBt
eRDNKJeCk/NroVUZInNmctMZbId4IPgegAsoUiVZGVXgYufNNbw4O4jUVw9FEoCv
sCSwbpU3owt6Vx6cjFxv48mOfAa/vJrS9eLoLPufo4rR4EwgXX221GNMetKD1TPf
CqvmK3BvXRZOt0HGykiezQvep4C2CfcZ2YMT34aAvQKBgQD80YbR/RQzfIhvc+jP
+iIeJdMZc1xpDY0IDbyuBHhQ4NW1MJoB6j4Tfofy/Z3Zc+qme36IwGHt4uiZFQBt
hT8WPG3hAc4Gl9KiUuJt5VEJbZUGyjwjJjOmcPy328bw1tp9cADrQ6TnJ6NKo5dW
XFJnSgH4gFUm+pWndaDfXsw8qwKBgQDVzdloWjHPcOJpb3AsDeMfQ2GshPi8wYDx
zquwuOUwkmYORdnbLZ6EEXBxb1DLOBXhJ25KgMb2GE7+b/pUAw1NPCnZqVQ0mBiT
1bhCxNjYGl7Hctq0GlVuXMkIdFIth0aG9omwf7nQ0fXp6cI6LPpuSeRiX0Fm38Br
5vItPEYi/wKBgQDnjxmHF9/60GM+gdGJPDcnmcliFDFd3xV/fOWGFX4Fxgi3bg6B
FoVI4amvO+/qDausVIwuwNZxRlV4cK31ogeIXEzfvAFyNHiuSHAv68tvcTkAARdX
slO4bOBrnhb23DM+lOmiklBlj/6WDIQ+i0zGYhiv/QsBKp8LxEdWj8NNBQKBgDHR
uJInSioDLM7Sp7msNrsnMVBI38jj8g7mUH1qaAVMZ7l1r1DyLViq05+rB5GC7R48
2OdFYJchjO6e2x7OY0AW/813NmbW9gskpr3wLnMUmfcxnSKQbE2+Ex4ENM3lEpsK
QYU+DedJtVqfHKH/rw8Z6ry9Y3j8NFMwSkgeHl2zAoGAZcuXxhr5P1kAwjD43tHN
ItevF/bT4MzWiOKfr5Ih1pPVUARwj0F6by63shZa8gf9FXMhnhH6FA6OCiAV/VVQ
eo840qb6mJLSh66fLjG/Z1nA92v9/7eWSsHd7ngsmJh/Iw8VGuj0P26UghG8xAEm
LZRnmfe8GMJMVRD2G5/bIok=
-----END PRIVATE KEY-----
)PEM";

// 本地 HTTP 响应逻辑（明文服务端与 TLS 服务端共用）。所有状态都在主线程访问。
class CannedHandler
{
public:
    int locationPort = 0;  // /xhost、/to-http 的 Location 目标端口
    QHash<QString, int> pathHits;
    QHash<QString, QByteArray> lastHeadByPath;
    QHash<QString, int> absoluteHits;
    QHash<QString, QByteArray> absoluteHeads;

    int TotalAbsoluteHits() const
    {
        int n = 0;
        for (auto it = absoluteHits.constBegin(); it != absoluteHits.constEnd(); ++it)
            n += it.value();
        return n;
    }

    // /ok -> 200 hello-c1；/nf -> 404；/slow -> 延迟 1.5s；/big -> 5KB；/echo -> 回显请求体
    // 以及 D-05 的 chunked / 重定向链 / slowfirst / trunc / proxy 绝对 URL 等端点。
    void Handle(QTcpSocket *sock, const QByteArray &head, const QByteArray &body)
    {
        const int lineEnd = head.indexOf('\n');
        const QByteArray firstLine = lineEnd >= 0 ? head.left(lineEnd).trimmed() : head.trimmed();
        const QList<QByteArray> parts = firstLine.split(' ');
        if (parts.size() < 2)
            return;
        const QByteArray rawTarget = parts.at(1);

        // 代理模式（absolute-form）：记录绝对 URL 与 Host，回 200 proxy-ok。
        if (rawTarget.startsWith("http://") || rawTarget.startsWith("https://")) {
            const QString abs = QString::fromUtf8(rawTarget);
            absoluteHits[abs] += 1;
            absoluteHeads[abs] = head;
            Reply(sock, 200, "proxy-ok");
            return;
        }

        const QString target = QString::fromUtf8(rawTarget);
        const QString path = target.section(QLatin1Char('?'), 0, 0);
        pathHits[path] += 1;
        lastHeadByPath[path] = head;

        if (path == QLatin1String("/ok"))
            Reply(sock, 200, "hello-c1");
        else if (path == QLatin1String("/node-ok"))
            Reply(sock, 200, "node-ok");
        else if (path == QLatin1String("/reject")) {
            // 收全请求后立即 RST（无任何响应）：确定性验证 QNAM 的 ConnectErr 分类
            // 与对 ConnectErr 的重试行为（不依赖本机对关闭端口的 RST/丢包策略）。
            sock->abort();
        }
        else if (path == QLatin1String("/slow"))
            QTimer::singleShot(1500, sock, [this, sock] { Reply(sock, 200, "slow"); });
        else if (path == QLatin1String("/slowfirst")) {
            // 首次请求故意不响应（让客户端单次预算超时），第二次立即 200：
            // 验证超时按尝试均分后重试可以成功，而不是一次超时就整体失败。
            if (pathHits.value(path) == 1) {
                QTimer::singleShot(2600, sock, [sock] { sock->disconnectFromHost(); });
            } else {
                Reply(sock, 200, "second-ok");
            }
        } else if (path == QLatin1String("/big"))
            Reply(sock, 200, QByteArray(5000, 'x'));
        else if (path == QLatin1String("/echo"))
            Reply(sock, 200, body);
        else if (path == QLatin1String("/drip")) {
            // 慢消费者/背压：头声明 1000B，实际每 50ms 只发 10B（总共 5s）。
            const QByteArray head2 =
                "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\nConnection: close\r\n\r\n";
            sock->write(head2);
            auto *t = new QTimer(sock);
            t->setInterval(50);
            QObject::connect(t, &QTimer::timeout, sock, [sock, t] {
                if (sock->state() != QAbstractSocket::ConnectedState) { t->stop(); return; }
                sock->write(QByteArray(10, 'd'));
                static int n = 0;
                if (++n >= 100) { t->stop(); sock->disconnectFromHost(); }
            });
            t->start();
        } else if (path == QLatin1String("/chunked")) {
            SendChunked(sock, false);
        } else if (path == QLatin1String("/chunked-ext")) {
            SendChunked(sock, true);
        } else if (path == QLatin1String("/chunked-trunc")) {
            // 声明 chunked，只发了半块就断开（无终止块）。
            sock->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                        "Connection: close\r\n\r\n");
            sock->write("a\r\npartial");
            sock->flush();
            sock->disconnectFromHost();
        } else if (path == QLatin1String("/cl-trunc")) {
            // 声明 Content-Length: 100，只发 10B 就断开。
            sock->write("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                        "Connection: close\r\n\r\n");
            sock->write(QByteArray(10, 'y'));
            sock->flush();
            sock->disconnectFromHost();
        } else if (path == QLatin1String("/xhost")) {
            // 跨 host 重定向：NodeHttp 换 host 时必须放弃 connectIp，回直连新 host。
            ReplyRedirect(sock, 302,
                          QStringLiteral("http://127.0.0.1:%1/xhost-final").arg(locationPort));
        } else if (path == QLatin1String("/xhost-final")) {
            Reply(sock, 200, "xhost-ok");
        } else if (path == QLatin1String("/to-http")) {
            // HTTPS -> HTTP 降级重定向（QNAM NoLessSafeRedirectPolicy 应拒绝）。
            ReplyRedirect(sock, 302,
                          QStringLiteral("http://127.0.0.1:%1/ok").arg(locationPort));
        } else if (HandleRedirectChain(sock, path)) {
            // 已由重定向链端点处理。
        } else
            Reply(sock, 404, "not found");
    }

private:
    bool HandleRedirectChain(QTcpSocket *sock, const QString &path)
    {
        // 链端点：/r3/N（共 3 次跳转后 200）、/r4/N（第 4 次跳转不再被跟随）、
        // /q6/N（QNAM 上限 5 次跳转，第 6 次超限）。
        if (!path.startsWith(QLatin1String("/r3/")) && !path.startsWith(QLatin1String("/r4/"))
            && !path.startsWith(QLatin1String("/q6/")))
            return false;
        const QStringList seg = path.split(QLatin1Char('/'));
        if (seg.size() != 3)
            return false;
        const QString tag = seg.at(1);
        bool okNum = false;
        const int idx = seg.at(2).toInt(&okNum);
        if (!okNum)
            return false;
        int last = 3;
        QByteArray finalBody("redirect-ok");
        if (tag == QLatin1String("r4")) { last = 4; finalBody = "too-far"; }
        else if (tag == QLatin1String("q6")) { last = 6; finalBody = "qnam-far"; }
        if (idx >= last) {
            Reply(sock, 200, finalBody);
            return true;
        }
        // r4 的最后一个 3xx 带响应体 "stop-here"：第 4 次不跟随时应原样返回该响应。
        const QByteArray stepBody =
            (tag == QLatin1String("r4") && idx == last - 1) ? QByteArray("stop-here") : QByteArray();
        ReplyRedirect(sock, 302, QStringLiteral("/%1/%2").arg(tag).arg(idx + 1), stepBody);
        return true;
    }

    void SendChunked(QTcpSocket *sock, bool withExt)
    {
        sock->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n"
                    "Connection: close\r\n\r\n");
        auto parts = QSharedPointer<QVector<QByteArray>>::create();
        if (withExt) {
            // 带 chunk extension 与 trailer：NodeHttp FeedChunked 需按 ';' 截断与忽略 trailer。
            *parts << "5;x=y\r\nhello\r\n" << "1\r\n \r\n" << "7\r\nchunked\r\n"
                   << "1;foo\r\n!\r\n" << "0\r\nX-Trailer: 1\r\n\r\n";
        } else {
            *parts << "5\r\nhello\r\n" << "1\r\n \r\n" << "7\r\nchunked\r\n"
                   << "1\r\n!\r\n" << "0\r\n\r\n";
        }
        WriteChunkParts(sock, parts, QSharedPointer<int>::create(0));
    }

    void Reply(QTcpSocket *sock, int code, const QByteArray &body)
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const QByteArray head = "HTTP/1.1 " + QByteArray::number(code) + " X\r\n"
                                "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                                "Connection: close\r\n\r\n";
        sock->write(head + body);
        sock->flush();
        sock->disconnectFromHost();
    }

    void ReplyRedirect(QTcpSocket *sock, int code, const QString &location,
                       const QByteArray &body = QByteArray())
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const QByteArray head = "HTTP/1.1 " + QByteArray::number(code) + " X\r\n"
                                "Location: " + location.toLatin1() + "\r\n"
                                "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                                "Connection: close\r\n\r\n";
        sock->write(head + body);
        sock->flush();
        sock->disconnectFromHost();
    }
};

// 本地明文 HTTP 服务端：按 Content-Length 等请求头收全后交给 CannedHandler。
class CannedServer : public QObject
{
public:
    bool Start()
    {
        connect(&server_, &QTcpServer::newConnection, this, &CannedServer::OnNewConnection);
        return server_.listen(QHostAddress::LocalHost, 0);
    }
    QString BaseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }
    int Port() const { return server_.serverPort(); }
    static int ClosedPort()
    {
        QTcpServer tmp;
        tmp.listen(QHostAddress::LocalHost, 0);
        const int port = tmp.serverPort();
        tmp.close();
        return port;
    }
    CannedHandler handler;

private:
    void OnNewConnection()
    {
        while (QTcpSocket *sock = server_.nextPendingConnection()) {
            buffers_.insert(sock, QByteArray());
            connect(sock, &QTcpSocket::readyRead, this, [this, sock] { OnRead(sock); });
            connect(sock, &QTcpSocket::disconnected, sock, [this, sock] {
                buffers_.remove(sock);
                sock->deleteLater();
            });
        }
    }

    void OnRead(QTcpSocket *sock)
    {
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();
        if (buf.isEmpty())
            return;
        // TLS ClientHello 不是 HTTP 请求：回一个明文 400 再断开，让 QNAM 的 TLS
        // 握手确定性地失败（SslHandshakeFailedError -> SSLErr），而不是一直等到超时。
        // 该判断必须在找 "\r\n\r\n" 之前：TLS 二进制记录里没有 HTTP 头结束符。
        if (buf.size() >= 4 && !buf.startsWith("GET ") && !buf.startsWith("POST ")
            && buf.indexOf("\r\n\r\n") < 0) {
            // 先清空缓冲再断开：disconnectFromHost 可能同步触发 disconnected 回调，
            // 该回调会把 sock 从 buffers_ 移除，之后不能再访问 buf 引用。
            buf.clear();
            sock->write("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n"
                        "Connection: close\r\n\r\n");
            sock->flush();
            sock->disconnectFromHost();
            return;
        }
        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;
        const QByteArray head = buf.left(headEnd);
        const int contentLength = HeaderValue(head, "Content-Length").toInt();
        const QByteArray rest = buf.mid(headEnd + 4);
        if (contentLength > 0 && rest.size() < contentLength)
            return;
        buf.clear();
        handler.Handle(sock, head, rest.left(contentLength > 0 ? contentLength : rest.size()));
    }

    QTcpServer server_;
    QHash<QTcpSocket *, QByteArray> buffers_;
};

// 本地 TLS 服务端：QSslSocket 接受连接并解密后复用同一套 CannedHandler。
class TlsTcpServer : public QTcpServer
{
public:
    QSslConfiguration sslConfig;
    std::function<void(QSslSocket *)> onEncrypted;
    int accepted = 0;

protected:
    void incomingConnection(qintptr fd) override
    {
        ++accepted;
        auto *sock = new QSslSocket(this);
        if (!sock->setSocketDescriptor(fd)) {
            delete sock;
            return;
        }
        sock->setSslConfiguration(sslConfig);
        connect(sock, &QSslSocket::encrypted, this, [this, sock] {
            if (onEncrypted)
                onEncrypted(sock);
        });
        connect(sock, &QSslSocket::disconnected, sock, &QObject::deleteLater);
        sock->startServerEncryption();
    }
};

class TlsCannedServer : public QObject
{
public:
    bool Start(const QSslCertificate &cert, const QSslKey &key)
    {
        QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
        cfg.setLocalCertificate(cert);
        cfg.setPrivateKey(key);
        cfg.setPeerVerifyMode(QSslSocket::VerifyNone);
        server_ = new TlsTcpServer();
        server_->setParent(this);
        server_->sslConfig = cfg;
        server_->onEncrypted = [this](QSslSocket *sock) { Attach(sock); };
        return server_->listen(QHostAddress::LocalHost, 0);
    }
    int Port() const { return server_ ? server_->serverPort() : 0; }
    int Accepted() const { return server_ ? server_->accepted : 0; }
    CannedHandler handler;

private:
    void Attach(QSslSocket *sock)
    {
        buffers_.insert(sock, QByteArray());
        connect(sock, &QTcpSocket::readyRead, this, [this, sock] { OnRead(sock); });
        connect(sock, &QSslSocket::disconnected, this, [this, sock] {
            buffers_.remove(sock);
            sock->deleteLater();
        });
        // 握手完成前到达的应用数据可能已缓冲在 QSslSocket 里，encrypted 后主动消费一次。
        if (sock->bytesAvailable() > 0)
            OnRead(sock);
    }

    void OnRead(QTcpSocket *sock)
    {
        if (!buffers_.contains(sock))
            return;
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();
        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;
        const QByteArray head = buf.left(headEnd);
        const int contentLength = HeaderValue(head, "Content-Length").toInt();
        const QByteArray rest = buf.mid(headEnd + 4);
        if (contentLength > 0 && rest.size() < contentLength)
            return;
        buf.clear();
        handler.Handle(sock, head, rest.left(contentLength > 0 ? contentLength : rest.size()));
    }

    TlsTcpServer *server_ = nullptr;
    QHash<QTcpSocket *, QByteArray> buffers_;
};

struct Case
{
    QString name;
    std::function<bool()> action;                 // 返回 false 表示"发送阶段就失败"
    std::function<bool(const NetResult &)> check;  // 对结果做断言
    bool skip = false;
    QString skipReason;
};

}  // namespace

int main(int argc, char *argv[])
{
    // 配置/数据隔离：在任何 AppPaths / ProxyConfig 访问之前设好，
    // 绝不读写真实的 ui.ini / session.ini / 数据目录。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_net_client"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    // 本测试验证产品默认路径（H3 开关默认开启），不受外部离线回归环境变量影响。
    qunsetenv("JM_REGRESS_OFFLINE");
    QCoreApplication app(argc, argv);

    QTemporaryDir isoRoot(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("jm-host-net-XXXXXX")));
    if (!isoRoot.isValid()) {
        Check(QStringLiteral("隔离临时目录创建"), false, QStringLiteral("QTemporaryDir 不可用"));
        PrintSummary();
        return ExitCode();
    }
    const QString cfgDir = QDir(isoRoot.path()).filePath(QStringLiteral("cfg"));
    const QString dataDir = QDir(isoRoot.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(cfgDir);
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");

    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const bool isolated = !gotCfg.isEmpty() && !gotData.isEmpty()
        && gotCfg == QDir(cfgDir).absolutePath()
        && gotData == QDir(dataDir).absolutePath()
        && gotCfg.startsWith(tmpBase, Qt::CaseInsensitive)
        && gotData.startsWith(tmpBase, Qt::CaseInsensitive);
    Check(QStringLiteral("配置/数据目录隔离到临时目录"), isolated,
          QStringLiteral("config=%1 data=%2").arg(gotCfg, gotData));
    if (!isolated) {
        PrintSummary();
        return ExitCode();
    }

    // 宿主可能配置了系统代理；DNS/TLS 失败用例必须直连才能得到真实错误。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    // 确定性 DNS 失败注入：.invalid 域名直接返回 DnsError，不查系统 DNS；
    // 其余主机（本地回环 IP）放行，正常走本地服务端。
    NetClient::SetDnsResolveHookForTest([](const QString &host) {
        return host.endsWith(QStringLiteral(".invalid"), Qt::CaseInsensitive)
                   ? QStringLiteral("DnsError")
                   : QString();
    });

    CannedServer server;
    if (!server.Start()) {
        Check(QStringLiteral("本地 HTTP 服务启动"), false,
              QStringLiteral("QTcpServer::listen 失败"));
        PrintSummary();
        return ExitCode();
    }
    server.handler.locationPort = server.Port();
    CannedServer proxyServer;
    if (!proxyServer.Start()) {
        Check(QStringLiteral("本地代理服务启动"), false,
              QStringLiteral("QTcpServer::listen 失败"));
        PrintSummary();
        return ExitCode();
    }
    const QString base = server.BaseUrl();
    const int deadPort = CannedServer::ClosedPort();

    // TLS 夹具：后端缺失（activeBackend 空 / 证书解析失败）时相关用例 SKIP，
    // 其余用例照常执行，最终由汇总行与退出码 3 体现环境缺失。
    // 受信任与不受信任各一份自签证书（同一组 SAN）：受信任证书通过产品既有
    // EnsureCaCertificates(pemPath) 注入默认信任库；注入必须在 NetClient/QNAM
    // 首次使用 TLS 之前完成（QNAM 后端会缓存默认 TLS 配置）。
    const QSslCertificate trustedCert(QByteArray(kTestCertPem), QSsl::Pem);
    const QSslKey trustedKey(QByteArray(kTestKeyPem), QSsl::Rsa, QSsl::Pem);
    const QSslCertificate untrustedCert(QByteArray(kUntrustedCertPem), QSsl::Pem);
    const QSslKey untrustedKey(QByteArray(kUntrustedKeyPem), QSsl::Rsa, QSsl::Pem);
    bool tlsReady = !QSslSocket::activeBackend().isEmpty()
                    && !trustedCert.isNull() && !trustedKey.isNull()
                    && !untrustedCert.isNull() && !untrustedKey.isNull();
    QString tlsSkipReason;
    TlsCannedServer tlsServer;           // 受信任（注入测试 CA 后）
    TlsCannedServer tlsUntrustedServer;  // 不受信任（未注入测试 CA）
    if (!tlsReady) {
        tlsSkipReason = QStringLiteral("TLS 后端/测试证书不可用: backend=%1")
                            .arg(QSslSocket::activeBackend());
        Skip(QStringLiteral("本地 TLS 夹具可用性"), tlsSkipReason);
    } else {
        const QString caPath = QDir(isoRoot.path()).filePath(QStringLiteral("test-ca.pem"));
        QFile f(caPath);
        const bool wrote = f.open(QIODevice::WriteOnly) && f.write(kTestCertPem) > 0;
        f.close();
        const int before = QSslConfiguration::defaultConfiguration().caCertificates().size();
        const int total = wrote ? NetClient::EnsureCaCertificates(caPath) : 0;
        const int after = QSslConfiguration::defaultConfiguration().caCertificates().size();
        const bool injected = wrote && total > 0 && after > before;
        Check(QStringLiteral("测试 CA 注入默认信任库（EnsureCaCertificates(pemPath)）"),
              injected, QStringLiteral("wrote=%1 total=%2 before=%3 after=%4")
                            .arg(wrote).arg(total).arg(before).arg(after));
        if (!injected || !tlsServer.Start(trustedCert, trustedKey)
            || !tlsUntrustedServer.Start(untrustedCert, untrustedKey)) {
            tlsReady = false;
            tlsSkipReason = QStringLiteral("本地 TLS 服务启动/CA 注入失败");
            Check(QStringLiteral("本地 TLS 服务启动"), false, tlsSkipReason);
        }
    }
    tlsServer.handler.locationPort = server.Port();
    tlsUntrustedServer.handler.locationPort = server.Port();
    const bool quicCompiled = quic::Available();
    const QByteArray backendName = QSslSocket::activeBackend().toUtf8();
    std::printf("local http server: %s   closed port: %d\n",
                base.toUtf8().constData(), deadPort);
    std::printf("tls backend=%s tls-server=%d   quic::Available=%d (host build)\n",
                backendName.isEmpty() ? "none" : backendName.constData(),
                tlsReady ? 1 : 0, quicCompiled ? 1 : 0);
    std::printf("h3 default enabled=%d   proxy port=%d\n",
                ProxyConfig::Http3Enabled() ? 1 : 0, proxyServer.Port());

    NetClient net;
    QVector<Case> cases;
    int index = 0;
    std::function<void()> next;
    auto markTls = [&](Case &c) {
        if (!tlsReady) {
            c.skip = true;
            c.skipReason = tlsSkipReason;
        }
    };
    auto markH3Stub = [&](Case &c, const QString &reason) {
        if (quicCompiled) {
            c.skip = true;
            c.skipReason = reason;
        }
    };
    int tlsAcceptedBefore = 0;
    int plainOkHitsBefore = 0;
    int proxyHitsBefore = 0;

    // ---- 用例表：保留基线 9 条 ----
    Case ok200;
    ok200.name = QStringLiteral("GET 200 + body");
    ok200.action = [&] { return net.Get(QUrl(base + "/ok"), 5000); };
    ok200.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1;
    };

    Case nf404;
    nf404.name = QStringLiteral("404 视为拿到响应");
    nf404.action = [&] { return net.Get(QUrl(base + "/nf"), 5000); };
    nf404.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 404 && r.httpError && !r.truncated;
    };

    Case slow;
    slow.name = QStringLiteral("慢响应 -> TimeOut");
    slow.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/slow");
        req.timeoutMs = 900;
        req.retries = 0;  // 只验超时本身，不掺重试
        return net.Send(req);
    };
    slow.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("TimeOut") && r.attempts == 1;
    };

    Case big;
    big.name = QStringLiteral("maxBytes 截断");
    big.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/big");
        req.maxBytes = 128;
        return net.Send(req);
    };
    big.check = [](const NetResult &r) {
        return r.ok && r.truncated && r.bodyLen == 128;
    };

    Case post;
    post.name = QStringLiteral("POST 回显请求体");
    post.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/echo");
        req.method = QStringLiteral("POST");
        req.headers.insert(QStringLiteral("Content-Type"), QStringLiteral("text/plain"));
        req.body = "ping-body";
        return net.Send(req);
    };
    post.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "ping-body";
    };

    Case retry;
    retry.name = QStringLiteral("拒连 -> 传输层错误且按 retries 重试");
    retry.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://127.0.0.1:%1/x").arg(deadPort));
        req.timeoutMs = 1200;
        req.retries = 1;
        return net.Send(req);
    };
    retry.check = [](const NetResult &r) {
        const bool transport = r.errorCode == QLatin1String("ConnectErr")
                               || r.errorCode == QLatin1String("TimeOut")
                               || r.errorCode == QLatin1String("ResetErr");
        return !r.ok && transport && r.attempts == 2;
    };

    Case drip;
    drip.name = QStringLiteral("慢速滴灌 -> TimeOut（背压）");
    drip.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/drip");
        req.timeoutMs = 700;
        req.retries = 0;
        return net.Send(req);
    };
    drip.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("TimeOut") && r.attempts == 1;
    };

    Case dns;
    dns.name = QStringLiteral("DNS 失败 -> DnsError（钩子注入，不查系统 DNS）");
    dns.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmcomic-regress.invalid/x"));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    dns.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("DnsError") && r.attempts == 1;
    };

    Case tls;
    tls.name = QStringLiteral("TLS 握手失败");
    tls.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/x").arg(server.Port()));
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    tls.check = [](const NetResult &r) {
        // 服务端对 TLS ClientHello 回明文 400：QNAM 必须归类为 SSLErr（TLS 握手失败）。
        // 不再容忍 TimeOut，也不放行其它传输错误，避免把"没拿到 TLS 结果"当绿灯。
        return !r.ok && r.errorCode == QLatin1String("SSLErr") && r.attempts == 1;
    };

    cases << ok200 << nf404 << slow << big << post << retry << drip << dns << tls;

    // ---- D-05：连接拒绝重试次数与退避、超时预算均分 ----
    Case retryCount;
    retryCount.name =
        QStringLiteral("拒连 retries=3 -> attempts==4（1+retries）且重试退避/均分预算生效");
    retryCount.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://127.0.0.1:%1/x").arg(deadPort));
        req.timeoutMs = 2000;
        req.retries = 3;  // 总尝试 = 1 + retries = 4，PerAttemptMs = 2000/4 = 500
        return net.Send(req);
    };
    retryCount.check = [](const NetResult &r) {
        const bool transport = r.errorCode == QLatin1String("ConnectErr")
                               || r.errorCode == QLatin1String("TimeOut")
                               || r.errorCode == QLatin1String("ResetErr");
        if (r.ok || !transport || r.attempts != 4 || r.elapsedMs < 800)
            return false;
        // 本机对关闭端口不立即 RST 而是静默丢包：每次尝试等满 500ms 预算再退避，
        // 总时长 ≈ 4*500 + (150+300+450) = 2900ms。能立即 ConnectErr 的环境则≈900ms。
        if (r.errorCode == QLatin1String("TimeOut"))
            return r.elapsedMs >= 2500 && r.elapsedMs <= 4200;
        return r.elapsedMs <= 2500;
    };

    Case rejectQnam;
    rejectQnam.name =
        QStringLiteral("服务端无响应立即断开 -> ConnectErr，retries=1 -> attempts==2");
    rejectQnam.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/reject");
        req.timeoutMs = 3000;
        req.retries = 1;  // ConnectErr 可重试：总尝试 1 + 1 = 2
        return net.Send(req);
    };
    rejectQnam.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("ConnectErr") && r.attempts == 2
               && r.elapsedMs <= 2000;
    };

    Case budgetSplit;
    budgetSplit.name =
        QStringLiteral("超时预算均分 timeoutMs=600/retries=1 -> 2 次各 300ms，总时长≈750ms");
    budgetSplit.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/slow");
        req.timeoutMs = 600;
        req.retries = 1;  // PerAttemptMs = 600/2 = 300；退避 150；总预算边界
        return net.Send(req);
    };
    budgetSplit.check = [](const NetResult &r) {
        // 未均分时两次各 600 + 150 退避 ≈1350ms；均分后 ≈300+150+300=750ms。
        // 下界 600 证明两次都真的等满了预算；上界 1200 证明按尝试均分。
        return !r.ok && r.errorCode == QLatin1String("TimeOut") && r.attempts == 2
               && r.elapsedMs >= 600 && r.elapsedMs <= 1200;
    };

    Case budgetRetryOk;
    budgetRetryOk.name = QStringLiteral("首次尝试超时、均分后重试第二次 200 -> attempts==2");
    budgetRetryOk.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/slowfirst");
        req.timeoutMs = 800;
        req.retries = 1;  // PerAttemptMs = 400；首次无响应 -> 400ms 超时，退避 150 后第二次成功
        return net.Send(req);
    };
    budgetRetryOk.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "second-ok" && r.attempts == 2
               && r.elapsedMs >= 500 && r.elapsedMs <= 1400;
    };

    Case timeoutFloor;
    timeoutFloor.name = QStringLiteral("单次超时下限 PerAttemptMs>=200ms（timeoutMs=50）");
    timeoutFloor.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/slow");
        req.timeoutMs = 50;
        req.retries = 0;  // max(200, 50/1) = 200
        return net.Send(req);
    };
    timeoutFloor.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("TimeOut") && r.attempts == 1
               && r.elapsedMs >= 170 && r.elapsedMs <= 800;
    };

    Case nodeTimeoutFloor;
    nodeTimeoutFloor.name =
        QStringLiteral("节点路径超时 -> TimeOut（NodeHttp 单次预算下限 1000ms）");
    nodeTimeoutFloor.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/slow").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 800;
        req.retries = 0;  // PerAttemptMs=800 传入 NodeHttp，但其定时器下限 1000ms
        return net.Send(req);
    };
    nodeTimeoutFloor.check = [](const NetResult &r) {
        // 服务端 1500ms 才回；真实行为是约 1000ms 超时（不是 800，也不是等到 1500 成功）。
        return !r.ok && r.errorCode == QLatin1String("TimeOut") && r.attempts == 1
               && r.elapsedMs >= 930 && r.elapsedMs <= 1450;
    };

    // ---- D-05：重定向 ----
    Case redirectNode3;
    redirectNode3.name = QStringLiteral("节点路径重定向 3 次成功（302->301->302->200）");
    redirectNode3.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/r3/0").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    redirectNode3.check = [&](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "redirect-ok" && r.attempts == 1
               && HeaderValue(server.handler.lastHeadByPath.value("/r3/0"), "Host")
                      == "jmnode.test"
               && server.handler.pathHits.value("/r3/3") >= 1;
    };

    Case redirectNodeLimit;
    redirectNodeLimit.name =
        QStringLiteral("节点路径超过 3 次重定向不再跟随（第 4 个 302 原样返回）");
    redirectNodeLimit.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/r4/0").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    redirectNodeLimit.check = [&](const NetResult &r) {
        // 实现语义（node_http.cpp Settle）：redirects < maxRedirects(3) 才跟随；
        // 已跟随 3 次后遇到第 4 个 302 直接把该 302 响应返回（ok=true, status=302）。
        return r.ok && r.httpStatus == 302 && r.body == "stop-here" && r.attempts == 1
               && server.handler.pathHits.value("/r4/4") == 0;
    };

    Case redirectCrossHost;
    redirectCrossHost.name =
        QStringLiteral("节点路径跨 host 重定向放弃 connectIp 回直连（Host 切换为 127.0.0.1）");
    redirectCrossHost.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/xhost").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    redirectCrossHost.check = [&](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "xhost-ok" && r.attempts == 1
               && HeaderValue(server.handler.lastHeadByPath.value("/xhost"), "Host")
                      == "jmnode.test"
               && HeaderValue(server.handler.lastHeadByPath.value("/xhost-final"), "Host")
                      == "127.0.0.1";
    };

    Case redirectQnam3;
    redirectQnam3.name = QStringLiteral("QNAM 直连重定向 3 次成功");
    redirectQnam3.action = [&] { return net.Get(QUrl(base + "/r3/0"), 4000); };
    redirectQnam3.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "redirect-ok" && r.attempts == 1;
    };

    Case redirectQnamLimit;
    redirectQnamLimit.name = QStringLiteral("QNAM 超过 5 次重定向上限 -> NetError");
    redirectQnamLimit.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/q6/0");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    redirectQnamLimit.check = [&](const NetResult &r) {
        // net_client.cpp 对 QNAM 配置 setMaximumRedirectsAllowed(5)：第 6 次跳转不跟随。
        return !r.ok && r.errorCode == QLatin1String("NetError") && r.attempts == 1
               && server.handler.pathHits.value("/q6/6") == 0;
    };

    // ---- D-05：chunked / 响应体提前断开 ----
    Case chunkedQnam;
    chunkedQnam.name = QStringLiteral("chunked 多块 + 0 终止块（QNAM）-> body 正确拼装");
    chunkedQnam.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/chunked");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    chunkedQnam.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello chunked!" && r.bodyLen == 14
               && !r.truncated && r.attempts == 1;
    };

    Case chunkedNode;
    chunkedNode.name = QStringLiteral("chunked 多块（NodeHttp/connectIp）-> body 正确拼装");
    chunkedNode.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/chunked").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    chunkedNode.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello chunked!" && r.bodyLen == 14
               && r.attempts == 1;
    };

    Case chunkedExtNode;
    chunkedExtNode.name = QStringLiteral("chunked 扩展参数 + trailer（NodeHttp）-> body 正确");
    chunkedExtNode.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/chunked-ext").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    chunkedExtNode.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello chunked!" && r.attempts == 1;
    };

    Case chunkedTruncQnam;
    chunkedTruncQnam.name = QStringLiteral("chunked 提前断开（QNAM）-> ResetErr，不当作成功");
    chunkedTruncQnam.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/chunked-trunc");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    chunkedTruncQnam.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("ResetErr") && r.attempts == 1;
    };

    Case chunkedTruncNode;
    chunkedTruncNode.name = QStringLiteral("chunked 提前断开（NodeHttp）-> ResetErr");
    chunkedTruncNode.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/chunked-trunc").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    chunkedTruncNode.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("ResetErr") && r.attempts == 1;
    };

    Case clTruncQnam;
    clTruncQnam.name = QStringLiteral("Content-Length 提前断开（QNAM）-> ResetErr");
    clTruncQnam.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/cl-trunc");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    clTruncQnam.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("ResetErr") && r.attempts == 1;
    };

    Case clTruncNode;
    clTruncNode.name = QStringLiteral("Content-Length 提前断开（NodeHttp）-> ResetErr");
    clTruncNode.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/cl-trunc").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    clTruncNode.check = [](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("ResetErr") && r.attempts == 1;
    };

    // ---- D-05：节点覆盖与回归直连 ----
    Case nodeRoute;
    nodeRoute.name =
        QStringLiteral("节点覆盖 connectIp 定向本地 + Host 保持（NodeHttp 明文）");
    nodeRoute.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/node-ok").arg(server.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    nodeRoute.check = [&](const NetResult &r) {
        const QByteArray head = server.handler.lastHeadByPath.value("/node-ok");
        // NodeHttp 的固定头特征证明走的是 connectIp 的 NodeHttp 通道而非 QNAM。
        return r.ok && r.httpStatus == 200 && r.body == "node-ok" && r.attempts == 1
               && HeaderValue(head, "Host") == "jmnode.test"
               && head.contains("Accept-Encoding: identity")
               && head.contains("Connection: close");
    };

    Case nodeFail;
    nodeFail.name =
        QStringLiteral("节点覆盖失败不重试不回退直连（connectIp=死端口 -> 传输错误 attempts==1）");
    nodeFail.action = [&] {
        plainOkHitsBefore = server.handler.pathHits.value("/node-ok");
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://jmnode.test:%1/node-ok").arg(deadPort));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.timeoutMs = 800;   // NodeHttp 定时器下限 1000ms
        req.retries = 0;
        return net.Send(req);
    };
    nodeFail.check = [&](const NetResult &r) {
        const bool transport = r.errorCode == QLatin1String("ConnectErr")
                               || r.errorCode == QLatin1String("TimeOut")
                               || r.errorCode == QLatin1String("ResetErr");
        return !r.ok && transport && r.attempts == 1 && r.elapsedMs <= 1800
               && server.handler.pathHits.value("/node-ok") == plainOkHitsBefore;
    };

    Case nodeDisabledDirect;
    nodeDisabledDirect.name = QStringLiteral("禁用节点（connectIp 空）回归 QNAM 直连");
    nodeDisabledDirect.action = [&] {
        NetRequest req;
        req.url = QUrl(base + "/ok");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    nodeDisabledDirect.check = [&](const NetResult &r) {
        const QByteArray head = server.handler.lastHeadByPath.value("/ok");
        // connectIp 为空走 QNAM：不带 NodeHttp 的 Accept-Encoding: identity 特征头。
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1
               && !head.contains("Accept-Encoding: identity");
    };

    // ---- D-05：HTTP 代理路由 ----
    Case proxyRoute;
    proxyRoute.name = QStringLiteral("HTTP 代理路由：代理收到绝对 URL 与 Host，返回 200");
    proxyRoute.action = [&] {
        QNetworkProxy::setApplicationProxy(
            QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"),
                          static_cast<quint16>(proxyServer.Port())));
        NetRequest req;
        req.url = QUrl(QStringLiteral("http://proxied.test/proxy-target"));
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    proxyRoute.check = [&](const NetResult &r) {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        const QString abs = QStringLiteral("http://proxied.test/proxy-target");
        return r.ok && r.httpStatus == 200 && r.body == "proxy-ok" && r.attempts == 1
               && proxyServer.handler.absoluteHits.value(abs) == 1
               && HeaderValue(proxyServer.handler.absoluteHeads.value(abs), "Host")
                      == "proxied.test";
    };

    Case directNoProxy;
    directNoProxy.name = QStringLiteral("直连模式（NoProxy）不走代理");
    directNoProxy.action = [&] {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        proxyHitsBefore = proxyServer.handler.TotalAbsoluteHits();
        NetRequest req;
        req.url = QUrl(base + "/ok");
        req.timeoutMs = 3000;
        req.retries = 0;
        return net.Send(req);
    };
    directNoProxy.check = [&](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1
               && proxyServer.handler.TotalAbsoluteHits() == proxyHitsBefore;
    };

    // ---- D-05：TLS 证书失败不回退 / 不重试（未注入信任库的阴性证书服务端） ----
    Case tlsUntrustedQnam;
    tlsUntrustedQnam.name =
        QStringLiteral("TLS 自签证书不受信任（QNAM retries=2）-> SSLErr、attempts==1");
    tlsUntrustedQnam.action = [&] {
        tlsAcceptedBefore = tlsUntrustedServer.Accepted();
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsUntrustedServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 2;  // SSLErr 不可重试：必须仍是 1 次尝试
        return net.Send(req);
    };
    tlsUntrustedQnam.check = [&](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("SSLErr") && r.attempts == 1
               && tlsUntrustedServer.Accepted() - tlsAcceptedBefore == 1;
    };
    markTls(tlsUntrustedQnam);

    Case tlsUntrustedNode;
    tlsUntrustedNode.name =
        QStringLiteral("节点 TLS 证书不受信任（connectIp/peerName）-> SSLErr 不重试不回退");
    tlsUntrustedNode.action = [&] {
        tlsAcceptedBefore = tlsUntrustedServer.Accepted();
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsUntrustedServer.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.peerName = QStringLiteral("jm-local.test");
        req.timeoutMs = 4000;
        req.retries = 2;
        return net.Send(req);
    };
    tlsUntrustedNode.check = [&](const NetResult &r) {
        // 若误回退 QNAM 会再建一条 TLS 连接：accepted 增量必须是 1。
        return !r.ok && r.errorCode == QLatin1String("SSLErr") && r.attempts == 1
               && tlsUntrustedServer.Accepted() - tlsAcceptedBefore == 1;
    };
    markTls(tlsUntrustedNode);

    // ---- D-05：本地 HTTPS 成功（测试 CA 已在启动时注入默认信任库） ----
    Case httpsQnamOk;
    httpsQnamOk.name = QStringLiteral("本地 HTTPS 成功（QNAM 直连，注入测试 CA 信任）");
    httpsQnamOk.action = [&] {
        tlsAcceptedBefore = tlsServer.Accepted();
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    httpsQnamOk.check = [&](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1
               && tlsServer.Accepted() - tlsAcceptedBefore == 1;
    };
    markTls(httpsQnamOk);

    Case httpsNodeOk;
    httpsNodeOk.name =
        QStringLiteral("本地 HTTPS 成功（connectIp + peerName 作 SNI/校验名，Host 正确）");
    httpsNodeOk.action = [&] {
        tlsAcceptedBefore = tlsServer.Accepted();
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/node-ok").arg(tlsServer.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.peerName = QStringLiteral("jm-local.test");
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    httpsNodeOk.check = [&](const NetResult &r) {
        const QByteArray head = tlsServer.handler.lastHeadByPath.value("/node-ok");
        return r.ok && r.httpStatus == 200 && r.body == "node-ok" && r.attempts == 1
               && tlsServer.Accepted() - tlsAcceptedBefore == 1
               && HeaderValue(head, "Host") == "jm-local.test";
    };
    markTls(httpsNodeOk);

    Case httpsChunkedQnam;
    httpsChunkedQnam.name = QStringLiteral("本地 HTTPS + chunked（QNAM）-> body 正确拼装");
    httpsChunkedQnam.action = [&] {
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/chunked").arg(tlsServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    httpsChunkedQnam.check = [](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello chunked!" && r.attempts == 1;
    };
    markTls(httpsChunkedQnam);

    Case httpsMismatchNode;
    httpsMismatchNode.name =
        QStringLiteral("节点 TLS 主机名不匹配（证书已受信任但名字不符）-> SSLErr 不回退");
    httpsMismatchNode.action = [&] {
        tlsAcceptedBefore = tlsServer.Accepted();
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsServer.Port()));
        req.connectIp = QStringLiteral("127.0.0.1");
        req.peerName = QStringLiteral("jm-mismatch.test");
        req.timeoutMs = 4000;
        req.retries = 1;
        return net.Send(req);
    };
    httpsMismatchNode.check = [&](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("SSLErr") && r.attempts == 1
               && tlsServer.Accepted() - tlsAcceptedBefore == 1;
    };
    markTls(httpsMismatchNode);

    Case httpsDowngradeQnam;
    httpsDowngradeQnam.name =
        QStringLiteral("HTTPS→HTTP 降级重定向被 NoLessSafeRedirectPolicy 拒绝 -> NetError");
    httpsDowngradeQnam.action = [&] {
        plainOkHitsBefore = server.handler.pathHits.value("/ok");
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/to-http").arg(tlsServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    httpsDowngradeQnam.check = [&](const NetResult &r) {
        return !r.ok && r.errorCode == QLatin1String("NetError") && r.attempts == 1
               && server.handler.pathHits.value("/ok") == plainOkHitsBefore;
    };
    markTls(httpsDowngradeQnam);

    // ---- D-05：H3 探针失败回 QNAM（host 构建未编译 QUIC 的确定性路径） ----
    Case h3EnabledQnam;
    h3EnabledQnam.name =
        QStringLiteral("H3 开关开启但 QUIC 未编译 -> 直连 HTTPS 走 QNAM 成功");
    h3EnabledQnam.action = [&] {
        ProxyConfig::SetHttp3Enabled(true);
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    h3EnabledQnam.check = [&](const NetResult &r) {
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1
               && ProxyConfig::Http3Enabled() && !quic::Available();
    };
    markTls(h3EnabledQnam);
    markH3Stub(h3EnabledQnam, QStringLiteral("QUIC 栈已编译，桩路径不适用"));

    Case h3ProbeFallback;
    h3ProbeFallback.name =
        QStringLiteral("强制 H3 探针失败(kH3Unavailable) -> 回退 QNAM 成功且 attempts==1");
    h3ProbeFallback.action = [&] {
        tlsAcceptedBefore = tlsServer.Accepted();
        NetClient::SetForceH3ProbeForTest(true);
        NetRequest req;
        req.url = QUrl(QStringLiteral("https://127.0.0.1:%1/ok").arg(tlsServer.Port()));
        req.timeoutMs = 4000;
        req.retries = 0;
        return net.Send(req);
    };
    h3ProbeFallback.check = [&](const NetResult &r) {
        NetClient::SetForceH3ProbeForTest(false);
        // 探针在 QUIC 未编译时立即返回 kH3Unavailable（不碰 TCP），随后 QNAM 建 1 条 TLS 连接；
        // attempts==1 证明探针失败不占重试次数。
        return r.ok && r.httpStatus == 200 && r.body == "hello-c1" && r.attempts == 1
               && tlsServer.Accepted() - tlsAcceptedBefore == 1;
    };
    markTls(h3ProbeFallback);
    markH3Stub(h3ProbeFallback, QStringLiteral("QUIC 栈已编译，强制探针可能发起真实 QUIC"));

    cases << retryCount << rejectQnam << budgetSplit << budgetRetryOk << timeoutFloor
          << nodeTimeoutFloor
          << redirectNode3 << redirectNodeLimit << redirectCrossHost << redirectQnam3
          << redirectQnamLimit << chunkedQnam << chunkedNode << chunkedExtNode
          << chunkedTruncQnam << chunkedTruncNode << clTruncQnam << clTruncNode << nodeRoute
          << nodeFail << nodeDisabledDirect << proxyRoute << directNoProxy << tlsUntrustedQnam
          << tlsUntrustedNode << httpsQnamOk << httpsNodeOk << httpsChunkedQnam
          << httpsMismatchNode << httpsDowngradeQnam << h3EnabledQnam << h3ProbeFallback;

    // 非法 URL：发送阶段即返回 false，同时仍要有 Finished(UserError)，不静默吞掉
    bool userErrSeen = false;
    QObject::connect(&net, &NetClient::Finished, [&](const NetResult &r) {
        g_guard.stop();
        if (index < 0) {
            if (r.errorCode == QLatin1String("UserError"))
                userErrSeen = true;
            return;
        }
        if (index >= cases.size()) {
            Check(QStringLiteral("响应落在预期之外"), false, r.Summary());
            return;
        }
        const Case &c = cases.at(index);
        Check(c.name, c.check(r), r.Summary());
        ++index;
        QTimer::singleShot(0, &app, next);
    });

    next = [&] {
        if (index >= cases.size()) {
            // 收尾：非法 URL + 单通道保护
            g_guard.stop();
            index = -1;
            NetRequest bad;
            bad.url = QUrl(QStringLiteral("ftp://example.com/x"));
            const bool accepted = net.Send(bad);
            Check(QStringLiteral("非法 scheme 发送被拒"), !accepted);
            Check(QStringLiteral("非法 scheme 仍发 UserError"), userErrSeen);

            // H3 探针哨兵：NodeHttp quicOnly 在不满足 H3 条件（QUIC 未编译）时必须同步返回
            // kH3Unavailable，这是 NetClient::OnSocketResponse 回退 QNAM 的判据。
            if (!quicCompiled) {
                NodeHttp node;
                NodeHttpRequest hr;
                hr.url = QUrl(QStringLiteral("https://127.0.0.1:4443/ok"));
                hr.quicOnly = true;
                hr.timeoutMs = 500;
                bool done = false;
                NodeHttpResponse resp;
                node.Send(hr, [&](const NodeHttpResponse &r) {
                    done = true;
                    resp = r;
                });
                Check(QStringLiteral("NodeHttp quicOnly 探针不可用哨兵 h3-unavailable"),
                      done && !resp.ok && resp.error == QLatin1String(kH3Unavailable),
                      QStringLiteral("done=%1 ok=%2 error=%3")
                          .arg(done).arg(resp.ok).arg(resp.error));
            } else {
                Skip(QStringLiteral("NodeHttp quicOnly 探针不可用哨兵 h3-unavailable"),
                     QStringLiteral("QUIC 栈已编译"));
            }

            // 单通道 + 大规模并发：一个在飞时其余 31 个必须被拒。
            int acceptedCount = 0;
            for (int i = 0; i < 32; ++i) {
                if (net.Get(QUrl(base + "/slow"), 2000))
                    ++acceptedCount;
                else
                    net.GetLastError();
            }
            Check(QStringLiteral("32 并发仅接受 1 个（单通道背压）"), acceptedCount == 1,
                  QStringLiteral("accepted=%1").arg(acceptedCount));

            PrintSummary();
            // 允许 slow 请求自然结束，但不影响判定；走正常退出让 QTemporaryDir 清理隔离目录
            QTimer::singleShot(2200, &app, [&] { QCoreApplication::exit(ExitCode()); });
            return;
        }
        const Case &c = cases.at(index);
        if (c.skip) {
            Skip(c.name, c.skipReason);
            ++index;
            QTimer::singleShot(0, &app, next);
            return;
        }
        std::printf("[CASE] %s\n", c.name.toUtf8().constData());
        g_step = c.name;
        g_guard.start(15000);
        if (!c.action()) {
            g_guard.stop();
            Check(c.name + QStringLiteral("（发送阶段）"), false, net.GetLastError());
            ++index;
            QTimer::singleShot(0, &app, next);
        }
    };

    QObject::connect(&g_guard, &QTimer::timeout, [&] {
        Check(QStringLiteral("步骤超时: ") + g_step, false);
        PrintSummary();
        QCoreApplication::exit(1);
    });

    // CA 加载：本测试只打本地 HTTP，不依赖证书；仍调用一次确保接口可用且不崩
    const int ca = NetClient::EnsureCaCertificates();
    std::printf("CA certificates loaded: %d\n", ca);

    QTimer::singleShot(0, &app, next);
    return app.exec();
}
