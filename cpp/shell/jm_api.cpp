#include "jm_api.h"

#include "doh_client.h"
#include "jm_crypto.h"

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrlQuery>

#include <memory>

namespace {

// 与 jmcomic 的 APP_HEADERS_TEMPLATE 一致：服务端会按 UA 决定返回哪套数据。
// 外壳注册了 UA 池（SetUserAgentProvider）后由池子决定用哪一条。
const char *kUserAgent =
    "Mozilla/5.0 (Linux; Android 9; V1938CT Build/PQ3A.190705.11211812; wv) "
    "AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 Chrome/91.0.4472.114 Safari/537.36";

QString JStr(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isString())
        return v.toString();
    if (v.isDouble())
        return QString::number(static_cast<qint64>(v.toDouble()));
    return QString();
}

qint64 JInt64(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return static_cast<qint64>(v.toDouble());
    if (v.isString())
        return v.toString().toLongLong();
    return 0;
}

// 整数也可能是字符串（不同账号类型的响应不一致），两种都吃。
int JInt(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return static_cast<int>(v.toDouble());
    if (v.isString())
        return v.toString().toInt();
    return 0;
}

// 布尔也可能是字符串 / 数字（purchased、is_favorite 在不同响应里形态不一）
bool JBool(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isBool())
        return v.toBool();
    if (v.isDouble())
        return v.toDouble() != 0;
    if (v.isString()) {
        const QString s = v.toString().trimmed().toLower();
        return s == QLatin1String("true") || s == QLatin1String("1")
               || s == QLatin1String("yes");
    }
    return false;
}

QStringList JStrList(const QJsonObject &o, const char *key)
{
    QStringList out;
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isArray()) {
        for (const QJsonValue &item : v.toArray()) {
            if (item.isString())
                out << item.toString();
        }
    } else if (v.isString()) {
        // photo 的 tags 是空格分隔的一整串（album 是数组），两种都要吃
        const QString text = v.toString().trimmed();
        if (!text.isEmpty())
            out = text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    }
    return out;
}

QString JAuthor(const QJsonObject &o)
{
    const QJsonValue v = o.value(QLatin1String("author"));
    if (v.isArray()) {
        QStringList names;
        for (const QJsonValue &item : v.toArray()) {
            if (item.isString())
                names << item.toString();
        }
        return names.join(QStringLiteral(", "));
    }
    return v.toString();
}

// /chapter 的 images：旧版是文件名数组（"00001.webp"），新版可能是
// {"page":1,"image":"..."} 的对象数组。两种都吃，统一取"末段文件名"。
QStringList JImageNames(const QJsonObject &o)
{
    QStringList out;
    for (const QJsonValue &v : o.value(QLatin1String("images")).toArray()) {
        QString name;
        if (v.isString()) {
            name = v.toString();
        } else if (v.isObject()) {
            const QJsonObject item = v.toObject();
            name = JStr(item, "image");
            if (name.isEmpty())
                name = JStr(item, "name");
        }
        name = name.trimmed();
        if (name.isEmpty())
            continue;
        const int slash = name.lastIndexOf(QLatin1Char('/'));
        if (slash >= 0)
            name = name.mid(slash + 1);
        if (!name.isEmpty())
            out << name;
    }
    return out;
}

QVector<JmChapter> JSeries(const QJsonObject &o)
{
    QVector<JmChapter> out;
    for (const QJsonValue &v : o.value(QLatin1String("series")).toArray()) {
        const QJsonObject c = v.toObject();
        JmChapter ch;
        ch.id = JStr(c, "id");
        ch.name = JStr(c, "name");
        ch.sort = JStr(c, "sort");
        if (!ch.id.isEmpty())
            out.append(ch);
    }
    return out;
}

JmComicItem JItem(const QJsonObject &o)
{
    JmComicItem item;
    item.id = JStr(o, "id");
    item.name = JStr(o, "name");
    item.author = JAuthor(o);
    item.cover = JStr(o, "image");
    // 列表接口的 image 字段实测全为空，Python 版也是按 id 拼固定命名。
    // 这里统一补齐，UI 只负责加图片 CDN 前缀。
    if (item.cover.isEmpty() && !item.id.isEmpty())
        item.cover = QStringLiteral("media/albums/%1_3x4.jpg").arg(item.id);
    const QJsonObject cat = o.value(QLatin1String("category")).toObject();
    item.category = JStr(cat, "title");
    return item;
}

// 服务端的错误正文是 GBK（实测 /login 的 401 回
// {"code":401,"data":[],"errorMsg":"<GBK 字节>"}），按 UTF-8 解会变成一串
// "锟斤拷"。先按 UTF-8 解，出现替换字符就退回本机 8 位编码（中文 Windows 是 GBK）。
QString DecodeServerText(const QByteArray &bytes)
{
    QString s = QString::fromUtf8(bytes);
    if (s.contains(QChar(0xFFFD)))
        s = QString::fromLocal8Bit(bytes);
    return s;
}

// 从原始正文里摘出 errorMsg 的字节再解码（QJsonDocument 会按 UTF-8 解，乱码就丢了）。
QString ExtractServerErrorMsg(const QByteArray &body)
{
    const QByteArray key = "\"errorMsg\":\"";
    int i = body.indexOf(key);
    if (i < 0)
        return QString();
    i += key.size();
    const int j = body.indexOf('"', i);
    if (j <= i)
        return QString();
    return DecodeServerText(body.mid(i, j - i));
}

}  // namespace

JmApi::JmApi(NetClient *net, QObject *parent)
    : QObject(parent), net_(net), domains_(DefaultDomains()), imageDomains_(DefaultImageDomains())
{
    connect(net_, &NetClient::Finished, this, [this](const NetResult &r) {
        const Handler h = handler_;
        handler_ = nullptr;
        if (h)
            h(r, QString());
        pumping_ = false;
        Pump();
    });
}

QStringList JmApi::DefaultDomains()
{
    // 上游 2.7.15 的 DOMAIN_API_LIST：cdnutc.club / cdnutc.cc / cdngwc.net /
    // cdngwc.club / cdnutc.me。2026-12-14 实测 cdngwc.net 不可达、
    // cdngwc.club 抖动，故在「连通性优先」的前提下取 cdnhjk.net + 上游新增的
    // cdnutc.cc / cdnutc.me 与 cdngwc.cc（顺序固定，便于日志复现）。
    return {QStringLiteral("www.cdnhjk.net"), QStringLiteral("www.cdngwc.cc"),
            QStringLiteral("www.cdnutc.cc"), QStringLiteral("www.cdnutc.me")};
}

QStringList JmApi::DefaultImageDomains()
{
    // 上游 2.7.15 的 DOMAIN_IMAGE_LIST（8 条）。这里按上游列表给全，请求失败时
    // RotateImageDomain() 会自然跳过不可用节点。
    return {QStringLiteral("cdn-msp.jmdanjonproxy.vip"),
            QStringLiteral("cdn-msp2.jmdanjonproxy.vip"),
            QStringLiteral("cdn-msp.jmdanjonproxy.xyz"),
            QStringLiteral("cdn-msp12.jmdanjonproxy.xyz"),
            QStringLiteral("cdn-msp.jmapiproxy3.cc"),
            QStringLiteral("cdn-msp2.jmapiproxy3.cc"),
            QStringLiteral("cdn-msp.jmapiproxy1.cc"),
            QStringLiteral("cdn-msp.jmapiproxy2.cc")};
}

void JmApi::SetDomains(const QStringList &domains)
{
    if (domains.isEmpty())
        return;
    domains_ = domains;
    index_ = 0;
}

void JmApi::SetImageDomains(const QStringList &domains)
{
    if (domains.isEmpty())
        return;
    imageDomains_ = domains;
    imageIndex_ = 0;
}

void JmApi::SetProxyRoute(const QString &proxyHost, const QString &originHost)
{
    proxyHost_ = proxyHost.trimmed();
    proxyOrigin_ = originHost.trimmed();
    emit Log(QStringLiteral("proxy route %1")
                 .arg(proxyHost_.isEmpty() ? QStringLiteral("off") : proxyHost_));
}

void JmApi::SetNodeOverride(const QString &ip, bool enabled)
{
    nodeIp_ = ip.trimmed();
    nodeOverride_ = enabled && !nodeIp_.isEmpty();
    emit Log(QStringLiteral("node override %1 (%2)")
                 .arg(nodeOverride_ ? nodeIp_ : QStringLiteral("off"),
                      enabled ? QStringLiteral("cdn line") : QStringLiteral("domain line")));
}

void JmApi::RotateImageDomain()
{
    if (imageDomains_.size() <= 1)
        return;
    imageIndex_ = (imageIndex_ + 1) % imageDomains_.size();
    emit Log(QStringLiteral("image domain -> %1").arg(ImageDomain()));
}

QString JmApi::Ts() const
{
    return QString::number(QDateTime::currentSecsSinceEpoch());
}

void JmApi::SetUserAgentProvider(UaProvider provider)
{
    uaProvider_ = std::move(provider);
}

void JmApi::ClearSession()
{
    avs_.clear();
    uid_ = 0;
    userName_.clear();
    signedToday_ = false;
    pendingSign_ = false;
    // 换账号后补签额度与签到记录都属于上一个账号，必须一起清掉，
    // 否则新账号会看到「本月补签 3/5」这种别人的状态。
    dailyId_ = 0;
    makeupLimit_ = 0;
    makeupUsed_ = 0;
    signRecord_.clear();
}

void JmApi::RestoreSession(const QByteArray &avs, const QString &userName)
{
    avs_ = avs;
    userName_ = userName;
    if (!avs_.isEmpty())
        emit Log(QStringLiteral("session restored user=%1").arg(userName_));
}

void JmApi::Enqueue(const Job &job, const QString &tracePath)
{
    if (!tracePath.isEmpty())
        queuedPathTrace_.append(tracePath);
    jobs_.append(job);
    Pump();
}

void JmApi::EnqueueFront(const Job &job, const QString &tracePath)
{
    if (!tracePath.isEmpty())
        queuedPathTrace_.append(tracePath);
    jobs_.prepend(job);
    Pump();
}

QStringList JmApi::TakeRequestQueueTrace()
{
    const QStringList out = queuedPathTrace_;
    queuedPathTrace_.clear();
    return out;
}

void JmApi::Pump()
{
    if (pumping_ || jobs_.isEmpty() || net_->IsBusy())
        return;
    pumping_ = true;
    const Job job = jobs_.takeFirst();
    job();
}

void JmApi::RotateDomain(const QString &why)
{
    if (domains_.size() <= 1)
        return;
    index_ = (index_ + 1) % domains_.size();
    emit Log(QStringLiteral("domain -> %1 (%2)").arg(Domain(), why));
}

bool JmApi::IsLineFailure(const QString &path, const NetResult &r)
{
    if (!r.ok)
        return true;   // 传输层失败：超时 / 连接被重置 / DNS 失败
    // /login 没有会话可失效，HTTP 401 只能是线路 / 边缘节点问题。
    return path == QLatin1String("/login") && r.httpError && r.httpStatus == 401;
}

bool JmApi::ShouldSendSession(const QString &path, bool withSession, bool hasAvs)
{
    if (path == QLatin1String("/login"))
        return false;
    return withSession && hasAvs;
}

bool JmApi::Idle() const
{
    return !pumping_ && jobs_.isEmpty() && net_ && !net_->IsBusy();
}

bool JmApi::NeedsDirectSession(const QString &path)
{
    // 这些接口依赖 AVS Cookie 或 Set-Cookie 语义，必须直连源站域名。
    // 其余公开接口（/setting、搜索、详情、图床等）仍可走 US 反代。
    static const char *const paths[] = {
        "/login", "/favorite", "/favorite_folder", "/daily", "/daily_chk",
        "/comment", "/coin_buy_comics", "/watch_list",
    };
    for (const char *p : paths) {
        if (path == QLatin1String(p))
            return true;
    }
    return false;
}

QString JmApi::NormalizeId(const QString &raw)
{
    // Python JmcomicText.parse_to_jm_id 的 C++ 等价实现。识别不出时返回
    // trim 后的原串（旧行为），不抛异常——界面里粘贴的内容不该让整个请求崩掉。
    const QString text = raw.trimmed();
    if (text.isEmpty())
        return text;

    bool allDigits = true;
    for (const QChar c : text) {
        if (!c.isDigit()) {
            allDigits = false;
            break;
        }
    }
    if (allDigits)
        return text;

    if (text.size() >= 3 && (text.at(0) == QLatin1Char('J') || text.at(0) == QLatin1Char('j'))
        && (text.at(1) == QLatin1Char('M') || text.at(1) == QLatin1Char('m'))) {
        const QString rest = text.mid(2).trimmed();
        bool restDigits = !rest.isEmpty();
        for (const QChar c : rest) {
            if (!c.isDigit()) {
                restDigits = false;
                break;
            }
        }
        if (restDigits)
            return rest;
    }

    // https://xxx/photo/412038、https://xxx/photos/412038、/album/412038 ...
    static const QRegularExpression mediaRe(
        QStringLiteral("(?:photos?|albums?|chapters?)/(\\d+)"),
        QRegularExpression::CaseInsensitiveOption);
    const auto media = mediaRe.match(text);
    if (media.hasMatch())
        return media.captured(1);

    // https://xxx/album/?id=412038
    static const QRegularExpression idRe(QStringLiteral("[?&]id=(\\d+)"));
    const auto id = idRe.match(text);
    if (id.hasMatch())
        return id.captured(1);

    return text;
}

bool JmApi::AlbumNeedsRedirect(const QString &seriesId, const QString &albumId)
{
    const QString s = seriesId.trimmed();
    return !s.isEmpty() && s != QLatin1String("0") && s != albumId.trimmed();
}

int JmApi::CompareVersions(const QString &v1, const QString &v2)
{
    auto parts = [](const QString &v) {
        QVector<int> out;
        const QStringList list = v.trimmed().split(QLatin1Char('.'), Qt::SkipEmptyParts);
        out.reserve(list.size());
        for (const QString &p : list) {
            bool ok = false;
            const int n = p.toInt(&ok);
            out.append(ok ? n : 0);
        }
        return out;
    };
    QVector<int> a = parts(v1);
    QVector<int> b = parts(v2);
    const int len = qMax(a.size(), b.size());
    while (a.size() < len)
        a.append(0);
    while (b.size() < len)
        b.append(0);
    for (int i = 0; i < len; ++i) {
        if (a.at(i) != b.at(i))
            return a.at(i) > b.at(i) ? 1 : -1;
    }
    return 0;
}

QByteArray JmApi::StripBom(const QByteArray &plain)
{
    // Python 2.7.8：try_parse_json_object 先 lstrip('\ufeff')。服务端偶发在明文
    // 前面带 BOM，QJsonDocument::fromJson 会直接判「不是 JSON」，进而被当成
    // 解密失败空转到重试耗尽。
    if (plain.startsWith(QByteArrayLiteral("\xEF\xBB\xBF")))
        return plain.mid(3);
    return plain;
}

bool JmApi::IsAlreadySignedMsg(const QString &msg)
{
    // 与 Python JmUserClient.DAILY_ALREADY_CHECKED_IN_KEYWORDS 逐条一致。
    static const char *const keywords[] = {
        "今天已經簽到過了", "今天已经签到过了", "已完成打卡", "今天已经签到",
        "今日已完成",       "已簽到",         "簽到過",     "已完成",
        "已签到",           "签到过",
    };
    for (const char *kw : keywords) {
        if (msg.contains(QString::fromUtf8(kw)))
            return true;
    }
    return false;
}

void JmApi::Request(const QString &path, const QVector<QPair<QString, QString>> &query,
                    const Handler &handler, bool post, const QByteArray &body,
                    const QString &secret, qint64 maxBytes, bool withSession, int retries)
{
    const QString sec = secret.isEmpty() ? QString::fromLatin1(JmCrypto::kTokenSecret) : secret;
    // 域名轮换重发：每次尝试都重新取 ts（token 与 AES key 都绑 ts），
    // 所以 handler 必须收到"这一次"的 ts，而不是最初那个。
    auto left = std::make_shared<int>(domains_.size());
    auto send = std::make_shared<std::function<void()>>();

    *send = [this, path, query, post, body, sec, maxBytes, withSession, retries, handler, left,
             send]() {
        const QString ts = Ts();
        const QString apiHost = Domain();
        QUrl url(QStringLiteral("https://") + apiHost + path);
        QUrlQuery q;
        for (const auto &kv : query)
            q.addQueryItem(kv.first, kv.second);
        if (!q.isEmpty())
            url.setQuery(q);
        // 账号接口不能走反代：反代不转发 AVS Cookie，会把有效登录态误判成 401。
        const bool useProxy = !proxyHost_.isEmpty() && !NeedsDirectSession(path);
        if (useProxy) {
            // 与 Python __DealHeaders 一致：host 改成反代域名，原 host 进路径第一段
            const QString origin = proxyOrigin_.isEmpty() ? apiHost : proxyOrigin_;
            url.setHost(proxyHost_);
            url.setPath(QLatin1Char('/') + origin + url.path(QUrl::FullyEncoded));
        }

        NetRequest req;
        req.method = post ? QStringLiteral("POST") : QStringLiteral("GET");
        req.url = url;
        // 15s 总预算：弱网/黑洞代理下必须在 15s 内进入错误态并停掉 loading
        // 动效；单次 7.5s 仍覆盖正常 5s 级响应。
        req.timeoutMs = 15000;
        // 默认 1 次重试（弱网覆盖）；非幂等写操作由调用方传 0
        // （Python 2.7.15：移动端 fetchPost 完全不重试）。
        req.retries = qMax(0, retries);
        req.maxBytes = maxBytes;
        req.headers.insert(QStringLiteral("User-Agent"),
                           uaProvider_ ? uaProvider_() : QString::fromLatin1(kUserAgent));
        // 和封面请求保持一致：部分边缘节点对缺 Referer 的请求会直接断连/超时
        // （真机实测同样 curl 2.9s、Qt 连续 20s 超时，加上后明显稳定）。
        req.headers.insert(QStringLiteral("Referer"),
                           QStringLiteral("https://%1/").arg(Domain()));
        req.headers.insert(QStringLiteral("Accept"), QStringLiteral("application/json, */*"));
        // 与参考客户端（Python GetHeader）对齐：每个接口请求都带 version 头。
        req.headers.insert(QStringLiteral("version"),
                           QString::fromLatin1(JmCrypto::kClientVersionHeader));
        if (nodeOverride_) {
            // Python 的 SetCurlOpt(dnsIpList) 同语义：TCP 连接落到节点 IP，
            // TLS 的 SNI / 证书校验名 / Host 仍是接口域名（NetClient 走 NodeHttp）。
            req.connectIp = nodeIp_;
            req.peerName = apiHost;
        } else if (!useProxy && DohClient::I().Active()) {
            // DoH 接管域名解析：连接落到 DoH 返回的 IP，SNI/Host 仍是接口域名。
            // 缓存未命中时本次先用系统 DNS，同时异步预热，下次请求命中。
            const QStringList ips = DohClient::I().CachedIps(apiHost);
            if (!ips.isEmpty()) {
                req.connectIp = ips.first();
                req.peerName = apiHost;
            } else {
                DohClient::I().Resolve(apiHost);
            }
        }
        req.headers.insert(QStringLiteral("token"), JmCrypto::Token(ts, sec));
        req.headers.insert(QStringLiteral("tokenparam"), JmCrypto::TokenParam(ts, appVersion_));
        // withSession=false：登录请求不能带旧会话。Python 的 LoginReq2 在发 /login 前
        // 显式 pop 掉 authorization；这里的等价物就是 AVS Cookie——带着一个已失效的
        // AVS 去登录，边缘节点会直接回 HTTP 401。
        const bool sendAvs = ShouldSendSession(path, withSession, !avs_.isEmpty());
        if (sendAvs)
            req.headers.insert(QStringLiteral("Cookie"),
                               QStringLiteral("AVS=%1").arg(QString::fromLatin1(avs_)));
        if (post) {
            req.headers.insert(QStringLiteral("Content-Type"),
                               QStringLiteral("application/x-www-form-urlencoded"));
            req.body = body;
        }

        handler_ = [this, ts, path, handler, left, send](const NetResult &r, const QString &) {
            // HTTP 错误的正文就是原因（"用户名或密码错误" / 版本不合规 / 节点拦截……），
            // 只看状态码只能得到一句 "http 401"，没法定位。截断到 300 字节打出来。
            if (r.httpError)
                emit Log(QStringLiteral("http %1 %2 body=%3")
                             .arg(r.httpStatus)
                             .arg(path, DecodeServerText(r.body.left(300))));
            // 只有"线路级失败"才换域名：4xx/5xx 说明服务端已经应答，换域名只会更慢。
            if (IsLineFailure(path, r) && *left > 1) {
                --*left;
                const QString before = Domain();
                RotateDomain(path + QLatin1Char(' ') + r.errorCode);
                if (Domain() != before) {
                    (*send)();
                    return;
                }
            }
            handler(r, ts);
        };

        emit Log(QStringLiteral("api %1 %2 cookie=%3 token=%4")
                     .arg(req.method, url.toString(QUrl::RemoveQuery),
                          sendAvs ? QStringLiteral("yes") : QStringLiteral("no"),
                          sec == QLatin1String(JmCrypto::kTokenSecretLogin)
                              ? QStringLiteral("login")
                              : (sec == QLatin1String(JmCrypto::kTokenSecretView)
                                     ? QStringLiteral("view")
                                     : QStringLiteral("normal"))));
        if (!net_->Send(req)) {
            // busy 只可能来自"同一帧里有第二个调用"；这种请求必须显式失败，
            // 不能静默丢掉（否则 UI 永远转圈，且日志里什么都看不到）。
            NetResult r;
            r.errorCode = QStringLiteral("Busy");
            r.errorText = net_->GetLastError();
            const Handler h = handler_;
            handler_ = nullptr;
            if (h)
                h(r, ts);
        }
    };
    (*send)();
}

QByteArray JmApi::Unwrap(const NetResult &r, const QString &ts, QString *error, int *code) const
{
    if (code)
        *code = -1;
    if (!r.ok) {
        // 传输层失败（超时 / 连接被重置 / DNS 失败）**不是**会话失效。
        // 真机上实测过：节点线路抖动时 /favorite 会先 ResetErr 再 TimeOut，
        // 旧代码只把 !r.ok 记成错误串、code 保持 -1，看着没问题；但一旦某个
        // 分支把"没拿到明文"当成 401 处理，就会把好好的登录态清掉。
        // 这里显式把 code 标成 0（"传输失败，与鉴权无关"），让调用方拒绝
        // 按会话失效来收口。
        if (error)
            *error = r.errorText.isEmpty() ? r.errorCode : r.errorText;
        if (code)
            *code = 0;
        return QByteArray();
    }
    const QByteArray body = StripBom(r.body);
    if (r.httpError) {
        // 401 的正文就是原因（账号或密码错误 / 版本不合规 / 节点拦截……），直接把
        // 服务端的 errorMsg 摆出来，比只给一句 "http 401" 有用得多。
        const QString reason = ExtractServerErrorMsg(body);
        if (error)
            *error = reason.isEmpty() ? QStringLiteral("http %1").arg(r.httpStatus)
                                      : QStringLiteral("http %1：%2").arg(r.httpStatus).arg(reason);
        // 401 有两种形态：CDN/节点线路直接回 HTTP 401（实测 100B 正文），
        // 源站则回 HTTP 200 + {"code":401}。两种都要能被"会话失效"识别。
        // 其余 4xx/5xx（含 403/429/5xx 风控页面）**一律不当作会话失效**：
        // 服务端限流与节点拦截会返回这些状态码，清登录态等于把用户踢下线。
        if (code)
            *code = (r.httpStatus == 401) ? 401 : 0;
        return QByteArray();
    }

    QJsonParseError perr{};
    QJsonDocument doc = QJsonDocument::fromJson(body, &perr);
    if (!doc.isObject() && perr.error != QJsonParseError::NoError) {
        // /setting 的真实响应会带前后杂字节（Python 版用 try_parse_json_object 兼容），
        // 这里退一步：取第一个 '{' 到最后一个 '}' 之间的片段再解一次。
        const int start = body.indexOf('{');
        const int end = body.lastIndexOf('}');
        if (start >= 0 && end > start)
            doc = QJsonDocument::fromJson(body.mid(start, end - start + 1), &perr);
    }
    if (!doc.isObject()) {
        if (error)
            *error = QStringLiteral("bad envelope: %1").arg(perr.errorString());
        return QByteArray();
    }
    const QJsonObject obj = doc.object();
    const int envelopeCode = obj.value(QLatin1String("code")).toInt(-1);
    // 只有 401 才是"会话不可用"。其余非 200（风控、限流、维护页）必须保持
    // code != 401，否则会在服务端抖动时把用户登录态清掉。
    if (code)
        *code = (envelopeCode == 401) ? 401 : 0;
    if (envelopeCode != 200) {
        if (error)
            *error = QStringLiteral("code %1").arg(envelopeCode);
        return QByteArray();
    }
    const QString data = obj.value(QLatin1String("data")).toString();
    if (data.isEmpty()) {
        if (error)
            *error = QStringLiteral("empty data");
        return QByteArray();
    }
    const QByteArray plain = JmCrypto::DecodeRespData(data.toLatin1(), ts);
    if (plain.isEmpty()) {
        if (error)
            *error = QStringLiteral("decrypt failed");
        return QByteArray();
    }
    return StripBom(plain);
}

void JmApi::FetchSetting()
{
    Enqueue([this] {
        Request(QStringLiteral("/setting"), {}, [this](const NetResult &r, const QString &ts) {
            QString err;
            const QByteArray plain = Unwrap(r, ts, &err);
            if (plain.isEmpty()) {
                emit SettingReady(false, QString(), err);
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(plain).object();
            const QString ver = JStr(o, "jm3_version");
            // 只跟进「比内置更新」的版本（Python 2.7.15 的
            // FLAG_USE_VERSION_NEWER_IF_BEHIND）。/setting 的 jm3_version
            // 实测可能是 "1" 这种非语义化值：无条件覆盖会让 tokenparam
            // 第二段从 "2.1.15" 退化成 "1"，请求被服务端判版本不合规。
            if (!ver.isEmpty() && CompareVersions(ver, appVersion_) > 0) {
                emit Log(QStringLiteral("setting: app version %1 -> %2")
                             .arg(appVersion_, ver));
                appVersion_ = ver;
            } else if (!ver.isEmpty()) {
                emit Log(QStringLiteral("setting: keep built-in %1 (jm3_version=%2)")
                             .arg(appVersion_, ver));
            }
            emit Log(QStringLiteral("setting ok, appVersion=%1").arg(appVersion_));
            emit SettingReady(true, appVersion_, QString());
        });
    }, QStringLiteral("/setting"));
}

void JmApi::Search(const QString &keyword, int page, const QString &orderBy, int token,
                   const QString &searchType, const QString &year, const QString &month)
{
    Enqueue([this, keyword, page, orderBy, token, searchType, year, month] {
        QVector<QPair<QString, QString>> q = {
            {QStringLiteral("main_tag"), QStringLiteral("0")},
            {QStringLiteral("search_query"), keyword},
            {QStringLiteral("page"), QString::number(page)},
            {QStringLiteral("o"), orderBy},
            {QStringLiteral("t"), QStringLiteral("a")},
        };
        // 高级筛选：与 Python GetSearchReq2 一致——只有非空才带参数。
        if (!searchType.isEmpty())
            q.append({QStringLiteral("search_type"), searchType});
        if (!year.isEmpty())
            q.append({QStringLiteral("y"), year});
        if (!month.isEmpty())
            q.append({QStringLiteral("m"), month});
        Request(QStringLiteral("/search"), q, [this, keyword, page, token](const NetResult &r, const QString &ts) {
            QString err;
            const QByteArray plain = Unwrap(r, ts, &err);
            if (plain.isEmpty()) {
                emit SearchReady(false, {}, 0, page, err, token);
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(plain).object();
            QVector<JmComicItem> items;
            for (const QJsonValue &v : o.value(QLatin1String("content")).toArray())
                items.append(JItem(v.toObject()));
            const int total = o.value(QLatin1String("total")).toInt();
            emit Log(QStringLiteral("search '%1' page=%2 hits=%3 total=%4")
                         .arg(keyword).arg(page).arg(items.size()).arg(total));
            emit SearchReady(true, items, total, page, QString(), token);
        });
    }, QStringLiteral("/search"));
}

void JmApi::FetchPromote(int page)
{
    Enqueue([this, page] {
        const QVector<QPair<QString, QString>> q = {
            {QStringLiteral("page"), QString::number(page)},
            {QStringLiteral("lang"), QStringLiteral("cn")},
        };
        // 返回体是加密后的 JSON 数组：每个元素是一个首页区块
        // （title / type / slug / filter_val / content[]），见 Python ParseIndex2。
        Request(QStringLiteral("/promote/"), q, [this](const NetResult &r, const QString &ts) {
            QString err;
            const QByteArray plain = Unwrap(r, ts, &err);
            if (plain.isEmpty()) {
                emit PromoteReady(false, {}, err);
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(plain);
            if (!doc.isArray()) {
                emit PromoteReady(false, {}, QStringLiteral("promote: not an array"));
                return;
            }
            QVector<JmHomeBlock> blocks;
            for (const QJsonValue &v : doc.array()) {
                const QJsonObject o = v.toObject();
                JmHomeBlock b;
                b.id = JStr(o, "id");
                b.title = JStr(o, "title");
                b.type = JStr(o, "type");
                b.slug = JStr(o, "slug");
                b.filterVal = JStr(o, "filter_val");
                for (const QJsonValue &bv : o.value(QLatin1String("content")).toArray())
                    b.items.append(JItem(bv.toObject()));
                if (!b.title.isEmpty() && !b.items.isEmpty())
                    blocks.append(b);
            }
            emit Log(QStringLiteral("promote ok, blocks=%1").arg(blocks.size()));
            emit PromoteReady(true, blocks, QString());
        }, false, QByteArray(), QString(), 2 * 1024 * 1024);
    }, QStringLiteral("/promote/"));
}

void JmApi::FetchLatestPage(int page)
{
    Enqueue([this, page] {
        const QVector<QPair<QString, QString>> q = {
            {QStringLiteral("page"), QString::number(page)},
            {QStringLiteral("lang"), QStringLiteral("cn")},
        };
        // 首屏 /latest 偶发返回 200 + 空数组（桌面与真机都见过）：首页"最新上传"
        // 整块空掉比多花一次请求糟糕得多，这里换域名重试一次。
        auto retryLeft = std::make_shared<int>(1);
        Request(QStringLiteral("/latest/"), q, [this, page, q, retryLeft](const NetResult &r,
                                                                        const QString &ts) {
            QString err;
            const QByteArray plain = Unwrap(r, ts, &err);
            if (plain.isEmpty()) {
                emit LatestReady(false, {}, page, err);
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(plain);
            if (!doc.isArray()) {
                emit LatestReady(false, {}, page, QStringLiteral("latest: not an array"));
                return;
            }
            QVector<JmComicItem> items;
            for (const QJsonValue &v : doc.array())
                items.append(JItem(v.toObject()));
            if (page == 0 && items.isEmpty() && *retryLeft > 0) {
                --*retryLeft;
                const QString before = Domain();
                RotateDomain(QStringLiteral("latest empty"));
                if (Domain() != before) {
                    emit Log(QStringLiteral("latest empty on %1, retry on %2")
                                 .arg(before, Domain()));
                    FetchLatestPage(page);
                    return;
                }
            }
            if (page == 0) {
                QStringList ids;
                for (int i = 0; i < qMin(8, items.size()); ++i)
                    ids << items.at(i).id;
                emit Log(QStringLiteral("latest ids: %1").arg(ids.join(QLatin1Char(','))));
            }
            emit Log(QStringLiteral("latest ok, page=%1 items=%2").arg(page).arg(items.size()));
            emit LatestReady(true, items, page, QString());
        }, false, QByteArray(), QString(), 2 * 1024 * 1024);
    }, QStringLiteral("/latest/"));
}

JmAlbum JmApi::ParseAlbumPayload(const QByteArray &plain, const QString &albumId,
                                 const QString &imageDomain)
{
    const QJsonObject o = QJsonDocument::fromJson(plain).object();
    JmAlbum album;
    album.id = JStr(o, "id");
    // 响应没给 id 时用请求参数回填：详情页的"迟到响应"判定与单章节兜底都依赖它，
    // 空 id 会让这两条逻辑同时失效（表现为静默丢弃 / 章节列表为空）。
    if (album.id.isEmpty())
        album.id = albumId;
    album.name = JStr(o, "name");
    album.author = JAuthor(o);
    album.description = JStr(o, "description");
    album.tags = JStrList(o, "tags");
    album.totalPhotos = JInt(o, "total_photos");
    album.chapters = JSeries(o);
    // 详情页扩展信息（Python ToolUtil.ParseBookInfo2 的同名字段）
    album.likes = JInt(o, "likes");
    album.views = JInt(o, "total_views");
    album.commentTotal = JInt(o, "comment_total");
    album.price = JInt(o, "price");
    album.purchased = JBool(o, "purchased");
    album.favorite = JBool(o, "is_favorite");
    // Python 2.7.15 起 JmAlbumDetail 带 liked / series_id；series_id 同时用于
    // 「传入的是章节 ID」的重定向判定（0/空/自身 = 无需重定向）。
    album.liked = JBool(o, "liked");
    album.seriesId = JStr(o, "series_id");
    album.works = JStrList(o, "works");
    album.actors = JStrList(o, "actors");

    if (album.chapters.isEmpty() && !album.id.isEmpty()) {
        // 单章节作品：整本只有一张 photo，/album 的 series 是空数组
        // （实测 1471982：series=[]、total_photos=13、series_id="0"）。
        // 服务端把作品 id 本身当作 chapter id（/chapter?id=<作品id> 可正常取到页图），
        // 与 Python 版 ParseBookInfo2 的 else 分支同语义。不补这一条，界面只剩
        // "暂无章节"，用户没有任何入口可以读这本。
        JmChapter only;
        only.id = album.id;
        only.sort = QStringLiteral("1");
        album.chapters.append(only);
    }

    // 列表/详情都用同一套封面规格；详情接口不一定给 images，
    // 直接按 album id 拼，避免详情页顶部留空。
    if (!album.id.isEmpty())
        album.cover = QStringLiteral("https://%1/media/albums/%2_3x4.jpg")
                          .arg(imageDomain, album.id);
    const QStringList images = JStrList(o, "images");
    if (!images.isEmpty() && !album.id.isEmpty()) {
        const QString suffix = JmCrypto::SuffixOf(images.first());
        album.cover = QStringLiteral("https://%1/media/photos/%2/00001%3")
                          .arg(imageDomain, album.id,
                               suffix.isEmpty() ? QStringLiteral(".jpg") : suffix);
    }
    return album;
}

void JmApi::FetchAlbum(const QString &albumId, bool allowRedirect)
{
    const QString aid = NormalizeId(albumId);
    Enqueue([this, aid, allowRedirect] { FetchAlbumAttempt(aid, allowRedirect); });
}

void JmApi::FetchAlbumAttempt(const QString &albumId, bool allowRedirect)
{
    Request(QStringLiteral("/album"), {{QStringLiteral("id"), albumId}},
            [this, albumId, allowRedirect](const NetResult &r, const QString &ts) {
                QString err;
                const QByteArray plain = Unwrap(r, ts, &err);
                if (plain.isEmpty()) {
                    // 失败也带上 album id：外壳据此丢弃"切作品后才到"的错误，
                    // 否则会给当前作品弹一条别人的失败提示。
                    JmAlbum failed;
                    failed.id = albumId;
                    emit AlbumReady(false, failed, err);
                    return;
                }
                const JmAlbum album = ParseAlbumPayload(plain, albumId, ImageDomain());
                // 传入章节 ID 时自动重定向到父本子（Python 2.7.10 get_album_detail
                // 的 allow_redirect）。重定向后不再二次重定向，防环。
                const QString series = album.seriesId.trimmed();
                if (allowRedirect && AlbumNeedsRedirect(series, album.id)
                    && AlbumNeedsRedirect(series, albumId)) {
                    emit Log(QStringLiteral("album %1 is a chapter id, redirect -> %2")
                                 .arg(albumId, series));
                    FetchAlbumAttempt(series, false);
                    return;
                }
                emit Log(QStringLiteral("album %1 '%2' chapters=%3 first=%4 photos=%5")
                             .arg(album.id, album.name)
                             .arg(album.chapters.size())
                             .arg(album.chapters.isEmpty() ? QStringLiteral("-")
                                                           : album.chapters.first().id)
                             .arg(album.totalPhotos));
                emit AlbumReady(true, album, QString());
            });
}

JmChapterDetail JmApi::ParseChapterPayload(const QByteArray &plain, const QString &chapterId,
                                           const QString &imageDomain)
{
    const QJsonObject o = QJsonDocument::fromJson(plain).object();
    JmChapterDetail ch;
    ch.id = JStr(o, "id");
    if (ch.id.isEmpty())
        ch.id = chapterId;
    ch.name = JStr(o, "name");
    ch.siblings = JSeries(o);

    // 页图 URL 必须按服务端给的真实文件名拼，不能假设 00001..0000N 连续。
    // 实测 313833：images 有 27 项，末项是 00028.webp（00027 被下架，编号有洞）。
    // 旧实现按序号生成，第 27 页请求 00027.webp → 502，真正的 00028 永远拿不到。
    const QStringList names = JImageNames(o);
    const QString photoId = ch.id.isEmpty() ? chapterId : ch.id;
    for (const QString &name : names)
        ch.images << QStringLiteral("https://%1/media/photos/%2/%3").arg(imageDomain, photoId, name);
    return ch;
}

void JmApi::FetchChapter(const QString &chapterId)
{
    const QString cid = NormalizeId(chapterId);
    Enqueue([this, cid] { FetchChapterAttempt(cid, 1); });
}

void JmApi::FetchChapterAttempt(const QString &chapterId, int emptyRetries)
{
    Request(QStringLiteral("/chapter"), {{QStringLiteral("id"), chapterId}},
            [this, chapterId, emptyRetries](const NetResult &r, const QString &ts) {
                QString err;
                const QByteArray plain = Unwrap(r, ts, &err);
                if (plain.isEmpty()) {
                    // 失败也带 chapter id：PageLoader 靠它丢弃"切章后才到"的旧错误，
                    // 否则旧章的失败会把正在加载的新章直接判死。
                    JmChapterDetail failed;
                    failed.id = chapterId;
                    emit ChapterReady(false, failed, err);
                    return;
                }
                JmChapterDetail ch = ParseChapterPayload(plain, chapterId, ImageDomain());
                if (ch.images.isEmpty()) {
                    // 上游 2.7.13：name 存在但 images 为空时自动切 API 域名重试
                    // （偶发空列表是边缘节点的脏响应，不是"本章真的没页"）。
                    if (emptyRetries > 0) {
                        const QString before = Domain();
                        RotateDomain(QStringLiteral("chapter empty images"));
                        if (Domain() != before) {
                            emit Log(QStringLiteral("chapter %1 empty on %2, retry on %3")
                                         .arg(chapterId, before, Domain()));
                            FetchChapterAttempt(chapterId, emptyRetries - 1);
                            return;
                        }
                    }
                    // 换过域名仍为空：是有效响应的"无内容"形态（下架/需购买），
                    // 必须显式失败，不能当成 0 页成功往上抛。
                    emit Log(QStringLiteral("chapter %1 has no images (siblings=%2)")
                                 .arg(ch.id)
                                 .arg(ch.siblings.size()));
                    emit ChapterReady(false, ch, QStringLiteral("该章节没有可读页面"));
                    return;
                }
                emit Log(QStringLiteral("chapter %1 pages=%2 siblings=%3")
                             .arg(ch.id)
                             .arg(ch.images.size())
                             .arg(ch.siblings.size()));

                // 接着取 scramble_id：拿不到就按 220980 兜底（jmcomic 的默认行为），
                // 但必须把"兜底"写进日志，否则图错位时无从判断。
                Request(QStringLiteral("/chapter_view_template"),
                        {{QStringLiteral("id"), ch.id},
                         {QStringLiteral("mode"), QStringLiteral("vertical")},
                         {QStringLiteral("page"), QStringLiteral("0")},
                         {QStringLiteral("app_img_shunt"), QStringLiteral("1")},
                         {QStringLiteral("express"), QStringLiteral("off")},
                         {QStringLiteral("v"), Ts()}},
                        [this, ch](const NetResult &r2, const QString &) mutable {
                            QString scramble = QStringLiteral("220980");
                            const QString text = QString::fromUtf8(r2.body);
                            const QRegularExpression re(
                                QStringLiteral("var\\s+scramble_id\\s*=\\s*(\\d+)"));
                            const auto m = re.match(text);
                            if (m.hasMatch()) {
                                scramble = m.captured(1);
                            } else {
                                emit Log(QStringLiteral("scramble missing for %1 (%2); fallback 220980")
                                             .arg(ch.id,
                                                  r2.ok ? QStringLiteral("no match")
                                                        : r2.errorCode));
                            }
                            ch.scrambleId = scramble;
                            emit ChapterReady(true, ch, QString());
                        },
                        false, QByteArray(), QString::fromLatin1(JmCrypto::kTokenSecretView));
            });
}

JmUserInfo JmApi::ParseLoginPayload(const QByteArray &plain)
{
    JmUserInfo u;
    const QJsonObject o = QJsonDocument::fromJson(plain).object();
    if (o.isEmpty())
        return u;
    u.uid = JInt64(o, "uid");
    u.name = JStr(o, "username");
    u.levelName = JStr(o, "level_name");
    u.level = JInt(o, "level");
    u.coins = JInt(o, "coin");
    u.favorites = JInt(o, "album_favorites");
    u.favoritesMax = JInt(o, "album_favorites_max");
    u.exp = JInt(o, "exp");
    u.nextExp = JInt(o, "nextLevelExp");
    // "有资料"的判据：至少拿到 uid 或 username。只拿到 s（会话票据）时视为
    // 服务端没给账号字段，UI 保留缓存值而不是把 0 当真实值写进侧栏。
    u.hasProfile = u.uid > 0 || !u.name.isEmpty();
    return u;
}

void JmApi::Login(const QString &username, const QString &password)
{
    // 用户名首尾空格几乎一定是误输入，而服务端会把它当成"账号不存在"回 401。
    const QString loginUser = username.trimmed();
    EnqueueFront([this, loginUser, password] {
        QUrlQuery form;
        form.addQueryItem(QStringLiteral("username"), loginUser);
        form.addQueryItem(QStringLiteral("password"), password);
        const QByteArray body = form.toString(QUrl::FullyEncoded).toLatin1();
        Request(QStringLiteral("/login"), {}, [this, loginUser](const NetResult &r, const QString &ts) {
            QString err;
            const QByteArray plain = Unwrap(r, ts, &err);
            if (plain.isEmpty()) {
                emit LoginReady(false, JmUserInfo(), err);
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(plain).object();
            JmUserInfo user = ParseLoginPayload(plain);
            if (user.name.isEmpty())
                user.name = loginUser;
            avs_ = JStr(o, "s").toLatin1();
            userName_ = user.name;
            // uid 是 /daily 与 /daily_chk 的必填参数（Python: user.uid）
            uid_ = user.uid;
            emit Log(QStringLiteral("login ok user=%1 uid=%2 avs=%3 level=%4 coin=%5 fav=%6/%7")
                         .arg(user.name)
                         .arg(uid_)
                         .arg(avs_.isEmpty() ? QStringLiteral("no") : QStringLiteral("yes"))
                         .arg(user.level)
                         .arg(user.coins)
                         .arg(user.favorites)
                         .arg(user.favoritesMax));
            emit LoginReady(true, user, QString());
        }, true, body, QString::fromLatin1(JmCrypto::kTokenSecretLogin), 512 * 1024, false);
    });
}

void JmApi::FetchDailySign()
{
    if (avs_.isEmpty() || uid_ == 0) {
        emit DailyReady(false, false, 0, QString(),
                        QStringLiteral("未登录或缺少用户 id"));
        emit DailyDetailReady(false, 0, 0, 0, QMap<int, bool>(),
                              QStringLiteral("未登录或缺少用户 id"));
        return;
    }
    Enqueue([this] {
        Request(QStringLiteral("/daily"),
                {{QStringLiteral("user_id"), QString::number(uid_)}},
                [this](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit Log(QStringLiteral("daily fail: %1").arg(err));
                        emit DailyReady(false, false, 0, QString(), err);
                        emit DailyDetailReady(false, 0, 0, 0, QMap<int, bool>(), err);
                        return;
                    }
                    const QJsonObject o = QJsonDocument::fromJson(plain).object();
                    dailyId_ = o.value(QLatin1String("daily_id")).toInt();
                    // 补签额度（Python GetSignDailyBack：makeup_limit / makeup_used）
                    makeupLimit_ = JInt(o, "makeup_limit");
                    makeupUsed_ = JInt(o, "makeup_used");
                    const int today = QDate::currentDate().day();
                    bool signedNow = false;
                    signRecord_.clear();
                    // record 是"周 -> [ {date, signed} ]"的二维数组（见 Python GetSignDailyBack）
                    for (const QJsonValue &week : o.value(QLatin1String("record")).toArray()) {
                        for (const QJsonValue &item : week.toArray()) {
                            const QJsonObject rec = item.toObject();
                            const QJsonValue dv = rec.value(QLatin1String("date"));
                            const int day = dv.isString() ? dv.toString().toInt() : dv.toInt();
                            if (day <= 0)
                                continue;
                            const bool signedDay = JBool(rec, "signed");
                            signRecord_.insert(day, signedDay);
                            if (day == today)
                                signedNow = signedDay;
                        }
                    }
                    signedToday_ = signedNow;
                    emit Log(QStringLiteral("daily ok id=%1 signed=%2 makeup=%3/%4")
                                 .arg(dailyId_)
                                 .arg(int(signedNow))
                                 .arg(makeupUsed_)
                                 .arg(makeupLimit_));
                    emit DailyReady(true, signedNow, dailyId_, QString(), QString());
                    emit DailyDetailReady(true, dailyId_, makeupLimit_, makeupUsed_, signRecord_,
                                          QString());
                    if (pendingSign_) {
                        pendingSign_ = false;
                        if (!signedNow)
                            SignDaily();
                    }
                });
    });
}

void JmApi::SignDaily()
{    if (avs_.isEmpty() || uid_ == 0) {
        emit SignReady(false, QString(), QStringLiteral("未登录或缺少用户 id"));
        return;
    }
    if (signedToday_) {
        // 重复打卡不是错误（Python 2.7.15 的 CODE_ALREADY_CHECKED_IN）。
        emit SignReady(true, QStringLiteral("今天已经签到"), QString());
        return;
    }
    if (dailyId_ == 0) {
        // 还没取到签到活动 id：先拉 /daily，回来再自动补发（不丢用户的点击）
        pendingSign_ = true;
        FetchDailySign();
        return;
    }
    EnqueueFront([this] {
        QUrlQuery form;
        form.addQueryItem(QStringLiteral("user_id"), QString::number(uid_));
        form.addQueryItem(QStringLiteral("daily_id"), QString::number(dailyId_));
        Request(QStringLiteral("/daily_chk"), {},
                [this](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        if (err == QLatin1String("empty data")) {
                            signedToday_ = true;
                            emit SignReady(true, QStringLiteral("打卡成功"), QString());
                            return;
                        }
                        emit Log(QStringLiteral("sign fail: %1").arg(err));
                        emit SignReady(false, QString(), err);
                        return;
                    }
                    const QJsonObject o = QJsonDocument::fromJson(plain).object();
                    const QString msg = JStr(o, "msg");
                    const QString status = JStr(o, "status");
                    // 简体/繁体/「已完成」等重复打卡文案都算「今天已签到」，
                    // 不能当失败（Python DAILY_ALREADY_CHECKED_IN_KEYWORDS）。
                    if (IsAlreadySignedMsg(msg)) {
                        signedToday_ = true;
                        emit Log(QStringLiteral("sign already done msg=%1").arg(msg));
                        emit SignReady(true, msg, QString());
                        return;
                    }
                    // 成功判据与 Python daily_checkin 一致：Jcoin / EXP / status=ok / 成功。
                    if (msg.contains(QLatin1String("Jcoin")) || msg.contains(QLatin1String("EXP"))
                        || msg.contains(QStringLiteral("成功"))
                        || status == QLatin1String("ok") || msg.isEmpty()) {
                        signedToday_ = true;
                        emit Log(QStringLiteral("sign ok msg=%1").arg(msg));
                        emit SignReady(true, msg.isEmpty() ? QStringLiteral("打卡成功") : msg,
                                       QString());
                        return;
                    }
                    emit Log(QStringLiteral("sign fail msg=%1").arg(msg));
                    emit SignReady(false, msg, msg);
                },
                // /daily_chk 是非幂等写操作：超时重发可能重复打卡（P0）。
                true, form.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true,
                0);
    });
}

int JmApi::PickMakeupDay(const QMap<int, bool> &record, int today)
{
    // 与 Python ReSign 同语义：按日期升序挑最早一个「未签且不晚于今天」的日子
    int best = 0;
    for (auto it = record.constBegin(); it != record.constEnd(); ++it) {
        const int day = it.key();
        if (day <= 0 || day > today || it.value())
            continue;
        if (best == 0 || day < best)
            best = day;
    }
    return best;
}

QString JmApi::MakeupDate(int year, int month, int day)
{
    return QStringLiteral("%1-%2-%3")
        .arg(year, 4, 10, QLatin1Char('0'))
        .arg(month, 2, 10, QLatin1Char('0'))
        .arg(day, 2, 10, QLatin1Char('0'));
}

void JmApi::SignDailyAgain(const QString &date)
{
    if (avs_.isEmpty() || uid_ == 0) {
        emit SignAgainReady(false, QString(), QStringLiteral("未登录或缺少用户 id"));
        return;
    }
    if (date.trimmed().isEmpty()) {
        emit SignAgainReady(false, QString(), QStringLiteral("补签日期为空"));
        return;
    }
    if (dailyId_ == 0) {
        emit SignAgainReady(false, QString(), QStringLiteral("还没有签到信息，请先刷新"));
        return;
    }
    if (makeupLimit_ > 0 && makeupUsed_ >= makeupLimit_) {
        emit SignAgainReady(false, QStringLiteral("本月补签次数已用完（%1/%2）")
                                            .arg(makeupUsed_).arg(makeupLimit_),
                            QString());
        return;
    }
    EnqueueFront([this, date] {
        QUrlQuery form;
        form.addQueryItem(QStringLiteral("user_id"), QString::number(uid_));
        form.addQueryItem(QStringLiteral("daily_id"), QString::number(dailyId_));
        form.addQueryItem(QStringLiteral("date"), date);
        Request(QStringLiteral("/daily_chk"), {},
                [this](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        if (err == QLatin1String("empty data")) {
                            ++makeupUsed_;
                            emit SignAgainReady(true, QStringLiteral("补签成功"), QString());
                            return;
                        }
                        emit Log(QStringLiteral("resign fail: %1").arg(err));
                        emit SignAgainReady(false, QString(), err);
                        return;
                    }
                    const QJsonObject o = QJsonDocument::fromJson(plain).object();
                    const QString msg = JStr(o, "msg");
                    ++makeupUsed_;
                    emit Log(QStringLiteral("resign ok msg=%1").arg(msg));
                    emit SignAgainReady(true, msg.isEmpty() ? QStringLiteral("补签成功") : msg,
                                        QString());
                },
                true, form.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true,
                0);
    });
}

void JmApi::BuyAlbum(const QString &albumId)
{
    const QString aid = NormalizeId(albumId);
    if (aid.isEmpty()) {
        emit BuyReady(false, QString(), QStringLiteral("作品 id 为空"));
        return;
    }
    if (avs_.isEmpty()) {
        emit BuyReady(false, QString(), QStringLiteral("未登录"));
        return;
    }
    EnqueueFront([this, aid] {
        QUrlQuery form;
        form.addQueryItem(QStringLiteral("id"), aid);
        Request(QStringLiteral("/coin_buy_comics"), {},
                [this](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit Log(QStringLiteral("buy fail: %1").arg(err));
                        emit BuyReady(false, QString(), err);
                        return;
                    }
                    const QJsonObject o = QJsonDocument::fromJson(plain).object();
                    const QString msg = JStr(o, "msg");
                    emit Log(QStringLiteral("buy ok msg=%1").arg(msg));
                    emit BuyReady(true, msg.isEmpty() ? QStringLiteral("购买成功") : msg,
                                  QString());
                },
                // 购买不可重试：重复扣币比"让用户再点一次"糟得多（P0）。
                true, form.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true,
                0);
    });
}

void JmApi::FavoriteFolder(int page, const QString &folderId)
{
    // 归一化：空串 = 「全部」（Python GetFavoritesReq2 的 folder_id 默认 "0"）
    const QString fid = folderId.isEmpty() ? QStringLiteral("0") : folderId;
    if (avs_.isEmpty()) {
        // 没有会话就别发请求：/favorite 匿名必然 401，白等一次超时还把
        // "未登录"和"网络失败"混成同一个错误。
        emit FavoriteReady(false, {}, 0, QStringLiteral("未登录"));
        emit FavoriteFolderListReady(false, {}, 0, fid, {}, QStringLiteral("未登录"));
        return;
    }
    Enqueue([this, page, fid] {
        Request(QStringLiteral("/favorite"),
                {{QStringLiteral("page"), QString::number(page)},
                 {QStringLiteral("o"), QStringLiteral("mr")},
                 {QStringLiteral("folder_id"), fid}},
                [this, page, fid](const NetResult &r, const QString &ts) {
                    HandleFavoriteFolderResponse(page, fid, r, ts);
                });
    });
}

void JmApi::HandleFavoriteFolderResponse(int page, const QString &fid, const NetResult &r,
                                         const QString &ts)
{
    // 真实 /favorite 响应处理：Unwrap（含 HTTP/信封 401 识别）→ 解析 → 发信号。
    // 线上回调与 DeliverFavoriteResponseForTest 共用，测试不会再绕开 Unwrap。
    QString err;
    int code = -1;
    const QByteArray plain = Unwrap(r, ts, &err, &code);
    if (plain.isEmpty()) {
        if (code == 401) {
            // AVS 已失效：清掉本地会话，别让侧栏继续显示上一个账号
            avs_.clear();
            uid_ = 0;
            emit Log(QStringLiteral("favorite auth expired (code 401)"));
            emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
        }
        emit FavoriteReady(false, {}, 0, err);
        emit FavoriteFolderListReady(false, {}, 0, fid, {}, err);
        return;
    }
    const QJsonObject o = QJsonDocument::fromJson(plain).object();
    QVector<JmComicItem> items;
    for (const QJsonValue &v : o.value(QLatin1String("list")).toArray())
        items.append(JItem(v.toObject()));
    const int total = o.value(QLatin1String("total")).toInt();
    const QVector<JmFavoriteFolder> folders = ParseFavoriteFoldersPayload(plain);
    emit Log(QStringLiteral("favorite page=%1 folder=%2 items=%3 total=%4 folders=%5")
                 .arg(page).arg(fid).arg(items.size()).arg(total).arg(folders.size()));
    emit FavoriteReady(true, items, total, QString());
    emit FavoriteFolderListReady(true, items, total, fid, folders, QString());
}

void JmApi::DeliverFavoriteResponseForTest(int httpStatus, const QByteArray &body, const QString &ts)
{
    NetResult r;
    r.ok = true;                        // 拿到响应（401/4xx 同样算"拿到响应"）
    r.httpError = httpStatus >= 400;
    r.httpStatus = httpStatus;
    r.body = body;
    r.bodyLen = body.size();
    HandleFavoriteFolderResponse(1, QStringLiteral("0"), r, ts);
}

QVector<JmFavoriteFolder> JmApi::ParseFavoriteFoldersPayload(const QByteArray &plain)
{
    QVector<JmFavoriteFolder> out;
    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (!doc.isObject())
        return out;
    // Python ToolUtil.ParseFavoritesReq2：for v in raw["folder_list"]: {name: FID}
    const QJsonArray arr = doc.object().value(QLatin1String("folder_list")).toArray();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        JmFavoriteFolder f;
        f.id = JStr(o, "FID");
        f.name = JStr(o, "name");
        // 没有 FID 的条目无法用于移动/删除，直接丢（不能让界面出现一个点了没反应的收藏夹）
        if (f.id.isEmpty())
            continue;
        out.append(f);
    }
    return out;
}

void JmApi::FavoriteFolderOp(const QString &type, const QVector<QPair<QString, QString>> &form,
                              int retries)
{
    if (avs_.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("未登录"));
        return;
    }
    // 用户正在等结果：与发评论一样插队，别排在首页拉取后面。
    EnqueueFront([this, type, form, retries] {
        QUrlQuery q;
        for (const auto &kv : form)
            q.addQueryItem(kv.first, kv.second);
        q.addQueryItem(QStringLiteral("type"), type);
        Request(QStringLiteral("/favorite_folder"), {},
                [this, type](const NetResult &r, const QString &ts) {
                    QString err;
                    int code = -1;
                    const QByteArray plain = Unwrap(r, ts, &err, &code);
                    if (plain.isEmpty()) {
                        if (code == 401) {
                            avs_.clear();
                            uid_ = 0;
                            emit Log(QStringLiteral("favorite_folder auth expired (code 401)"));
                            emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                        }
                        emit FavoriteFolderOpReady(false, QString(), err);
                        return;
                    }
                    // Python ParseMsgReq2：status=="ok" 才算成功，否则把 msg 当错误文案
                    const QJsonObject o = QJsonDocument::fromJson(plain).object();
                    const QString status = o.value(QLatin1String("status")).toString();
                    const QString msg = o.value(QLatin1String("msg")).toString();
                    const QString errMsg = o.value(QLatin1String("errorMsg")).toString();
                    emit Log(QStringLiteral("favorite_folder type=%1 status=%2 msg=%3")
                                 .arg(type, status, msg));
                    if (status == QLatin1String("ok")) {
                        emit FavoriteFolderOpReady(true, msg, QString());
                        return;
                    }
                    QString e = errMsg;
                    if (e.isEmpty())
                        e = msg.isEmpty() ? QStringLiteral("服务端未返回结果") : msg;
                    emit FavoriteFolderOpReady(false, msg, e);
                },
                true, q.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true,
                retries);
    });
}

void JmApi::FavoriteFolderAdd(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("收藏夹名称不能为空"));
        return;
    }
    // 新建收藏夹不可重试：超时重发会在服务端多建一个同名夹（Python 2.7.15
    // 对 create_favorite_folder 显式传 retry_times=0）。
    FavoriteFolderOp(QStringLiteral("add"), {{QStringLiteral("folder_name"), n}}, 0);
}

void JmApi::FavoriteFolderDelete(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    if (fid.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("缺少收藏夹 ID"));
        return;
    }
    FavoriteFolderOp(QStringLiteral("del"), {{QStringLiteral("folder_id"), fid}});
}

void JmApi::FavoriteFolderMove(const QString &albumId, const QString &folderId)
{
    const QString aid = NormalizeId(albumId);
    if (aid.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("缺少作品 ID"));
        return;
    }
    // folder_id 允许为空串：Python FavoriteFoldView 里「全部」那一行的 fid 就是空串，
    // 移回「全部」时照样发 folder_id=（ToolUtil.DictToUrl 对空值不跳过）。
    FavoriteFolderOp(QStringLiteral("move"),
                     {{QStringLiteral("folder_id"), folderId.trimmed()},
                      {QStringLiteral("aid"), aid}});
}

void JmApi::FavoriteFolderRename(const QString &folderId, const QString &name)
{
    const QString fid = folderId.trimmed();
    const QString n = name.trimmed();
    if (fid.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("缺少收藏夹 ID"));
        return;
    }
    if (n.isEmpty()) {
        emit FavoriteFolderOpReady(false, QString(), QStringLiteral("收藏夹名称不能为空"));
        return;
    }
    // Python 2.7.15 rename_favorite_folder：type=edit + folder_id + folder_name。
    // 重命名到同一个名字是幂等的，保留默认重试（与上游一致）。
    FavoriteFolderOp(QStringLiteral("edit"),
                     {{QStringLiteral("folder_id"), fid},
                      {QStringLiteral("folder_name"), n}});
}

void JmApi::PostFavoriteToggle(const QString &aid, const QString &expectedType, bool rollback,
                               const ToggleDone &done)
{
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("aid"), aid);
    Request(QStringLiteral("/favorite"), {},
            [this, aid, expectedType, rollback, done](const NetResult &r, const QString &ts) {
                QString err;
                int code = -1;
                const QByteArray plain = Unwrap(r, ts, &err, &code);
                if (plain.isEmpty()) {
                    if (code == 401) {
                        avs_.clear();
                        uid_ = 0;
                        emit Log(QStringLiteral("favorite toggle auth expired (code 401)"));
                        emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                    }
                    done(false, QString(), err);
                    return;
                }
                // 移动端 POST /favorite 是 Toggle：响应 data 为
                // {"status":"ok","msg":"...","type":"add"|"remove"}。
                const QJsonObject o = QJsonDocument::fromJson(plain).object();
                const QString status = JStr(o, "status");
                const QString msg = JStr(o, "msg");
                const QString type = JStr(o, "type");
                emit Log(QStringLiteral("favorite toggle %1 status=%2 type=%3 msg=%4")
                             .arg(aid, status, type, msg));
                if (!status.isEmpty() && status != QLatin1String("ok")) {
                    done(false, msg,
                         msg.isEmpty() ? QStringLiteral("服务端未返回成功") : msg);
                    return;
                }
                // 没给 expectedType / type（老服务端）时按成功处理，保持兼容。
                if (expectedType.isEmpty() || type.isEmpty() || type == expectedType) {
                    done(true, msg, QString());
                    return;
                }
                // 状态不匹配：服务端已经翻转了收藏状态。按 2.7.15 的
                // rollback_when_mismatch 再发一次把它还原，避免"点收藏反而取消"。
                if (!rollback || (type != QLatin1String("add") && type != QLatin1String("remove"))) {
                    done(false, msg,
                         QStringLiteral("收藏状态与预期不一致（期望 %1，实际 %2）")
                             .arg(expectedType, type));
                    return;
                }
                const QString want = (type == QLatin1String("add")) ? QStringLiteral("remove")
                                                                   : QStringLiteral("add");
                emit Log(QStringLiteral("favorite mismatch (want %1, got %2), rollback -> %3")
                             .arg(expectedType, type, want));
                PostFavoriteToggle(
                    aid, want, false,
                    [done, expectedType, type, msg](bool ok, const QString &msg2,
                                                    const QString &err2) {
                        Q_UNUSED(msg2);
                        if (!ok) {
                            done(false, msg,
                                 QStringLiteral("收藏状态与预期不一致（期望 %1，实际 %2），"
                                                "自动回滚失败：%3")
                                     .arg(expectedType, type, err2));
                            return;
                        }
                        done(false, msg,
                             QStringLiteral("收藏状态与预期不一致（期望 %1，实际 %2），已自动回滚")
                                 .arg(expectedType, type));
                    });
            },
            // 收藏 toggle 不可重试：重发会把状态二次翻转（P0）。
            true, form.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true, 0);
}

void JmApi::FavoriteAdd(const QString &albumId, const QString &folderId,
                        const QString &expectedType, bool rollbackWhenMismatch)
{
    const QString aid = NormalizeId(albumId);
    if (aid.isEmpty()) {
        emit FavoriteAddReady(false, albumId, QStringLiteral("作品 id 为空"));
        return;
    }
    if (avs_.isEmpty()) {
        emit FavoriteAddReady(false, albumId, QStringLiteral("未登录"));
        return;
    }
    const QString fid = folderId.trimmed();
    const QString expected = expectedType.trimmed();
    // 用户正在等结果：插队（与登录/收藏夹写操作一致）。
    EnqueueFront([this, albumId, aid, fid, expected, rollbackWhenMismatch] {
        PostFavoriteToggle(
            aid, expected, rollbackWhenMismatch,
            [this, albumId, aid, fid](bool ok, const QString &msg, const QString &err) {
                if (!ok) {
                    emit FavoriteAddReady(false, albumId, err.isEmpty() ? msg : err);
                    return;
                }
                if (fid.isEmpty() || fid == QLatin1String("0")) {
                    emit FavoriteAddReady(true, albumId, QString());
                    return;
                }
                // 第二步：移入指定收藏夹（Python add_favorite_album 的 folder_id 分支）。
                // 目标 FID 必须是已存在的真实收藏夹；失败时作品仍在默认收藏里。
                QUrlQuery q;
                q.addQueryItem(QStringLiteral("folder_id"), fid);
                q.addQueryItem(QStringLiteral("aid"), aid);
                q.addQueryItem(QStringLiteral("type"), QStringLiteral("move"));
                Request(QStringLiteral("/favorite_folder"), {},
                        [this, albumId](const NetResult &r, const QString &ts) {
                            QString e;
                            int code = -1;
                            const QByteArray plain = Unwrap(r, ts, &e, &code);
                            if (plain.isEmpty()) {
                                if (code == 401) {
                                    avs_.clear();
                                    uid_ = 0;
                                    emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                                }
                                emit FavoriteAddReady(
                                    false, albumId,
                                    QStringLiteral("已加入收藏，但移入收藏夹失败：%1").arg(e));
                                return;
                            }
                            const QJsonObject o = QJsonDocument::fromJson(plain).object();
                            if (JStr(o, "status") == QLatin1String("ok")) {
                                emit FavoriteAddReady(true, albumId, QString());
                                return;
                            }
                            QString em = JStr(o, "errorMsg");
                            if (em.isEmpty())
                                em = JStr(o, "msg");
                            emit FavoriteAddReady(
                                false, albumId,
                                QStringLiteral("已加入收藏，但移入收藏夹失败：%1")
                                    .arg(em.isEmpty() ? QStringLiteral("服务端未返回结果") : em));
                        },
                        true, q.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024,
                        true, 0);
            });
    });
}

// ---------------------------------------------------------------- 云端记录 / 我的评论
namespace {

JmComment JCommentItem(const QJsonObject &o)
{
    JmComment c;
    c.id = JStr(o, "CID");
    c.uid = JInt64(o, "UID");
    c.user = JStr(o, "username");
    const QJsonObject exp = o.value(QLatin1String("expinfo")).toObject();
    c.levelName = JStr(exp, "level_name");
    c.level = JInt(exp, "level");
    c.content = JStr(o, "content");
    c.likes = JInt(o, "likes");
    c.addTime = JInt64(o, "addtime");
    c.albumId = JStr(o, "AID");
    c.albumName = JStr(o, "name");
    // replys：Python ParseBookComment 逐条构造 CommentInfo 挂到 subComments。
    // 这里只取展示需要的字段（不复制 albumId/albumName——Python 版在循环里把
    // 子评论的 name/AID 写回了父评论，那是它的 bug，不照搬）。
    for (const QJsonValue &rv : o.value(QLatin1String("replys")).toArray()) {
        const QJsonObject r = rv.toObject();
        JmCommentReply sub;
        sub.id = JStr(r, "CID");
        sub.uid = JInt64(r, "UID");
        sub.user = JStr(r, "username");
        const QJsonObject rexp = r.value(QLatin1String("expinfo")).toObject();
        sub.levelName = JStr(rexp, "level_name");
        sub.level = JInt(rexp, "level");
        sub.content = JStr(r, "content");
        sub.likes = JInt(r, "likes");
        sub.addTime = JInt64(r, "addtime");
        c.replies.append(sub);
    }
    return c;
}

}  // namespace

QVector<JmComicItem> JmApi::ParseItemListPayload(const QByteArray &plain, int *total, bool *ok)
{
    QVector<JmComicItem> items;
    if (ok)
        *ok = false;
    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (!doc.isObject())
        return items;
    const QJsonObject o = doc.object();
    // 服务端在未登录/风控时可能只回 {"code":401,"errorMsg":...}：没有 list 就是失败，
    // 不能当成"空记录"——否则界面会把"登录失效"显示成"你还没看过任何作品"。
    if (!o.contains(QLatin1String("list")) && !o.contains(QLatin1String("total")))
        return items;
    for (const QJsonValue &v : o.value(QLatin1String("list")).toArray())
        items.append(JItem(v.toObject()));
    if (total)
        *total = o.value(QLatin1String("total")).toInt(items.size());
    if (ok)
        *ok = true;
    return items;
}

QVector<JmComment> JmApi::ParseCommentListPayload(const QByteArray &plain, int *total, bool *ok)
{
    QVector<JmComment> out;
    if (ok)
        *ok = false;
    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (!doc.isObject())
        return out;
    const QJsonObject o = doc.object();
    if (!o.contains(QLatin1String("list")) && !o.contains(QLatin1String("total")))
        return out;
    for (const QJsonValue &v : o.value(QLatin1String("list")).toArray())
        out.append(JCommentItem(v.toObject()));
    if (total)
        *total = o.value(QLatin1String("total")).toInt(out.size());
    if (ok)
        *ok = true;
    return out;
}

void JmApi::FetchWatchList(int page)
{
    if (avs_.isEmpty()) {
        // 与 /favorite 同一策略：没有会话就不发请求，避免把"未登录"混成网络错误。
        emit WatchListReady(false, {}, 0, page, QStringLiteral("未登录"));
        return;
    }
    Enqueue([this, page] {
        Request(QStringLiteral("/watch_list"),
                {{QStringLiteral("page"), QString::number(page)}},
                [this, page](const NetResult &r, const QString &ts) {
                    QString err;
                    int code = -1;
                    const QByteArray plain = Unwrap(r, ts, &err, &code);
                    if (plain.isEmpty()) {
                        if (code == 401) {
                            avs_.clear();
                            uid_ = 0;
                            emit Log(QStringLiteral("watch_list auth expired (code 401)"));
                            emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                        }
                        emit WatchListReady(false, {}, 0, page, err);
                        return;
                    }
                    int total = 0;
                    bool parsed = false;
                    const QVector<JmComicItem> items =
                        ParseItemListPayload(plain, &total, &parsed);
                    if (!parsed) {
                        emit WatchListReady(false, {}, 0, page,
                                            QStringLiteral("响应格式不符（缺少 list）"));
                        return;
                    }
                    emit Log(QStringLiteral("watch_list page=%1 items=%2 total=%3")
                                 .arg(page).arg(items.size()).arg(total));
                    emit WatchListReady(true, items, total, page, QString());
                });
    });
}

void JmApi::FetchMyComments(int page)
{
    if (avs_.isEmpty()) {
        emit MyCommentsReady(false, {}, 0, page, QStringLiteral("未登录"));
        return;
    }
    Enqueue([this, page] {
        // Python GetMyCommentReq2：mode=undefined + uid=<自己的 uid> + page + lang
        QVector<QPair<QString, QString>> query{
            {QStringLiteral("mode"), QStringLiteral("undefined")},
            {QStringLiteral("page"), QString::number(page)},
            {QStringLiteral("lang"), QStringLiteral("cn")}};
        if (uid_ > 0)
            query.append({QStringLiteral("uid"), QString::number(uid_)});
        Request(QStringLiteral("/forum"), query, [this, page](const NetResult &r, const QString &ts) {
            QString err;
            int code = -1;
            const QByteArray plain = Unwrap(r, ts, &err, &code);
            if (plain.isEmpty()) {
                if (code == 401) {
                    avs_.clear();
                    uid_ = 0;
                    emit Log(QStringLiteral("forum(uid) auth expired (code 401)"));
                    emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                }
                emit MyCommentsReady(false, {}, 0, page, err);
                return;
            }
            int total = 0;
            bool parsed = false;
            const QVector<JmComment> items = ParseCommentListPayload(plain, &total, &parsed);
            if (!parsed) {
                emit MyCommentsReady(false, {}, 0, page,
                                     QStringLiteral("响应格式不符（缺少 list）"));
                return;
            }
            emit Log(QStringLiteral("forum uid=%1 page=%2 items=%3 total=%4")
                         .arg(uid_).arg(page).arg(items.size()).arg(total));
            emit MyCommentsReady(true, items, total, page, QString());
        });
    });
}

void JmApi::FetchSerialization(int day, const QString &type, int page)
{
    // 公开接口：不需要登录态，也用不上 401 收口
    Enqueue([this, day, type, page] {
        Request(QStringLiteral("/serialization"),
                {{QStringLiteral("type"), type},
                 {QStringLiteral("date"), QString::number(qBound(0, day, 7))},
                 {QStringLiteral("page"), QString::number(qMax(1, page))},
                 {QStringLiteral("lang"), QStringLiteral("cn")}},
                [this, page, day](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit SerializationReady(false, {}, 0, page, day, err);
                        return;
                    }
                    int total = 0;
                    bool parsed = false;
                    const QVector<JmComicItem> items =
                        ParseItemListPayload(plain, &total, &parsed);
                    if (!parsed) {
                        emit SerializationReady(false, {}, 0, page, day,
                                                QStringLiteral("响应格式不符（缺少 list）"));
                        return;
                    }
                    emit Log(QStringLiteral("serialization page=%1 items=%2 total=%3")
                                 .arg(page).arg(items.size()).arg(total));
                    emit SerializationReady(true, items, total, page, day, QString());
                });
    });
}

QVector<JmCategory> JmApi::ParseCategoriesPayload(const QByteArray &plain,
                                                  QVector<JmCategoryBlock> *blocks, bool *ok)
{
    QVector<JmCategory> out;
    if (blocks)
        blocks->clear();
    if (ok)
        *ok = false;
    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (!doc.isObject())
        return out;
    const QJsonObject o = doc.object();
    // 与 ParseItemListPayload 同一原则：既没有 categories 也没有 blocks 就不是这个接口
    // 的响应（风控页 / 错误包），必须显式失败，不能当成"没有分类"。
    if (!o.contains(QLatin1String("categories")) && !o.contains(QLatin1String("blocks")))
        return out;
    for (const QJsonValue &v : o.value(QLatin1String("categories")).toArray()) {
        const QJsonObject c = v.toObject();
        JmCategory cat;
        cat.id = JStr(c, "id");
        cat.name = JStr(c, "name");
        cat.slug = JStr(c, "slug");
        cat.type = JStr(c, "type");
        cat.total = JInt(c, "total_albums");
        for (const QJsonValue &sv : c.value(QLatin1String("sub_categories")).toArray()) {
            const QJsonObject s = sv.toObject();
            JmCategory sub;
            // Python ParseCategory2：子分类的 id 取 CID（不是 id）
            sub.id = JStr(s, "CID");
            sub.name = JStr(s, "name");
            sub.slug = JStr(s, "slug");
            if (!sub.name.isEmpty())
                cat.subs.append(sub);
        }
        // 没有 slug 的分类无法用于筛选，直接丢（不能让界面出现一个点了没反应的页签）
        if (!cat.slug.isEmpty() && !cat.name.isEmpty())
            out.append(cat);
    }
    if (blocks) {
        for (const QJsonValue &v : o.value(QLatin1String("blocks")).toArray()) {
            const QJsonObject b = v.toObject();
            JmCategoryBlock block;
            block.title = JStr(b, "title");
            for (const QJsonValue &kv : b.value(QLatin1String("content")).toArray()) {
                if (kv.isString() && !kv.toString().isEmpty())
                    block.keywords << kv.toString();
            }
            if (!block.title.isEmpty() && !block.keywords.isEmpty())
                blocks->append(block);
        }
    }
    if (ok)
        *ok = true;
    return out;
}

QVector<JmComicItem> JmApi::ParseCategoryFilterPayload(const QByteArray &plain, int *total,
                                                       bool *ok)
{
    QVector<JmComicItem> items;
    if (ok)
        *ok = false;
    const QJsonDocument doc = QJsonDocument::fromJson(plain);
    if (!doc.isObject())
        return items;
    const QJsonObject o = doc.object();
    // /categories/filter 与 /search 同形状：{content, total}
    if (!o.contains(QLatin1String("content")) && !o.contains(QLatin1String("total")))
        return items;
    for (const QJsonValue &v : o.value(QLatin1String("content")).toArray())
        items.append(JItem(v.toObject()));
    if (total)
        *total = JInt(o, "total");
    if (ok)
        *ok = true;
    return items;
}

void JmApi::FetchCategories()
{
    // 公开接口：不需要登录态，也用不上 401 收口
    Enqueue([this] {
        Request(QStringLiteral("/categories"), {{QStringLiteral("lang"), QStringLiteral("cn")}},
                [this](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit CategoriesReady(false, {}, {}, err);
                        return;
                    }
                    QVector<JmCategoryBlock> blocks;
                    bool parsed = false;
                    const QVector<JmCategory> cats = ParseCategoriesPayload(plain, &blocks, &parsed);
                    if (!parsed) {
                        emit CategoriesReady(false, {}, {},
                                             QStringLiteral("响应格式不符（缺少 categories）"));
                        return;
                    }
                    emit Log(QStringLiteral("categories ok, cats=%1 blocks=%2")
                                 .arg(cats.size())
                                 .arg(blocks.size()));
                    emit CategoriesReady(true, cats, blocks, QString());
                });
    });
}

void JmApi::FetchCategoryFilter(const QString &slug, int page, const QString &orderBy)
{
    // 公开接口：不需要登录态
    const QString c = slug.trimmed();
    Enqueue([this, c, page, orderBy] {
        QVector<QPair<QString, QString>> q;
        if (!c.isEmpty())
            q.append({QStringLiteral("c"), c});
        // Python GetSearchCategoryReq2：page > 1 才带 page，o 恒带
        if (page > 1)
            q.append({QStringLiteral("page"), QString::number(page)});
        if (!orderBy.isEmpty())
            q.append({QStringLiteral("o"), orderBy});
        q.append({QStringLiteral("lang"), QStringLiteral("cn")});
        Request(QStringLiteral("/categories/filter"), q,
                [this, c, page](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit CategoryFilterReady(false, {}, 0, page, c, err);
                        return;
                    }
                    int total = 0;
                    bool parsed = false;
                    const QVector<JmComicItem> items =
                        ParseCategoryFilterPayload(plain, &total, &parsed);
                    if (!parsed) {
                        emit CategoryFilterReady(false, {}, 0, page, c,
                                                 QStringLiteral("响应格式不符（缺少 content）"));
                        return;
                    }
                    emit Log(QStringLiteral("categories/filter c=%1 page=%2 items=%3 total=%4")
                                 .arg(c)
                                 .arg(page)
                                 .arg(items.size())
                                 .arg(total));
                    emit CategoryFilterReady(true, items, total, page, c, QString());
                });
    });
}

void JmApi::FetchComments(const QString &albumId, int page)
{
    // 公开接口（未登录也能看评论）：不需要 401 收口，但发送评论需要登录。
    const QString aid = NormalizeId(albumId);
    if (aid.isEmpty()) {
        emit CommentsReady(false, {}, 0, page, aid, QStringLiteral("缺少作品 ID"));
        return;
    }
    Enqueue([this, aid, page] {
        Request(QStringLiteral("/forum"),
                {{QStringLiteral("mode"), QStringLiteral("manhua")},
                 {QStringLiteral("aid"), aid},
                 {QStringLiteral("page"), QString::number(qMax(1, page))},
                 {QStringLiteral("lang"), QStringLiteral("cn")}},
                [this, aid, page](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit CommentsReady(false, {}, 0, page, aid, err);
                        return;
                    }
                    int total = 0;
                    bool parsed = false;
                    const QVector<JmComment> items = ParseCommentListPayload(plain, &total, &parsed);
                    if (!parsed) {
                        emit CommentsReady(false, {}, 0, page, aid,
                                           QStringLiteral("响应格式不符（缺少 list）"));
                        return;
                    }
                    emit Log(QStringLiteral("forum aid=%1 page=%2 items=%3 total=%4")
                                 .arg(aid).arg(page).arg(items.size()).arg(total));
                    emit CommentsReady(true, items, total, page, aid, QString());
                });
    });
}

void JmApi::FetchForum(int page, const QString &mode)
{
    // 全站评论：与 FetchComments 的唯一区别是**不带 aid**（Python GetCommentReq2
    // 在 bookId 为空时同样不写 aid）。公开接口，不需要 401 收口。
    const QString m = mode.trimmed().isEmpty() ? QStringLiteral("all") : mode.trimmed();
    Enqueue([this, page, m] {
        Request(QStringLiteral("/forum"),
                {{QStringLiteral("mode"), m},
                 {QStringLiteral("page"), QString::number(qMax(1, page))},
                 {QStringLiteral("lang"), QStringLiteral("cn")}},
                [this, page, m](const NetResult &r, const QString &ts) {
                    QString err;
                    const QByteArray plain = Unwrap(r, ts, &err);
                    if (plain.isEmpty()) {
                        emit ForumReady(false, {}, 0, page, m, err);
                        return;
                    }
                    int total = 0;
                    bool parsed = false;
                    const QVector<JmComment> items = ParseCommentListPayload(plain, &total, &parsed);
                    if (!parsed) {
                        emit ForumReady(false, {}, 0, page, m,
                                        QStringLiteral("响应格式不符（缺少 list）"));
                        return;
                    }
                    emit Log(QStringLiteral("forum mode=%1 page=%2 items=%3 total=%4")
                                 .arg(m).arg(page).arg(items.size()).arg(total));
                    emit ForumReady(true, items, total, page, m, QString());
                });
    });
}

void JmApi::SendComment(const QString &albumId, const QString &text, const QString &replyTo)
{
    if (avs_.isEmpty()) {
        emit CommentSendReady(false, QString(), QStringLiteral("未登录"));
        return;
    }
    const QString aid = NormalizeId(albumId);
    const QString body = text.trimmed();
    if (aid.isEmpty() || body.isEmpty()) {
        emit CommentSendReady(false, QString(), QStringLiteral("作品或内容为空"));
        return;
    }
    EnqueueFront([this, aid, body, replyTo] {
        QUrlQuery form;
        form.addQueryItem(QStringLiteral("comment"), body);
        form.addQueryItem(QStringLiteral("aid"), aid);
        if (!replyTo.isEmpty())
            form.addQueryItem(QStringLiteral("comment_id"), replyTo);
        Request(QStringLiteral("/comment"), {}, [this, aid](const NetResult &r, const QString &ts) {
            QString err;
            int code = -1;
            const QByteArray plain = Unwrap(r, ts, &err, &code);
            if (plain.isEmpty()) {
                if (code == 401) {
                    avs_.clear();
                    uid_ = 0;
                    emit Log(QStringLiteral("comment auth expired (code 401)"));
                    emit SessionExpired(QStringLiteral("登录已失效，请重新登录"));
                }
                emit CommentSendReady(false, QString(), err);
                return;
            }
            const QJsonObject o = QJsonDocument::fromJson(plain).object();
            const QString msg = o.value(QLatin1String("msg")).toString();
            const QString errMsg = o.value(QLatin1String("errorMsg")).toString();
            if (!msg.isEmpty()) {
                emit Log(QStringLiteral("comment sent aid=%1 msg=%2").arg(aid, msg));
                emit CommentSendReady(true, msg, QString());
                return;
            }
            emit CommentSendReady(false, QString(),
                                  errMsg.isEmpty() ? QStringLiteral("服务端未返回结果") : errMsg);
        },
        // 评论不可重试：超时重发会变成两条一样的评论（P0）。
        true, form.toString(QUrl::FullyEncoded).toLatin1(), QString(), 512 * 1024, true, 0);
    });
}
