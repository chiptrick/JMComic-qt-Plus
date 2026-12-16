#include "net_client.h"

#include "node_http.h"
#include "quic/quic_http.h"
#include "ui/proxy_config.h"

#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>

#include <utility>

#if defined(__ANDROID__)
#include <android/log.h>
#define C1_NET_INFO(...) __android_log_print(ANDROID_LOG_INFO, "C1Net", __VA_ARGS__)
#define C1_NET_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "C1Net", __VA_ARGS__)
#else
#include <QDebug>
#define C1_NET_INFO(...) qInfo(__VA_ARGS__)
#define C1_NET_ERROR(...) qWarning(__VA_ARGS__)
#endif

namespace {

QString ClassifyReply(QNetworkReply::NetworkError error, bool timedOut)
{
    if (timedOut)
        return QStringLiteral("TimeOut");
    switch (error) {
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("DnsError");
    case QNetworkReply::TimeoutError:
        return QStringLiteral("TimeOut");
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("ConnectErr");
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral("SSLErr");
    default:
        return QStringLiteral("NetError");
    }
}

bool IsRetryable(const QString &code)
{
    // 与 Python 版一致的判据：只有传输层可恢复错误才重试，4xx/5xx 不重试
    return code == QLatin1String("DnsError") || code == QLatin1String("TimeOut")
           || code == QLatin1String("ConnectErr") || code == QLatin1String("ResetErr");
}

// 测试钩子存储：未设置时为空函数，生产路径不受影响。
NetClient::DnsResolveHook &DnsResolveHookRef()
{
    static NetClient::DnsResolveHook hook;
    return hook;
}

// D-05 测试钩子：强制 H3 探针（默认关）。仅测试二进制调用。
bool &ForceH3ProbeRef()
{
    static bool force = false;
    return force;
}

}  // namespace

QString NetHint(const QString &errorCode, bool hasNode)
{
    const QString code = errorCode.trimmed();
    if (code.isEmpty())
        return QString();

    // 分流节点场景：几乎全部失败都是"这条线路到前端不通"，而不是用户网络坏了。
    // 所以节点在用时，优先引导换节点 / 改回直连，而不是让用户去查 WiFi。
    if (hasNode) {
        if (code == QLatin1String("TimeOut"))
            return QStringLiteral("节点超时：当前分流节点无响应，"
                                  "请到「设置 → 分流」换一个节点，或临时改用直连");
        if (code == QLatin1String("ResetErr"))
            return QStringLiteral("节点断连：当前分流节点主动断开了连接，"
                                  "请换一个节点后重试");
        if (code == QLatin1String("ConnectErr"))
            return QStringLiteral("节点不可达：无法建立到该节点的连接，"
                                  "该节点可能已失效，请换节点");
        if (code == QLatin1String("DnsError"))
            return QStringLiteral("域名解析失败：请检查 DoH 设置，或改用直连排查");
        if (code == QLatin1String("SSLErr"))
            return QStringLiteral("证书校验失败：该线路可能被中间人劫持，"
                                  "请换节点，不建议继续使用");
    }

    if (code == QLatin1String("TimeOut"))
        return QStringLiteral("网络超时：请检查网络连接，稍后重试");
    if (code == QLatin1String("ResetErr"))
        return QStringLiteral("连接被重置：网络不稳定或服务端限制了该请求，"
                              "可稍后重试；若持续出现请尝试更换分流节点");
    if (code == QLatin1String("ConnectErr"))
        return QStringLiteral("连接失败：无法连接到服务器，请检查网络或代理设置");
    if (code == QLatin1String("DnsError"))
        return QStringLiteral("域名解析失败：请检查网络与 DNS / DoH 设置");
    if (code == QLatin1String("SSLErr"))
        return QStringLiteral("证书校验失败：连接不安全，已中止");
    if (code == QLatin1String("Busy"))
        return QStringLiteral("请求过于频繁：上一请求尚未结束，请稍后重试");
    if (code == QLatin1String("UserError"))
        return QStringLiteral("请求参数错误");
    if (code == QLatin1String("NetError"))
        return QStringLiteral("网络异常：请检查网络后重试");
    return QString();
}

QString NetResult::Summary() const
{
    if (!ok) {
        return QStringLiteral("net ERR %1: %2 (attempts=%3, %4ms)")
            .arg(errorCode, errorText)
            .arg(attempts)
            .arg(elapsedMs);
    }
    return QStringLiteral("net OK %1 %2B %3ms%4%5")
        .arg(httpStatus)
        .arg(bodyLen)
        .arg(elapsedMs)
        .arg(truncated ? QStringLiteral(" truncated") : QString())
        .arg(httpError ? QStringLiteral(" (http_error)") : QString());
}

NetClient::NetClient(QObject *parent)
    : QObject(parent)
    , manager_(new QNetworkAccessManager(this))
{
    attemptTimer_.setSingleShot(true);
    connect(&attemptTimer_, &QTimer::timeout, this, [this] {
        if (!reply_)
            return;
        timedOut_ = true;
        C1_NET_ERROR("attempt %d timed out after %dms", attempt_, attemptTimer_.interval());
        reply_->abort();  // 触发 finished，由 OnReplyFinished 统一收口
    });
}

void NetClient::SetDnsResolveHookForTest(DnsResolveHook hook)
{
    DnsResolveHookRef() = std::move(hook);
}

void NetClient::SetForceH3ProbeForTest(bool on)
{
    ForceH3ProbeRef() = on;
}

int NetClient::EnsureCaCertificates(const QString &pemPath)
{
    QList<QSslCertificate> bundled;
    // 顺序：显式传入 > Qt 资源（编进二进制，最快）> APK assets。
    // 实测 assets 读 236KB 要 8 秒（Android assets 路径引擎的已知开销），所以资源优先。
    const QStringList candidates = {
        pemPath,
        QStringLiteral(":/assets/cacert.pem"),
        QStringLiteral(":/cacert.pem"),
        QStringLiteral("assets:/cacert.pem"),
    };
    for (const QString &path : candidates) {
        if (path.isEmpty())
            continue;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            C1_NET_INFO("CA candidate unreadable: %s (%s)", qPrintable(path),
                        qPrintable(f.errorString()));
            continue;
        }
        bundled = QSslCertificate::fromData(f.readAll(), QSsl::Pem);
        C1_NET_INFO("CA candidate %s -> %d certs", qPrintable(path), int(bundled.size()));
        if (!bundled.isEmpty())
            break;
    }

    QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
    QList<QSslCertificate> all = cfg.caCertificates();
    all += bundled;
    // 系统库在 Android 上未必可用（OpenSSL 后端拿不到 Java keystore），拿到就并进去，
    // 拿不到也不致命——内置 pem 才是主路径。
    const QList<QSslCertificate> system = QSslConfiguration::systemCaCertificates();
    all += system;
    cfg.setCaCertificates(all);
    cfg.setProtocol(QSsl::TlsV1_2OrLater);
    QSslConfiguration::setDefaultConfiguration(cfg);

    C1_NET_INFO("CA ready: bundled=%d system=%d total=%d (tls=%s)",
                int(bundled.size()), int(system.size()), int(all.size()),
                qPrintable(QSslSocket::activeBackend()));
    return all.size();
}

int NetClient::PerAttemptMs() const
{
    return qMax(200, pending_.timeoutMs / attemptsAllowed_);
}

bool NetClient::Send(const NetRequest &req)
{
    if (busy_) {
        lastError_ = QStringLiteral("net busy: request in flight");
        C1_NET_ERROR("%s", qPrintable(lastError_));
        return false;
    }
    const QString scheme = req.url.scheme().toLower();
    if (!req.url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
        NetResult r;
        r.errorCode = QStringLiteral("UserError");
        r.errorText = QStringLiteral("bad url: %1").arg(req.url.toString());
        r.attempts = 0;
        lastError_ = r.errorCode + QStringLiteral(": ") + r.errorText;
        C1_NET_ERROR("%s", qPrintable(lastError_));
        emit Finished(r);
        return false;
    }

    pending_ = req;
    pending_.method = req.method.toUpper();
    attempt_ = 0;
    attemptsAllowed_ = qMax(1, req.retries + 1);
    busy_ = true;
    started_.start();
    StartAttempt();
    return true;
}

bool NetClient::Get(const QUrl &url, int timeoutMs)
{
    NetRequest req;
    req.url = url;
    req.timeoutMs = timeoutMs;
    return Send(req);
}

void NetClient::StartAttempt()
{
    ++attempt_;
    body_.clear();
    truncated_ = false;
    abortedForLimit_ = false;
    timedOut_ = false;

    // 测试钩子：解析错误在真正建连前直接收口，不查系统 DNS（E-08 确定性）。
    if (const auto &hook = DnsResolveHookRef(); hook) {
        const QString code = hook(pending_.url.host());
        if (!code.isEmpty()) {
            NetResult r;
            r.attempts = attempt_;
            r.elapsedMs = started_.elapsed();
            r.errorCode = code;
            r.errorText = QStringLiteral("dns resolve failed (test hook): %1")
                              .arg(pending_.url.host());
            lastError_ = code + QStringLiteral(": ") + r.errorText;
            C1_NET_ERROR("attempt %d failed (dns hook): %s", attempt_, qPrintable(lastError_));
            if (IsRetryable(code) && attempt_ < attemptsAllowed_) {
                QTimer::singleShot(150 * attempt_, this, [this] { StartAttempt(); });
                return;
            }
            Finish(r);
            return;
        }
    }

    // 节点 IP 覆盖：QNetworkAccessManager 的 SNI 固定取 URL 的 host，
    // 把 host 换成 IP 会被 Cloudflare 断连；只能自己用 QSslSocket 连 IP、用域名做 SNI。
    if (!pending_.connectIp.isEmpty()) {
        StartSocketAttempt(false);
        return;
    }

    // 直连也尝试 H3：0.90 起 H3 默认开启，QUIC 后端可用 + https GET 即进入。
    // quicOnly 保证失败后回到 QNAM/HTTP2，不会把请求悄悄换成 NodeHttp 的 HTTP/1.1 栈。
    // Q4：若这条路径上的 H3+ECH 组合已被服务端拒绝，本进程内不再白试一次。
    const bool httpsGet = pending_.url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0
                          && pending_.method == QLatin1String("GET")
                          && pending_.body.isEmpty();
    const bool echBlocked = ProxyConfig::EchH3Blocked(
        pending_.url.host(),
        ProxyConfig::EchH3NodeKey(pending_.url.host(), pending_.connectIp));
    const bool h3Eligible = httpsGet && ProxyConfig::Http3Enabled() && quic::Available()
                            && !echBlocked;
    if (ForceH3ProbeRef() ? httpsGet : h3Eligible) {
        StartSocketAttempt(true);
        return;
    }

    StartQnamAttempt();
}

void NetClient::StartQnamAttempt()
{
    QNetworkRequest qr(pending_.url);
    for (auto it = pending_.headers.constBegin(); it != pending_.headers.constEnd(); ++it)
        qr.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
    if (!pending_.headers.contains(QStringLiteral("User-Agent")))
        qr.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JMComic-C1/1.0"));
    qr.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                    QNetworkRequest::NoLessSafeRedirectPolicy);
    qr.setMaximumRedirectsAllowed(5);
    // Python 的 CurlHttpVersion.V2_0 默认值。HTTP/3 开关在 Qt 6.12 无 QUIC 后端时
    // 会降级到这一档（见 ProxyConfig::AdvancedStatus），显式打开便于观测实际协议。
    qr.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);

    const QByteArray verb = pending_.method.toLatin1();
    reply_ = manager_->sendCustomRequest(qr, verb, pending_.body);
    connect(reply_, &QNetworkReply::readyRead, this, &NetClient::Accumulate);
    connect(reply_, &QNetworkReply::finished, this, &NetClient::OnReplyFinished);
    // SSL 错误显式记录：默认 Qt 会直接判失败，但日志里只有 "SSL handshake failed"，
    // 分不清是缺 CA、协议版本还是域名不匹配。
    connect(reply_, &QNetworkReply::sslErrors, this, [](const QList<QSslError> &errors) {
        for (const QSslError &e : errors)
            C1_NET_ERROR("ssl error: %s", qPrintable(e.errorString()));
    });

    C1_NET_INFO("req %d/%d %s %s (timeout=%dms/attempt)",
                attempt_, attemptsAllowed_, verb.constData(),
                qPrintable(pending_.url.toString()), PerAttemptMs());
    attemptTimer_.start(PerAttemptMs());
}

void NetClient::StartSocketAttempt(bool h3Only)
{
    if (!nodeHttp_) {
        nodeHttp_ = new NodeHttp(this);
        connect(nodeHttp_, &NodeHttp::Log, this,
                [](const QString &line) { C1_NET_INFO("%s", qPrintable(line)); });
    }

    NodeHttpRequest hr;
    hr.method = pending_.method.toLatin1();
    hr.url = pending_.url;
    hr.connectIp = pending_.connectIp;
    hr.sniHost = pending_.peerName;
    hr.headers = pending_.headers;
    hr.body = pending_.body;
    hr.timeoutMs = PerAttemptMs();
    hr.maxBytes = pending_.maxBytes;
    hr.quicOnly = h3Only;

    if (h3Only) {
        C1_NET_INFO("req %d/%d %s %s via h3-probe (timeout=%dms)", attempt_, attemptsAllowed_,
                    hr.method.constData(), qPrintable(hr.url.toString(QUrl::RemoveQuery)),
                    hr.timeoutMs);
    } else {
        C1_NET_INFO("req %d/%d %s %s via node %s (sni=%s, timeout=%dms)", attempt_, attemptsAllowed_,
                    hr.method.constData(), qPrintable(hr.url.toString(QUrl::RemoveQuery)),
                    qPrintable(hr.connectIp), qPrintable(hr.sniHost), hr.timeoutMs);
    }
    nodeHttp_->Send(hr, [this](const NodeHttpResponse &r) { OnSocketResponse(r); });
}

void NetClient::OnSocketResponse(const NodeHttpResponse &r)
{
    NetResult out;
    out.attempts = attempt_;
    out.elapsedMs = r.elapsedMs;
    out.httpStatus = r.status;
    out.truncated = r.truncated;

    if (!r.ok) {
        // 直连 H3 探测没拿到结果（开关冷却 / 超时 / 失败注入 / QUIC 不可用）：
        // 换回 QNAM/HTTP2 继续同一次逻辑请求，不记为一次失败尝试、不占重试次数。
        if (r.error == QLatin1String(kH3Unavailable)) {
            C1_NET_INFO("h3 probe unavailable, fallback to QNAM for %s",
                        qPrintable(pending_.url.host()));
            StartQnamAttempt();
            return;
        }
        // T2：QUIC 通道的证书校验失败不能回退到 Qt 的另一套 CA 重试。
        // 这里直接收口为 SSLErr，保证"证书错误不回退"在直连路径同样成立。
        if (r.error.startsWith(QLatin1String(kH3CertFailure))) {
            out.errorCode = QStringLiteral("SSLErr");
            out.errorText = r.error.mid(QString::fromLatin1(kH3CertFailure).size());
            lastError_ = out.errorCode + QStringLiteral(": ") + out.errorText;
            C1_NET_ERROR("attempt %d failed (h3 cert, no fallback): %s", attempt_,
                         qPrintable(lastError_));
            Finish(out);
            return;
        }
        // D-05：分类补充 NodeHttp 的传输/证书错误文本，保证与 QNAM 路径同一套错误码。
        // 证书相关（QSslSocket/OpenSSL/TlsChannel）一律 SSLErr 且不重试，避免被
        // 当成可重试的传输错误绕过"证书失败不回退/不重试"约束。
        QString code = QStringLiteral("NetError");
        if (r.error.contains(QStringLiteral("timeout"), Qt::CaseInsensitive))
            code = QStringLiteral("TimeOut");
        else if (r.error.contains(QStringLiteral("ssl"), Qt::CaseInsensitive)
                 || r.error.contains(QStringLiteral("tls"), Qt::CaseInsensitive)
                 || r.error.contains(QStringLiteral("certificate"), Qt::CaseInsensitive)
                 || r.error.contains(QStringLiteral("verify"), Qt::CaseInsensitive))
            code = QStringLiteral("SSLErr");
        else if (r.error.contains(QStringLiteral("refused"), Qt::CaseInsensitive))
            code = QStringLiteral("ConnectErr");
        else if (r.error.contains(QStringLiteral("reset"), Qt::CaseInsensitive)
                 || r.error.contains(QStringLiteral("closed"), Qt::CaseInsensitive)
                 || r.error.contains(QStringLiteral("incomplete"), Qt::CaseInsensitive))
            code = QStringLiteral("ResetErr");
        else if (r.error.contains(QStringLiteral("Host"), Qt::CaseInsensitive))
            code = QStringLiteral("DnsError");

        out.errorCode = code;
        out.errorText = r.error;
        lastError_ = code + QStringLiteral(": ") + r.error;
        C1_NET_ERROR("attempt %d failed (node): %s", attempt_, qPrintable(lastError_));
        if (IsRetryable(code) && attempt_ < attemptsAllowed_) {
            QTimer::singleShot(150 * attempt_, this, [this] { StartAttempt(); });
            return;
        }
        Finish(out);
        return;
    }

    out.ok = true;
    out.httpError = r.httpError;
    out.body = r.body;
    out.bodyLen = r.body.size();
    Finish(out);
}

void NetClient::Accumulate()
{
    if (!reply_)
        return;
    const qint64 remain = pending_.maxBytes - body_.size();
    if (remain <= 0) {
        truncated_ = true;
        abortedForLimit_ = true;
        reply_->abort();
        return;
    }
    body_.append(reply_->read(remain));
    if (body_.size() >= pending_.maxBytes) {
        truncated_ = true;
        abortedForLimit_ = true;
        reply_->abort();
    }
}

void NetClient::OnReplyFinished()
{
    if (!reply_)
        return;
    attemptTimer_.stop();

    QNetworkReply *reply = reply_;
    reply_ = nullptr;
    reply->deleteLater();

    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    NetResult r;
    r.attempts = attempt_;
    r.elapsedMs = started_.elapsed();
    r.httpStatus = httpStatus;
    r.truncated = truncated_;

    // 被 maxBytes 截断时 abort 会带来 OperationCanceledError，但我们确实拿到了响应头与部分体。
    // 超时也一样会 abort，但**状态不同**：超时后到达的 finished 即使带着 200 头，
    // body 也可能是空的（实测模拟器上响应头先到、体被 7.5s 预算掐掉）——
    // 若不拦住，会把 "net OK 200 0B" 当成功交给上层，解密必然失败且难查。
    // D-05：除了 maxBytes 主动 abort，任何 reply 错误都按失败收口（不再只看
    // httpStatus < 100）。否则"已收到 200 头、但 chunked / Content-Length 体被
    // 服务端提前断开"会被当成成功，把半截 body 交给上层解密；重定向超限/降级
    // 这类带 3xx 状态码的错误同样必须走失败分支。
    if (timedOut_ || (!abortedForLimit_ && reply->error() != QNetworkReply::NoError
                      && httpStatus < 400)) {
        QString code = ClassifyReply(reply->error(), timedOut_);
        // 响应头已到、读体阶段被对端关闭：归类 ResetErr（连接被重置/提前断开），
        // 与 NodeHttp 的 closed mid-body/incomplete body 口径一致。
        if (code == QLatin1String("ConnectErr") && httpStatus >= 100
            && reply->error() == QNetworkReply::RemoteHostClosedError)
            code = QStringLiteral("ResetErr");
        r.errorCode = code;
        r.errorText = reply->errorString();
        lastError_ = code + QStringLiteral(": ") + r.errorText;
        C1_NET_ERROR("attempt %d failed: %s", attempt_, qPrintable(lastError_));

        if (IsRetryable(code) && attempt_ < attemptsAllowed_) {
            // 通道仍归本次逻辑请求所有：下一轮 attempt 继续复用 busy_ 状态
            QTimer::singleShot(150 * attempt_, this, [this] { StartAttempt(); });
            return;
        }
        Finish(r);
        return;
    }

    // 拿到响应（含 4xx/5xx）
    if (!abortedForLimit_)
        body_.append(reply->readAll());
    r.ok = true;
    r.httpError = httpStatus >= 400;
    r.body = body_;
    r.bodyLen = body_.size();
    // 只报一次，避免每条请求刷屏；用来确认 HTTP/3 降级后确实走的是 HTTP/2
    static bool protoLogged = false;
    if (!protoLogged) {
        protoLogged = true;
        C1_NET_INFO("transport: %s", reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool()
                                         ? "HTTP/2" : "HTTP/1.1");
    }
    Finish(r);
}

void NetClient::Finish(const NetResult &result)
{
    busy_ = false;
    C1_NET_INFO("%s", qPrintable(result.Summary()));
    emit Finished(result);
}
