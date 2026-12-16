// C3 API 对齐（P0/P1/P2）宿主测试：不联网的纯函数断言 + 本地回环 HTTPS 双域名行为测试。
//
// 覆盖（每项对应 docs/api_gap_vs_upstream_2026-12-13.md 的编号）：
//   P0-1 非幂等写操作不重试：FavoriteAdd / FavoriteFolderAdd / SendComment /
//        BuyAlbum 在传输层失败时只尝试 1 次；GET（Search / FetchAlbum）仍为 2 次。
//   P0-2 tokenparam 兜底版本 = 2.1.15；/setting 的 jm3_version 降级不覆盖、升级生效。
//   P0-3 图片请求头 = X-Requested-With + Accept-Language（三处下载共用 ImageHeaders）。
//   P0-4 章节空图片列表换域名重试一次（本地双域名行为断言，D-01）。
//   P1-5 JM 前缀 ID 归一化；P1-6 明文剥 BOM（含端到端）；P1-7 重复打卡文案识别。
//   P2-9 album liked / series_id / 章节 ID 重定向判定 / 收藏 toggle 反向响应自动回滚（D-01）。
//   D-01 双本地域名：/login 401 轮换、/favorite 401 不轮换且发 SessionExpired、
//        坏密文/非 JSON/BOM 明文、HTTP 4xx/5xx 不轮换、传输层失败轮换。
//   D-02 会话流：401 MarkExpired 保留 AVS/落盘 expiredAt、.bak 回退、重启探测成功/失败、
//        logout 清 AVS 与签到额度保留本地偏好、账号切换不串凭证（SessionStore + JmApi 层）。
//
// 本地回环 HTTPS 说明：JmApi::Request 固定拼 https://<domain><path>，明文 QTcpServer
// 只能提供 HTTP；因此 D-01/D-02 用 QSslServer + 自签测试证书起 127.0.0.1 临时端口的
// HTTPS 双域名服务，并把证书加入默认 CA 列表，所有请求只打 127.0.0.1，不触真实域名。
//
// 用法：host_test_api_parity            # 离线（默认，不触网）
//       host_test_api_parity --live     # 追加真实接口端到端（需要网络）
//
// 退出码：0 = 全部通过；1 = 有失败；2 = 隔离目录不可用；3 = 环境不足（TLS 不可用跳过 D-01/D-02
// 的本地服务用例，汇总行含 SKIP 计数）。
#include <QByteArray>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QObject>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>

#include "../ui/app_paths.h"
#include "../ui/models.h"
#include "../ui/session.h"
#include "jm_api.h"
#include "jm_crypto.h"
#include "net_client.h"
#include "proxy_config.h"

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;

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

void Skip(const QString &name, const QString &detail = QString())
{
    ++g_skip;
    std::printf("[SKIP] %s  <- %s\n", name.toUtf8().constData(), detail.toUtf8().constData());
    std::fflush(stdout);
}

void Pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// ------------------------------------------------------------------ 纯函数

void RunNormalizeId()
{
    const struct {
        const char *in;
        const char *want;
    } cases[] = {
        {"43210", "43210"},
        {" 43210 ", "43210"},
        {"JM12341", "12341"},
        {"jm12341", "12341"},
        {"Jm777", "777"},
        {"https://18comic.vip/photo/412038", "412038"},
        {"https://18comic.vip/photos/412038/", "412038"},
        {"https://18comic.vip/album/412038", "412038"},
        {"https://18comic.vip/album/?id=412038", "412038"},
        {"https://x/album?id=412038&page=2", "412038"},
        {"not-an-id", "not-an-id"},
        {"JMabc", "JMabc"},
        {"", ""},
    };
    for (const auto &c : cases) {
        const QString got = JmApi::NormalizeId(QString::fromUtf8(c.in));
        Check(QStringLiteral("NormalizeId(\"%1\")").arg(QString::fromUtf8(c.in)),
              got == QString::fromUtf8(c.want),
              QStringLiteral("got=[%1] want=[%2]").arg(got, QString::fromUtf8(c.want)));
    }
}

void RunStripBom()
{
    const QByteArray withBom = QByteArrayLiteral("\xEF\xBB\xBF") + QByteArrayLiteral("{\"a\":1}");
    Check(QStringLiteral("StripBom removes UTF-8 BOM"),
          JmApi::StripBom(withBom) == QByteArrayLiteral("{\"a\":1}"));
    Check(QStringLiteral("StripBom keeps plain"),
          JmApi::StripBom(QByteArrayLiteral("{\"a\":1}")) == QByteArrayLiteral("{\"a\":1}"));
    Check(QStringLiteral("StripBom empty"), JmApi::StripBom(QByteArray()).isEmpty());
    // 只有前缀 BOM 才剥：正文中间的 EF BB BF 是合法 UTF-8 字符，不能动。
    const QByteArray mid = QByteArrayLiteral("{\"a\":\"") + QByteArrayLiteral("\xEF\xBB\xBF")
                           + QByteArrayLiteral("\"}");
    Check(QStringLiteral("StripBom leaves inner U+FEFF"), JmApi::StripBom(mid) == mid);
}

void RunImageHeaders()
{
    const auto headers = JmCrypto::ImageHeaders();
    Check(QStringLiteral("ImageHeaders size == 2"), headers.size() == 2,
          QStringLiteral("got=%1").arg(headers.size()));
    if (headers.size() != 2)
        return;
    Check(QStringLiteral("ImageHeaders X-Requested-With"),
          headers.at(0).first == QByteArrayLiteral("X-Requested-With")
              && headers.at(0).second == QByteArrayLiteral("com.JMComic3.app"),
          QStringLiteral("%1: %2").arg(QString::fromLatin1(headers.at(0).first),
                                       QString::fromLatin1(headers.at(0).second)));
    Check(QStringLiteral("ImageHeaders Accept-Language"),
          headers.at(1).first == QByteArrayLiteral("Accept-Language")
              && headers.at(1).second.startsWith(QByteArrayLiteral("zh-CN")),
          QStringLiteral("%1: %2").arg(QString::fromLatin1(headers.at(1).first),
                                       QString::fromLatin1(headers.at(1).second)));
}

void RunSignKeywords()
{
    const char *yes[] = {
        "今天已經簽到過了", "今天已经签到过了", "已完成打卡", "今天已经签到",
        "今日已完成",       "已簽到",           "簽到過",     "已完成",
        "已签到",           "签到过",
    };
    for (const char *msg : yes) {
        const QString m = QString::fromUtf8(msg);
        Check(QStringLiteral("IsAlreadySignedMsg(%1)").arg(m), JmApi::IsAlreadySignedMsg(m));
    }
    const char *no[] = {"Jcoin:10 EXP:10", "", "签到失败", "未登录"};
    for (const char *msg : no) {
        const QString m = QString::fromUtf8(msg);
        Check(QStringLiteral("!IsAlreadySignedMsg(%1)").arg(m), !JmApi::IsAlreadySignedMsg(m));
    }
}

void RunAlbumFields()
{
    const QByteArray payload = QByteArrayLiteral(
        R"({"id":"412038","name":"n","author":["a"],"liked":true,"series_id":"400222",
            "series":[],"total_photos":1})");
    const JmAlbum a = JmApi::ParseAlbumPayload(payload, QStringLiteral("412038"),
                                              QStringLiteral("cdn.example"));
    Check(QStringLiteral("album.liked"), a.liked);
    Check(QStringLiteral("album.series_id"), a.seriesId == QStringLiteral("400222"), a.seriesId);

    // 字符串形式的布尔/数字也要吃（服务端不同账号形态不一致）
    const QByteArray text = QByteArrayLiteral(
        R"({"id":"1","liked":"true","series_id":400222,"series":[]})");
    const JmAlbum b = JmApi::ParseAlbumPayload(text, QStringLiteral("1"),
                                              QStringLiteral("cdn.example"));
    Check(QStringLiteral("album.liked (string)"), b.liked);
    Check(QStringLiteral("album.series_id (number)"), b.seriesId == QStringLiteral("400222"),
          b.seriesId);

    Check(QStringLiteral("redirect: chapter id -> parent"),
          JmApi::AlbumNeedsRedirect(QStringLiteral("400222"), QStringLiteral("412038")));
    Check(QStringLiteral("redirect: series_id 0 = none"),
          !JmApi::AlbumNeedsRedirect(QStringLiteral("0"), QStringLiteral("1471982")));
    Check(QStringLiteral("redirect: empty = none"),
          !JmApi::AlbumNeedsRedirect(QString(), QStringLiteral("1471982")));
    Check(QStringLiteral("redirect: self = none"),
          !JmApi::AlbumNeedsRedirect(QStringLiteral("1471982"), QStringLiteral("1471982")));
}

void RunVersionConstants()
{
    Check(QStringLiteral("kAppVersion == 2.1.15"),
          QLatin1String(JmCrypto::kAppVersion) == QLatin1String("2.1.15"),
          QString::fromLatin1(JmCrypto::kAppVersion));
    Check(QStringLiteral("TokenParam default carries 2.1.15"),
          JmCrypto::TokenParam(QStringLiteral("1700566805"))
              == QStringLiteral("1700566805,2.1.15"));

    Check(QStringLiteral("CompareVersions 2.1.16 > 2.1.15"),
          JmApi::CompareVersions(QStringLiteral("2.1.16"), QStringLiteral("2.1.15")) == 1);
    Check(QStringLiteral("CompareVersions equal"),
          JmApi::CompareVersions(QStringLiteral("2.1.15"), QStringLiteral("2.1.15")) == 0);
    Check(QStringLiteral("CompareVersions 1 < 2.1.15"),
          JmApi::CompareVersions(QStringLiteral("1"), QStringLiteral("2.1.15")) == -1);
    Check(QStringLiteral("CompareVersions padded length"),
          JmApi::CompareVersions(QStringLiteral("2.1.15.1"), QStringLiteral("2.1.15")) == 1);
    Check(QStringLiteral("CompareVersions numeric not lexical"),
          JmApi::CompareVersions(QStringLiteral("2.10"), QStringLiteral("2.9")) == 1);
    // 账号接口不能走 US 反代（反代不转发 AVS Cookie，会把有效会话误判 401）
    Check(QStringLiteral("NeedsDirectSession /login"), JmApi::NeedsDirectSession("/login"));
    Check(QStringLiteral("NeedsDirectSession /favorite"),
          JmApi::NeedsDirectSession("/favorite"));
    Check(QStringLiteral("NeedsDirectSession /favorite_folder"),
          JmApi::NeedsDirectSession("/favorite_folder"));
    Check(QStringLiteral("NeedsDirectSession /daily_chk"),
          JmApi::NeedsDirectSession("/daily_chk"));
    Check(QStringLiteral("NeedsDirectSession /comment"),
          JmApi::NeedsDirectSession("/comment"));
    Check(QStringLiteral("NeedsDirectSession /watch_list"),
          JmApi::NeedsDirectSession("/watch_list"));
    Check(QStringLiteral("public /setting may use proxy"),
          !JmApi::NeedsDirectSession("/setting"));
    Check(QStringLiteral("public /album may use proxy"),
          !JmApi::NeedsDirectSession("/album"));
}

// ------------------------------------------------------- 重试预算（真实 NetClient）

struct AttemptResult
{
    bool finished = false;
    int attempts = 0;
    QString errorCode;
};

AttemptResult FireAndWait(NetClient &net, const std::function<void()> &fire)
{
    AttemptResult out;
    QMetaObject::Connection c = QObject::connect(
        &net, &NetClient::Finished, [&out](const NetResult &r) {
            out.finished = true;
            out.attempts = r.attempts;
            out.errorCode = r.errorCode;
        });
    fire();
    QElapsedTimer t;
    t.start();
    while (!out.finished && t.elapsed() < 15000)
        Pump(20);
    QObject::disconnect(c);
    Pump(30);  // 让 JmApi 的 handler/Pump 收口
    return out;
}

void RunRetryBudget()
{
    // 关掉 H3：本机死端口上的 UDP 探测会拖慢时序，且与重试次数无关。
    ProxyConfig::SetHttp3Enabled(false);

    NetClient net;
    JmApi api(&net);
    api.SetDomains({QStringLiteral("127.0.0.1:1")});
    api.SetImageDomains({QStringLiteral("127.0.0.1:1")});
    api.RestoreSession(QByteArrayLiteral("avs-for-test"), QStringLiteral("u"));

    // 对照：GET 默认 1 次重试 -> 总尝试 2 次。
    {
        const AttemptResult r = FireAndWait(net, [&] { api.Search(QStringLiteral("x")); });
        Check(QStringLiteral("GET /search attempts == 2 (retries=1)"),
              r.finished && r.attempts == 2,
              QStringLiteral("finished=%1 attempts=%2 code=%3")
                  .arg(r.finished)
                  .arg(r.attempts)
                  .arg(r.errorCode));
    }
    {
        const AttemptResult r = FireAndWait(net, [&] { api.FetchAlbum(QStringLiteral("1")); });
        Check(QStringLiteral("GET /album attempts == 2 (retries=1)"),
              r.finished && r.attempts == 2,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }

    // P0-1：非幂等写操作 retries=0 -> 只尝试 1 次。
    {
        const AttemptResult r = FireAndWait(net, [&] { api.FavoriteAdd(QStringLiteral("123")); });
        Check(QStringLiteral("POST /favorite attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r =
            FireAndWait(net, [&] { api.FavoriteFolderAdd(QStringLiteral("folder")); });
        Check(QStringLiteral("POST /favorite_folder add attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r =
            FireAndWait(net, [&] { api.SendComment(QStringLiteral("123"), QStringLiteral("hi")); });
        Check(QStringLiteral("POST /comment attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r = FireAndWait(net, [&] { api.BuyAlbum(QStringLiteral("123")); });
        Check(QStringLiteral("POST /coin_buy_comics attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    // 重命名是幂等的（同一个目标名），保持默认重试 -> 2 次。
    {
        const AttemptResult r = FireAndWait(
            net, [&] { api.FavoriteFolderRename(QStringLiteral("1"), QStringLiteral("n")); });
        Check(QStringLiteral("POST /favorite_folder edit attempts == 2 (idempotent)"),
              r.finished && r.attempts == 2,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
}

// --------------------------------------------------------------- 真网（--live）

bool WaitFor(int ms, const std::function<bool()> &done)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        Pump(30);
    return done();
}

// ============================================================ D-01 本地双域名行为测试
//
// JmApi::Request 固定拼 https://<domain><path>，明文 QTcpServer 只能提供 HTTP；
// 因此用 QSslServer + 测试专用自签证书（SAN IP:127.0.0.1，生成于 2026-12-15，
// 仅用于 127.0.0.1 回环、与真实站点无关）起临时端口 HTTPS 服务，并把证书加入
// QSslConfiguration 默认 CA 列表（QNetworkRequest 默认继承该配置）。
// 测试域名一律是 127.0.0.1:<临时端口>，全程不触真实域名。

const char kLocalTestCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDKTCCAhGgAwIBAgIUEpx2UKDrOWZ5tv0RPHTQH3CVvNowDQYJKoZIhvcNAQEL
BQAwFDESMBAGA1UEAwwJMTI3LjAuMC4xMB4XDTI2MTIxNTEzMzMwMloXDTM2MTIx
MjEzMzMwMlowFDESMBAGA1UEAwwJMTI3LjAuMC4xMIIBIjANBgkqhkiG9w0BAQEF
AAOCAQ8AMIIBCgKCAQEAkYt90kK51L7TAyc8Fb5/xFXknyFs1WSAnK0lTuv9cAy6
x2SkqBqQ7BC6/gjdDZnkhCScFY+bItHeZIOiYNFTcPxVCExWI/HNVz5lBNV9Fy3J
RSFmN9XRaBCGqt+y1FGlo+3Xhc//S6l/6+Quq31XyRI1u4W8sY/BvDpzeoc4DPWu
AJFdorjOcmZiOkr8svJjiM7pv7OYbPlnoVLzHTyNs4i6HwiIrorVdjP8JjH+IYVg
aU7mdyJgbb7lL4j1/wCdkA9/ut2YJfo9a4MljhPrD8pIfYFUVQLypHVMc7mVZOvo
rArGlTBlpJ56t+a18zmEsuPFincgbTmlkN3HNbE8bwIDAQABo3MwcTAaBgNVHREE
EzARhwR/AAABgglsb2NhbGhvc3QwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8E
BAMCAqQwEwYDVR0lBAwwCgYIKwYBBQUHAwEwHQYDVR0OBBYEFPvXURF8T2Yo+XW6
kvf1yHdU7zE1MA0GCSqGSIb3DQEBCwUAA4IBAQBT/r54OyyIxEboDQvX0Xgs+4js
ZP5uKNvqE2j0VSISD4b+QNQ62g55IKTB47YpbToohl6skZeT5WaUY7JeZytKMhDc
RRmsfdP539qZFs9pxcCiVQKCBQT19VkruE6dx8PwR573e9BKTmKmr+2/h6Qc87u1
7ddbhwTcuSoOaucHJeBM+W9HGH7Xs2UZiWYDMi88lhUyI7p0+fZgmMjesOee0Zoj
hSBGXfcSHHeri1Djt9s02bh/QMj4kAUxz7Vr2CK+XEcFlt4TEckKpP6dKqSIL3Ov
k/HLJHgshGobUp3IhaDWlk0PCbCiyc/nCpzhRoaJcOuSqdUrmaI797+Q2t63
-----END CERTIFICATE-----
)PEM";

const char kLocalTestKeyPem[] = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQCRi33SQrnUvtMD
JzwVvn/EVeSfIWzVZICcrSVO6/1wDLrHZKSoGpDsELr+CN0NmeSEJJwVj5si0d5k
g6Jg0VNw/FUITFYj8c1XPmUE1X0XLclFIWY31dFoEIaq37LUUaWj7deFz/9LqX/r
5C6rfVfJEjW7hbyxj8G8OnN6hzgM9a4AkV2iuM5yZmI6Svyy8mOIzum/s5hs+Weh
UvMdPI2ziLofCIiuitV2M/wmMf4hhWBpTuZ3ImBtvuUviPX/AJ2QD3+63Zgl+j1r
gyWOE+sPykh9gVRVAvKkdUxzuZVk6+isCsaVMGWknnq35rXzOYSy48WKdyBtOaWQ
3cc1sTxvAgMBAAECggEAPG0GcuojDvGe19tNNdXeY9wpS+vrrHjKcMHuEGMn2IJg
dXISbnyBGJEloVx6si/nUPmGF+mERiONyntgSgP+OZV5lDVlOg0k7IjKFgSwp5Pp
0Rq5voq2IxdhYcX4D/BJ7dJMPZEKdBZONtiIi8hBTwiRaGZw3eNKUuSNlxxWqAIj
z7N1J0lLaIzDmF++ZxKFkEPQLUweBvJ41fK4qnhiNKllZo6mMGou5F3451fQKecp
1OzTXCSbn6YSwG/fYu4aOoZdgbv4MGZBpPP6sG4jnT+csAg7vGhKyzmMzAYJdGwA
zaBA9jVIukESeJZWj5ewmomOsbaz2XtNfVoNZpe/YQKBgQDCfKY7WthueYB9lSbb
+vrVXkKQt96bjk4LwiajhIFhJ1OdKyDEmLkYQJry+1GbbQ1hKN9Ivn9/GZEcRsYw
80pfrtEPEUcB3gEornCH+/8hG4iHp25tmSPgaxlrtugklGo27TLmG+MjIw4Z1j3f
fXjVNioFl/SLr6fGGMGhSdJgPwKBgQC/lBIT41AFVK2D4DSYVSE9NO6NFm5zARTe
md0czpEmC77Yg8D1KQACCbLEE6ibN0r/fHAtjTTKsG77pTEAzUy44fZ5F3em8L29
f+RM0lzb1hmZBaxGH0YEzW3UUnlEiHXT8KSJp+aJZ5as6BZhmuyEwD/9gWx79NW1
pqZCkvUX0QKBgHcy/JMuV65GC6lsi9eRmMDDN9sIxofijRUJ1rKrmLxZ5RZUA45a
6D7kAdPgkqDHEsc0zL0B/JSCr/x7qCcCRdglBf7NIQ8U6PLtDw1ZNoItJN23kafc
jy+RlI//F4Kr7/lgIa0E9I5pgs/1DhD3DuLmgpTREFG4xARW0f4vh5/zAoGBAL6f
XOWBFwxW11gS7QJuIma+lma4XSn9d4CO5J5XQ8HxifHyFztZknJ0p/XGAcx/1hYl
AZGxoUfVCnlGQ14i6SZFYHPYz+vCO2mlKcruvgrYHBxQsrwLPiZlKdVMQvHYPjWm
inGWKSOreReOz0ZLWvA0QvfBoeotEcBvk5tGkq0hAoGAMa5xA2RwKL2RFQ1cYBdz
lkzMqfdHGgqO5nWcZCzse4fuGhZCOa5ey4rAv55YWLlNSgZM8LyccPyQTGF5DQri
/dgfIrhFMjulCCNofdV6BunECHHBIv7PH9Fo0J4F6gVbQPmOhr3oLo1wkNQXSz4B
Ewy3YPI6l6UsMlp9q/EWXUI=
-----END PRIVATE KEY-----
)PEM";

QSslCertificate g_localCert;
QSslKey g_localKey;
bool g_localTlsReady = false;
QString g_localTlsError;

void InitLocalTls()
{
    if (!QSslSocket::supportsSsl()) {
        g_localTlsError = QStringLiteral("QSslSocket 不支持 TLS");
        return;
    }
    g_localCert = QSslCertificate(QByteArray(kLocalTestCertPem), QSsl::Pem);
    g_localKey = QSslKey(QByteArray(kLocalTestKeyPem), QSsl::Rsa, QSsl::Pem);
    if (g_localCert.isNull() || g_localKey.isNull()) {
        g_localTlsError = QStringLiteral("内嵌测试证书/私钥解析失败");
        return;
    }
    QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
    cfg.addCaCertificate(g_localCert);
    cfg.setPeerVerifyMode(QSslSocket::VerifyPeer);
    QSslConfiguration::setDefaultConfiguration(cfg);
    g_localTlsReady = true;
}

// ---------------------------------------------------- 测试用 AES-256-ECB 加密
// jm_crypto 只暴露解密（客户端只解不加密）。mock 服务端要产出真实 envelope，
// 这里实现与 jm_crypto.cpp 互逆的 AES-256-ECB 加密 + PKCS#7 填充；下方有
// 「加密后再用产品 DecodeRespData 解回」的自检断言钉住正确性。

inline unsigned char TestXTime(unsigned char x)
{
    return static_cast<unsigned char>((x << 1) ^ ((x >> 7) * 0x1b));
}

inline unsigned char TestGfMul(unsigned char a, unsigned char b)
{
    unsigned char r = 0;
    while (b) {
        if (b & 1)
            r ^= a;
        a = TestXTime(a);
        b >>= 1;
    }
    return r;
}

const unsigned char kTestSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

void TestAesKeyExpansion(const unsigned char *key, unsigned char *rk)
{
    std::memcpy(rk, key, 32);
    unsigned char rcon = 1;
    for (int i = 32; i < 240; i += 4) {
        unsigned char t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 32 == 0) {
            const unsigned char first = t[0];
            t[0] = static_cast<unsigned char>(kTestSbox[t[1]] ^ rcon);
            t[1] = kTestSbox[t[2]];
            t[2] = kTestSbox[t[3]];
            t[3] = kTestSbox[first];
            rcon = TestXTime(rcon);
        } else if (i % 32 == 16) {
            for (int k = 0; k < 4; ++k)
                t[k] = kTestSbox[t[k]];
        }
        for (int k = 0; k < 4; ++k)
            rk[i + k] = static_cast<unsigned char>(rk[i + k - 32] ^ t[k]);
    }
}

void TestAesAddRoundKey(unsigned char *s, const unsigned char *rk)
{
    for (int i = 0; i < 16; ++i)
        s[i] = static_cast<unsigned char>(s[i] ^ rk[i]);
}

void TestAesSubBytes(unsigned char *s)
{
    for (int i = 0; i < 16; ++i)
        s[i] = kTestSbox[s[i]];
}

void TestAesShiftRows(unsigned char *s)
{
    for (int row = 1; row < 4; ++row) {
        unsigned char t[4];
        for (int col = 0; col < 4; ++col)
            t[col] = s[row + 4 * ((col + row) % 4)];
        for (int col = 0; col < 4; ++col)
            s[row + 4 * col] = t[col];
    }
}

void TestAesMixColumns(unsigned char *s)
{
    for (int col = 0; col < 4; ++col) {
        unsigned char *c = s + 4 * col;
        const unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
        c[0] = static_cast<unsigned char>(TestGfMul(a0, 2) ^ TestGfMul(a1, 3) ^ a2 ^ a3);
        c[1] = static_cast<unsigned char>(a0 ^ TestGfMul(a1, 2) ^ TestGfMul(a2, 3) ^ a3);
        c[2] = static_cast<unsigned char>(a0 ^ a1 ^ TestGfMul(a2, 2) ^ TestGfMul(a3, 3));
        c[3] = static_cast<unsigned char>(TestGfMul(a0, 3) ^ a1 ^ a2 ^ TestGfMul(a3, 2));
    }
}

QByteArray TestAes256EcbEncrypt(const QByteArray &in, const QByteArray &key)
{
    if (key.size() != 32 || in.isEmpty() || (in.size() % 16) != 0)
        return QByteArray();
    unsigned char rk[240];
    TestAesKeyExpansion(reinterpret_cast<const unsigned char *>(key.constData()), rk);
    QByteArray out = in;
    auto *p = reinterpret_cast<unsigned char *>(out.data());
    for (int off = 0; off < out.size(); off += 16) {
        unsigned char *s = p + off;
        TestAesAddRoundKey(s, rk);
        for (int round = 1; round <= 13; ++round) {
            TestAesSubBytes(s);
            TestAesShiftRows(s);
            TestAesMixColumns(s);
            TestAesAddRoundKey(s, rk + round * 16);
        }
        TestAesSubBytes(s);
        TestAesShiftRows(s);
        TestAesAddRoundKey(s, rk + 14 * 16);
    }
    return out;
}

QByteArray Pkcs7Pad(const QByteArray &plain)
{
    const int pad = 16 - (plain.size() % 16);
    QByteArray out = plain;
    for (int i = 0; i < pad; ++i)
        out.append(char(pad));
    return out;
}

// 生成密文里最后一字节落在合法 PKCS#7 范围外的 16 字节块（确定性，靠试错很
// 快就能撞到）；base64 合法、块长合法，但产品解开后 padding 校验必然失败。
QByteArray BadPaddingCipherBase64(const QString &ts)
{
    const QByteArray key = JmCrypto::Md5Hex(ts + QString::fromLatin1(JmCrypto::kDataSecret));
    QByteArray block(16, '\0');
    for (int i = 0; i < 16; ++i)
        block[i] = char((i * 7 + 3) & 0xFF);
    for (int tweak = 0; tweak < 64; ++tweak) {
        QByteArray candidate = block;
        candidate[0] = char((static_cast<unsigned char>(candidate.at(0)) + tweak) & 0xFF);
        const QByteArray plain = JmCrypto::Aes256EcbDecrypt(candidate, key);
        if (plain.isEmpty())
            continue;
        const int pad = static_cast<unsigned char>(plain.at(plain.size() - 1));
        if (pad <= 0 || pad > 16 || pad > plain.size())
            return candidate.toBase64();
    }
    return QByteArrayLiteral("AAAA");
}

// ------------------------------------------------------------ 本地 HTTPS mock

struct MockHttpRequest
{
    QByteArray method;
    QByteArray target;  // path?query
    QHash<QByteArray, QByteArray> headers;  // 名称统一小写
    QByteArray body;
};

struct MockHttpResponse
{
    int status = 200;
    QByteArray contentType = QByteArrayLiteral("application/json");
    QByteArray body;
};

QByteArray RequestPath(const MockHttpRequest &req)
{
    const int q = req.target.indexOf('?');
    return q < 0 ? req.target : req.target.left(q);
}

QString RequestTs(const MockHttpRequest &req)
{
    const QByteArray tp = req.headers.value("tokenparam");
    const int comma = tp.indexOf(',');
    return QString::fromLatin1(comma > 0 ? tp.left(comma) : tp);
}

QString RequestTokenParamVersion(const MockHttpRequest &req)
{
    const QByteArray tp = req.headers.value("tokenparam");
    const int comma = tp.indexOf(',');
    return comma < 0 ? QString() : QString::fromLatin1(tp.mid(comma + 1));
}

QByteArray EnvelopeBody(const QByteArray &plain, const MockHttpRequest &req,
                        const QString &secret = QString::fromLatin1(JmCrypto::kDataSecret))
{
    const QString ts = RequestTs(req);
    const QByteArray key = JmCrypto::Md5Hex(ts + secret);
    const QByteArray cipher = TestAes256EcbEncrypt(Pkcs7Pad(plain), key);
    QJsonObject o;
    o.insert(QStringLiteral("code"), 200);
    o.insert(QStringLiteral("data"), QString::fromLatin1(cipher.toBase64()));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QByteArray ErrorEnvelopeBody(int code, const QString &msg)
{
    QJsonObject o;
    o.insert(QStringLiteral("code"), code);
    o.insert(QStringLiteral("data"), QJsonArray());
    o.insert(QStringLiteral("errorMsg"), msg);
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

struct MockSocketState
{
    QByteArray buffer;
    bool responded = false;
};

struct LocalMockState
{
    std::function<MockHttpResponse(const MockHttpRequest &)> handler;
    QVector<MockHttpRequest> requests;
};

void ProcessMockClientData(QSslSocket *sock, const std::shared_ptr<LocalMockState> &state,
                           const std::shared_ptr<MockSocketState> &st)
{
    st->buffer.append(sock->readAll());
    if (st->responded)
        return;
    const int headerEnd = st->buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return;
    const QByteArray head = st->buffer.left(headerEnd);
    const QList<QByteArray> lines = head.split('\n');
    MockHttpRequest req;
    const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
    if (first.size() >= 2) {
        req.method = first.at(0);
        req.target = first.at(1);
    }
    int contentLength = 0;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        req.headers.insert(name, value);
        if (name == "content-length")
            contentLength = value.toInt();
    }
    const int total = headerEnd + 4 + contentLength;
    if (st->buffer.size() < total)
        return;
    st->responded = true;
    req.body = st->buffer.mid(headerEnd + 4, contentLength);
    state->requests.append(req);

    MockHttpResponse resp;
    if (state->handler)
        resp = state->handler(req);
    QByteArray statusLine = QByteArrayLiteral("HTTP/1.1 200 OK\r\n");
    if (resp.status == 401)
        statusLine = QByteArrayLiteral("HTTP/1.1 401 Unauthorized\r\n");
    else if (resp.status == 403)
        statusLine = QByteArrayLiteral("HTTP/1.1 403 Forbidden\r\n");
    else if (resp.status == 404)
        statusLine = QByteArrayLiteral("HTTP/1.1 404 Not Found\r\n");
    else if (resp.status >= 500)
        statusLine = QByteArrayLiteral("HTTP/1.1 500 Internal Server Error\r\n");
    QByteArray out = statusLine;
    out += "Content-Type: " + resp.contentType + "\r\n";
    out += "Content-Length: " + QByteArray::number(resp.body.size()) + "\r\n";
    out += "Connection: close\r\n\r\n";
    out += resp.body;
    sock->write(out);
    sock->flush();
    sock->disconnectFromHost();
}

class LocalHttpsServer
{
public:
    using Handler = std::function<MockHttpResponse(const MockHttpRequest &)>;

    explicit LocalHttpsServer(Handler handler)
        : state_(std::make_shared<LocalMockState>())
    {
        state_->handler = std::move(handler);
    }
    ~LocalHttpsServer()
    {
        // server_ 故意不 delete：Qt 6.12 的 QSslServer 在仍有 TLS 连接对象时析构
        // 会卡住进程退出（本地实测），测试进程生命周期很短，泄漏监听器并显式
        // close() 端口是最稳妥的做法。
        if (server_)
            server_->close();
    }
    LocalHttpsServer(const LocalHttpsServer &) = delete;
    LocalHttpsServer &operator=(const LocalHttpsServer &) = delete;

    bool Start()
    {
        if (!g_localTlsReady)
            return false;
        QSslConfiguration sc = QSslConfiguration::defaultConfiguration();
        sc.setLocalCertificate(g_localCert);
        sc.setPrivateKey(g_localKey);
        sc.setPeerVerifyMode(QSslSocket::VerifyNone);
        server_ = new QSslServer();
        server_->setSslConfiguration(sc);
        const std::shared_ptr<LocalMockState> state = state_;
        auto accept = [this, state]() {
            while (QSslSocket *sock = qobject_cast<QSslSocket *>(server_->nextPendingConnection())) {
                if (!sock)
                    break;
                auto st = std::make_shared<MockSocketState>();
                QObject::connect(sock, &QSslSocket::readyRead, sock, [sock, state, st]() {
                    ProcessMockClientData(sock, state, st);
                });
                QObject::connect(sock, &QSslSocket::disconnected, sock, [sock]() {
                    sock->deleteLater();
                });
            }
        };
        QObject::connect(server_, &QSslServer::pendingConnectionAvailable, server_, accept);
        QObject::connect(server_, &QTcpServer::newConnection, server_, accept);
        if (!server_->listen(QHostAddress::LocalHost, 0))
            return false;
        port_ = server_->serverPort();
        return port_ != 0;
    }

    bool IsListening() const { return server_ != nullptr && port_ != 0; }
    QString HostPort() const { return QStringLiteral("127.0.0.1:%1").arg(port_); }
    int Count() const { return state_->requests.size(); }
    const QVector<MockHttpRequest> &Requests() const { return state_->requests; }
    int CountPath(const QByteArray &exactPath) const
    {
        int n = 0;
        for (const MockHttpRequest &r : state_->requests) {
            if (RequestPath(r) == exactPath)
                ++n;
        }
        return n;
    }

private:
    std::shared_ptr<LocalMockState> state_;
    QSslServer *server_ = nullptr;
    int port_ = 0;
};

// ------------------------------------------------------------ D-01 场景用例

void TestLoginRotatesOnHttp401()
{
    struct Flags
    {
        bool post = false;
        bool noCookie = false;
        bool tokenOk = false;
        bool bodyOk = false;
    };
    auto flags = std::make_shared<Flags>();

    LocalHttpsServer a([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.status = 401;
        r.body = ErrorEnvelopeBody(401, QStringLiteral("login failed on edge node"));
        return r;
    });
    LocalHttpsServer b([flags](const MockHttpRequest &req) {
        MockHttpResponse r;
        const QString ts = RequestTs(req);
        flags->post = req.method == QByteArrayLiteral("POST") && RequestPath(req) == "/login";
        flags->noCookie = !req.headers.contains("cookie");
        flags->tokenOk = req.headers.value("token")
            == JmCrypto::Token(ts, QString::fromLatin1(JmCrypto::kTokenSecretLogin));
        flags->bodyOk = req.body.contains("username=alice")
            && req.body.contains("password=secret");
        const QByteArray plain = QByteArrayLiteral(
            R"({"s":"avs-login-001","uid":"987654","username":"alice","level_name":"Lv.5",)"
            R"("level":5,"coin":120,"album_favorites":12,"album_favorites_max":500,)"
            R"("exp":345,"nextLevelExp":500})");
        r.body = EnvelopeBody(plain, req);
        return r;
    });
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 /login 双域名本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({a.HostPort()});

    bool done = false;
    bool ok = false;
    JmUserInfo user;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::LoginReady, [&](bool readyOk, const JmUserInfo &u, const QString &e) {
            done = true;
            ok = readyOk;
            user = u;
            err = e;
        });
    api.Login(QStringLiteral("alice"), QStringLiteral("secret"));
    WaitFor(10000, [&] { return done; });
    QObject::disconnect(c);
    Pump(30);

    Check(QStringLiteral("D-01 /login 域 A HTTP 401 -> 域 B 200 登录成功"),
          done && ok, err);
    Check(QStringLiteral("D-01 /login 401 后域名轮换到域 B"), api.Domain() == b.HostPort(),
          QStringLiteral("domain=%1 want=%2").arg(api.Domain(), b.HostPort()));
    Check(QStringLiteral("D-01 /login 请求计数 A=1 B=1"),
          a.CountPath("/login") == 1 && b.CountPath("/login") == 1,
          QStringLiteral("A=%1 B=%2").arg(a.CountPath("/login")).arg(b.CountPath("/login")));
    Check(QStringLiteral("D-01 /login 域 B 为 POST 且不带旧 Cookie/token 用登录密钥/表单正确"),
          flags->post && flags->noCookie && flags->tokenOk && flags->bodyOk,
          QStringLiteral("post=%1 noCookie=%2 token=%3 body=%4")
              .arg(flags->post).arg(flags->noCookie).arg(flags->tokenOk).arg(flags->bodyOk));
    Check(QStringLiteral("D-01 /login 解析账号资料"),
          user.name == QStringLiteral("alice") && user.uid == 987654
              && user.levelName == QStringLiteral("Lv.5") && user.level == 5
              && user.coins == 120 && user.favorites == 12 && user.favoritesMax == 500
              && user.exp == 345 && user.nextExp == 500 && user.hasProfile,
          QStringLiteral("name=%1 uid=%2 coins=%3").arg(user.name).arg(user.uid).arg(user.coins));
    Check(QStringLiteral("D-01 /login 成功后保存 AVS/uid 并进入已登录态"),
          api.Avs() == QByteArrayLiteral("avs-login-001") && api.Uid() == 987654
              && api.LoggedIn() && api.UserName() == QStringLiteral("alice"),
          QStringLiteral("avs=%1 uid=%2").arg(QString::fromLatin1(api.Avs())).arg(api.Uid()));
}

void TestFavorite401NoRotate(bool httpLevel401)
{
    LocalHttpsServer a([httpLevel401](const MockHttpRequest &) {
        MockHttpResponse r;
        if (httpLevel401) {
            r.status = 401;
            r.body = ErrorEnvelopeBody(401, QStringLiteral("please login first"));
        } else {
            r.status = 200;
            r.body = ErrorEnvelopeBody(401, QStringLiteral("請先登入會員"));
        }
        return r;
    });
    LocalHttpsServer b([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.body = QByteArrayLiteral(R"({"code":200,"data":"AAAA"})");
        return r;
    });
    const QString label = httpLevel401 ? QStringLiteral("HTTP 401")
                                       : QStringLiteral("envelope code 401");
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 /favorite %1 本地服务启动").arg(label), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({a.HostPort()});
    api.RestoreSession(QByteArrayLiteral("avs-expired-test"), QStringLiteral("u"));
    api.SetUid(12345);

    bool sessionExpired = false;
    QString expiredMsg;
    bool favFolderDone = false;
    bool favFolderOk = true;
    QString favFolderErr;
    QString favFolderId;
    bool favReadyDone = false;
    bool favReadyOk = true;
    QStringList netAttempts;
    int netStatus = 0;
    QMetaObject::Connection c1 = QObject::connect(
        &api, &JmApi::SessionExpired, [&](const QString &msg) {
            sessionExpired = true;
            expiredMsg = msg;
        });
    QMetaObject::Connection c2 = QObject::connect(
        &api, &JmApi::FavoriteFolderListReady,
        [&](bool ok, const QVector<JmComicItem> &, int, const QString &folderId,
            const QVector<JmFavoriteFolder> &, const QString &err) {
            favFolderDone = true;
            favFolderOk = ok;
            favFolderId = folderId;
            favFolderErr = err;
        });
    QMetaObject::Connection c3 = QObject::connect(
        &api, &JmApi::FavoriteReady,
        [&](bool ok, const QVector<JmComicItem> &, int, const QString &err) {
            favReadyDone = true;
            favReadyOk = ok;
            Q_UNUSED(err);
        });
    QMetaObject::Connection c4 = QObject::connect(
        &net, &NetClient::Finished, [&](const NetResult &r) {
            netAttempts.append(QString::number(r.attempts));
            netStatus = r.httpStatus;
        });
    api.FavoriteFolder(1);
    WaitFor(10000, [&] { return favFolderDone; });
    QObject::disconnect(c1);
    QObject::disconnect(c2);
    QObject::disconnect(c3);
    QObject::disconnect(c4);
    Pump(60);

    Check(QStringLiteral("D-01 /favorite %1 -> SessionExpired 信号（一次）").arg(label),
          sessionExpired && expiredMsg == QStringLiteral("登录已失效，请重新登录"),
          QStringLiteral("expired=%1 msg=%2").arg(sessionExpired).arg(expiredMsg));
    Check(QStringLiteral("D-01 /favorite %1 -> FavoriteFolderListReady(ok=false) 且错误非空")
              .arg(label),
          favFolderDone && !favFolderOk && !favFolderErr.isEmpty()
              && favFolderId == QStringLiteral("0") && favReadyDone && !favReadyOk,
          QStringLiteral("done=%1 ok=%2 err=%3").arg(favFolderDone).arg(favFolderOk)
              .arg(favFolderErr));
    Check(QStringLiteral("D-01 /favorite %1 不轮换域名（A=1 B=0）且仍为域 A").arg(label),
          a.CountPath("/favorite") == 1 && b.Count() == 0
              && api.Domain() == a.HostPort(),
          QStringLiteral("A=%1 B=%2 domain=%3")
              .arg(a.CountPath("/favorite")).arg(b.Count()).arg(api.Domain()));
    Check(QStringLiteral("D-01 /favorite %1 请求带旧 AVS 且未重试（attempts=1）").arg(label),
          a.Count() == 1
              && a.Requests().value(0).headers.value("cookie")
                     == QByteArrayLiteral("AVS=avs-expired-test")
              && netAttempts == QStringList{QStringLiteral("1")}
              && netStatus == (httpLevel401 ? 401 : 200),
          QStringLiteral("cookie=%1 attempts=%2 status=%3")
              .arg(QString::fromLatin1(a.Requests().value(0).headers.value("cookie")))
              .arg(netAttempts.join(QLatin1Char(','))).arg(netStatus));
    Check(QStringLiteral("D-01 /favorite %1 后 JmApi 清空内存 AVS/uid").arg(label),
          api.Avs().isEmpty() && !api.LoggedIn() && api.Uid() == 0,
          QStringLiteral("avs=%1 uid=%2").arg(QString::fromLatin1(api.Avs())).arg(api.Uid()));
}

void TestFavoriteFolderOp401()
{
    LocalHttpsServer a([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.status = 200;
        r.body = ErrorEnvelopeBody(401, QStringLiteral("please login first"));
        return r;
    });
    LocalHttpsServer b([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.status = 500;
        r.body = QByteArrayLiteral("unexpected");
        return r;
    });
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 /favorite_folder 401 本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({a.HostPort()});
    api.RestoreSession(QByteArrayLiteral("avs-folder-test"), QStringLiteral("u"));
    api.SetUid(77);

    bool sessionExpired = false;
    bool opDone = false;
    bool opOk = true;
    QString opErr;
    QMetaObject::Connection c1 = QObject::connect(
        &api, &JmApi::SessionExpired, [&](const QString &) { sessionExpired = true; });
    QMetaObject::Connection c2 = QObject::connect(
        &api, &JmApi::FavoriteFolderOpReady,
        [&](bool ok, const QString &, const QString &err) {
            opDone = true;
            opOk = ok;
            opErr = err;
        });
    api.FavoriteFolderAdd(QStringLiteral("new-folder"));
    WaitFor(10000, [&] { return opDone; });
    QObject::disconnect(c1);
    QObject::disconnect(c2);
    Pump(50);

    Check(QStringLiteral("D-01 /favorite_folder 401 -> SessionExpired 且 OpReady(false)"),
          sessionExpired && opDone && !opOk && !opErr.isEmpty(), opErr);
    Check(QStringLiteral("D-01 /favorite_folder 401 不轮换域名（A=1 B=0）且清空 AVS/uid"),
          a.CountPath("/favorite_folder") == 1 && b.Count() == 0 && api.Avs().isEmpty()
              && api.Uid() == 0 && api.Domain() == a.HostPort(),
          QStringLiteral("A=%1 B=%2 avs=%3")
              .arg(a.CountPath("/favorite_folder")).arg(b.Count())
              .arg(QString::fromLatin1(api.Avs())));
}

void TestChapterEmptyImagesRotates()
{
    LocalHttpsServer a([](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/chapter") {
            r.body = EnvelopeBody(
                QByteArrayLiteral(R"({"id":"9001","name":"ch","series":[],"images":[]})"), req);
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    LocalHttpsServer b([](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/chapter") {
            r.body = EnvelopeBody(
                QByteArrayLiteral(
                    R"({"id":"9001","name":"ch","series":[{"id":"9001","name":"ch","sort":"1"}],)"
                    R"("images":["00001.webp","00002.webp"]})"),
                req);
        } else if (RequestPath(req) == "/chapter_view_template") {
            r.contentType = QByteArrayLiteral("text/html");
            r.body = QByteArrayLiteral(
                "<html><script>var scramble_id = 220981;</script></html>");
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 空 images 本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({QStringLiteral("127.0.0.1:1")});

    bool done = false;
    bool ok = false;
    JmChapterDetail ch;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::ChapterReady,
        [&](bool readyOk, const JmChapterDetail &c2, const QString &e) {
            done = true;
            ok = readyOk;
            ch = c2;
            err = e;
        });
    api.FetchChapter(QStringLiteral("9001"));
    WaitFor(10000, [&] { return done; });
    QObject::disconnect(c);

    Check(QStringLiteral("D-01 空 images：域 A 空 -> 域 B 非空重试成功"),
          done && ok && ch.id == QStringLiteral("9001") && ch.images.size() == 2
              && ch.images.at(0).endsWith(QStringLiteral("/media/photos/9001/00001.webp"))
              && ch.images.at(1).endsWith(QStringLiteral("/media/photos/9001/00002.webp"))
              && ch.scrambleId == QStringLiteral("220981"),
          QStringLiteral("ok=%1 err=%2 pages=%3 scramble=%4")
              .arg(ok).arg(err).arg(ch.images.size()).arg(ch.scrambleId));
    Check(QStringLiteral("D-01 空 images：域 A /chapter=1、域 B /chapter=1 且轮换到 B"),
          a.CountPath("/chapter") == 1 && b.CountPath("/chapter") == 1
              && a.CountPath("/chapter_view_template") == 0
              && b.CountPath("/chapter_view_template") == 1
              && api.Domain() == b.HostPort(),
          QStringLiteral("A/ch=%1 B/ch=%2 B/view=%3 domain=%4")
              .arg(a.CountPath("/chapter")).arg(b.CountPath("/chapter"))
              .arg(b.CountPath("/chapter_view_template")).arg(api.Domain()));
}

void TestChapterEmptyImagesTwiceFails()
{
    auto emptyReply = [](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/chapter") {
            r.body = EnvelopeBody(
                QByteArrayLiteral(R"({"id":"9002","name":"empty","series":[],"images":[]})"), req);
        } else if (RequestPath(req) == "/chapter_view_template") {
            r.contentType = QByteArrayLiteral("text/html");
            r.body = QByteArrayLiteral("var scramble_id = 220980;");
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    };
    LocalHttpsServer a(emptyReply);
    LocalHttpsServer b(emptyReply);
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 二次空 images 本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({QStringLiteral("127.0.0.1:1")});

    bool done = false;
    bool ok = true;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::ChapterReady,
        [&](bool readyOk, const JmChapterDetail &, const QString &e) {
            done = true;
            ok = readyOk;
            err = e;
        });
    api.FetchChapter(QStringLiteral("9002"));
    WaitFor(10000, [&] { return done; });
    QObject::disconnect(c);
    Pump(200);

    Check(QStringLiteral("D-01 两次空 images：显式失败且错误非空"),
          done && !ok && !err.isEmpty() && err.contains(QStringLiteral("没有可读页面")), err);
    Check(QStringLiteral("D-01 两次空 images：只重试一次（A/ch=1 B/ch=1，无 view_template）"),
          a.CountPath("/chapter") == 1 && b.CountPath("/chapter") == 1
              && a.CountPath("/chapter_view_template") == 0
              && b.CountPath("/chapter_view_template") == 0 && b.Count() == 1
              && api.Domain() == b.HostPort(),
          QStringLiteral("A=%1 B=%2 A/view=%3 B/view=%4")
              .arg(a.Count()).arg(b.Count()).arg(a.CountPath("/chapter_view_template"))
              .arg(b.CountPath("/chapter_view_template")));
}

void TestSettingVersionGuard()
{
    auto calls = std::make_shared<QStringList>();
    auto versions = std::make_shared<QStringList>();
    LocalHttpsServer a([calls, versions](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/setting") {
            versions->append(RequestTokenParamVersion(req));
            *calls << QString::fromLatin1(RequestPath(req));
            const QByteArray ver = calls->size() == 1 ? QByteArrayLiteral("2.1.14")
                                                      : QByteArrayLiteral("2.1.16");
            r.body = EnvelopeBody(QByteArrayLiteral("{\"jm3_version\":\"") + ver
                                      + QByteArrayLiteral("\"}"),
                                  req);
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    if (!a.Start()) {
        Check(QStringLiteral("D-01 /setting 本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort()});
    api.SetImageDomains({a.HostPort()});

    bool done = false;
    bool ok = false;
    QString ver;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::SettingReady, [&](bool readyOk, const QString &v, const QString &e) {
            done = true;
            ok = readyOk;
            ver = v;
            err = e;
        });
    api.FetchSetting();
    WaitFor(10000, [&] { return done; });
    Check(QStringLiteral("D-01 /setting jm3_version 降级(2.1.14)不覆盖 2.1.15"),
          done && ok && api.AppVersion() == QStringLiteral("2.1.15")
              && ver == QStringLiteral("2.1.15") && err.isEmpty(),
          QStringLiteral("ok=%1 appVersion=%2 ver=%3 err=%4")
              .arg(ok).arg(api.AppVersion(), ver, err));

    done = false;
    ok = false;
    ver.clear();
    err.clear();
    api.FetchSetting();
    WaitFor(10000, [&] { return done; });

    Check(QStringLiteral("D-01 /setting jm3_version 升级(2.1.16)覆盖 AppVersion"),
          done && ok && api.AppVersion() == QStringLiteral("2.1.16")
              && ver == QStringLiteral("2.1.16") && err.isEmpty(),
          QStringLiteral("ok=%1 appVersion=%2 ver=%3 err=%4")
              .arg(ok).arg(api.AppVersion(), ver, err));

    // 第三次请求才会带上更新后的 tokenparam 版本（版本覆盖发生在响应处理后）
    done = false;
    ok = false;
    ver.clear();
    err.clear();
    api.FetchSetting();
    WaitFor(10000, [&] { return done; });
    QObject::disconnect(c);

    Check(QStringLiteral("D-01 /setting tokenparam 版本随 AppVersion 更新（2.1.15 -> 2.1.16）"),
          done && ok && api.AppVersion() == QStringLiteral("2.1.16")
              && *versions
                     == QStringList({QStringLiteral("2.1.15"), QStringLiteral("2.1.15"),
                                     QStringLiteral("2.1.16")})
              && a.CountPath("/setting") == 3,
          QStringLiteral("versions=%1 count=%2")
              .arg(versions->join(QLatin1Char(','))).arg(a.CountPath("/setting")));
}

void TestFavoriteToggleRollback()
{
    auto call = std::make_shared<int>(0);
    LocalHttpsServer a([call](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (req.method == QByteArrayLiteral("POST") && RequestPath(req) == "/favorite") {
            ++(*call);
            if (*call == 1) {
                r.body = EnvelopeBody(
                    QByteArrayLiteral(R"({"status":"ok","msg":"已取消收藏","type":"remove"})"), req);
            } else {
                r.body = EnvelopeBody(
                    QByteArrayLiteral(R"({"status":"ok","msg":"已收藏","type":"add"})"), req);
            }
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    LocalHttpsServer b([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.status = 500;
        r.body = QByteArrayLiteral("domain B should not be called");
        return r;
    });
    if (!a.Start() || !b.Start()) {
        Check(QStringLiteral("D-01 toggle 回滚本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    QVector<int> attemptsPerResult;
    QVector<int> statusPerResult;
    QMetaObject::Connection cn = QObject::connect(
        &net, &NetClient::Finished, [&](const NetResult &r) {
            attemptsPerResult.append(r.attempts);
            statusPerResult.append(r.httpStatus);
        });
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({a.HostPort()});
    api.RestoreSession(QByteArrayLiteral("avs-toggle"), QStringLiteral("u"));
    api.SetUid(42);

    bool done = false;
    bool ok = true;
    QString albumId;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::FavoriteAddReady,
        [&](bool readyOk, const QString &aid, const QString &e) {
            done = true;
            ok = readyOk;
            albumId = aid;
            err = e;
        });
    api.FavoriteAdd(QStringLiteral("123"));
    WaitFor(10000, [&] { return done; });
    QObject::disconnect(c);
    QObject::disconnect(cn);
    Pump(120);

    Check(QStringLiteral("D-01 toggle 反向响应 -> FavoriteAddReady(false) 且提示已自动回滚"),
          done && !ok && albumId == QStringLiteral("123")
              && err.contains(QStringLiteral("已自动回滚"))
              && err.contains(QStringLiteral("add")) && err.contains(QStringLiteral("remove")),
          QStringLiteral("ok=%1 err=%2").arg(ok).arg(err));
    Check(QStringLiteral("D-01 toggle 反向响应 -> 服务端收到 2 次 POST /favorite 且都带 aid=123"),
          a.CountPath("/favorite") == 2 && b.Count() == 0
              && a.Requests().size() == 2
              && a.Requests().at(0).method == QByteArrayLiteral("POST")
              && a.Requests().at(1).method == QByteArrayLiteral("POST")
              && a.Requests().at(0).body == QByteArrayLiteral("aid=123")
              && a.Requests().at(1).body == QByteArrayLiteral("aid=123")
              && a.Requests().at(0).headers.value("cookie") == QByteArrayLiteral("AVS=avs-toggle")
              && api.Domain() == a.HostPort(),
          QStringLiteral("A=%1 B=%2 body0=%3 body1=%4")
              .arg(a.CountPath("/favorite")).arg(b.Count())
              .arg(QString::fromLatin1(a.Requests().value(0).body),
                   QString::fromLatin1(a.Requests().value(1).body)));
    Check(QStringLiteral("D-01 toggle 回滚两次 POST 各自 attempts=1（retries=0）"),
          attemptsPerResult == QVector<int>({1, 1})
              && statusPerResult == QVector<int>({200, 200}),
          QStringLiteral("attempts=%1 status=%2")
              .arg(attemptsPerResult.size() == 2 ? attemptsPerResult.at(0) : -1)
              .arg(statusPerResult.size() == 2 ? statusPerResult.at(1) : -1));
}

struct AlbumOutcome
{
    bool done = false;
    bool ok = false;
    JmAlbum album;
    QString error;
    int aRequests = 0;
    int bRequests = 0;
    int netAttempts = 0;
    bool sessionExpired = false;
    QString hostA;
    QString domain;
};

AlbumOutcome FetchAlbumAgainstMock(
    const std::function<MockHttpResponse(const MockHttpRequest &)> &handlerA,
    const QString &albumId)
{
    AlbumOutcome out;
    LocalHttpsServer a(handlerA);
    LocalHttpsServer b([](const MockHttpRequest &) {
        MockHttpResponse r;
        r.status = 500;
        r.body = QByteArrayLiteral("domain B should not be called");
        return r;
    });
    if (!a.Start() || !b.Start()) {
        out.error = QStringLiteral("本地 HTTPS 服务启动失败");
        return out;
    }
    out.hostA = a.HostPort();
    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort(), b.HostPort()});
    api.SetImageDomains({a.HostPort()});
    QMetaObject::Connection c1 = QObject::connect(
        &net, &NetClient::Finished, [&out](const NetResult &r) {
            out.netAttempts += r.attempts;
        });
    QMetaObject::Connection c2 = QObject::connect(
        &api, &JmApi::SessionExpired, [&out](const QString &) { out.sessionExpired = true; });
    QMetaObject::Connection c3 = QObject::connect(
        &api, &JmApi::AlbumReady,
        [&out](bool ok, const JmAlbum &album, const QString &err) {
            out.done = true;
            out.ok = ok;
            out.album = album;
            out.error = err;
        });
    api.FetchAlbum(albumId);
    WaitFor(10000, [&] { return out.done; });
    QObject::disconnect(c1);
    QObject::disconnect(c2);
    QObject::disconnect(c3);
    Pump(60);
    out.aRequests = a.Count();
    out.bRequests = b.Count();
    out.domain = api.Domain();
    return out;
}

void TestMalformedResponsesAndHttpErrors()
{
    // 1) 坏 base64（解不出密文）
    {
        const AlbumOutcome o = FetchAlbumAgainstMock(
            [](const MockHttpRequest &) {
                MockHttpResponse r;
                r.body = QByteArrayLiteral(R"({"code":200,"data":"@@@@"})");
                return r;
            },
            QStringLiteral("1"));
        Check(QStringLiteral("D-01 坏 base64 密文 -> AlbumReady(false) 且 error 非空"),
              o.done && !o.ok && !o.error.isEmpty(), o.error);
        Check(QStringLiteral("D-01 坏 base64 不轮换域名（A=1 B=0）且不误发 SessionExpired"),
              o.aRequests == 1 && o.bRequests == 0 && !o.sessionExpired
                  && o.domain == o.hostA,
              QStringLiteral("A=%1 B=%2 domain=%3").arg(o.aRequests).arg(o.bRequests)
                  .arg(o.domain));
    }
    // 2) 合法 base64/块长但 AES 解出的 padding 非法
    {
        const AlbumOutcome o = FetchAlbumAgainstMock(
            [](const MockHttpRequest &req) {
                MockHttpResponse r;
                QJsonObject obj;
                obj.insert(QStringLiteral("code"), 200);
                obj.insert(QStringLiteral("data"),
                           QString::fromLatin1(BadPaddingCipherBase64(RequestTs(req))));
                r.body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
                return r;
            },
            QStringLiteral("2"));
        Check(QStringLiteral("D-01 坏 AES 密文（非法 padding）-> AlbumReady(false) 不崩"),
              o.done && !o.ok && !o.error.isEmpty(), o.error);
        Check(QStringLiteral("D-01 坏 AES 密文不轮换域名（A=1 B=0）"),
              o.aRequests == 1 && o.bRequests == 0 && o.domain == o.hostA,
              QStringLiteral("A=%1 B=%2").arg(o.aRequests).arg(o.bRequests));
    }
    // 3) 非 JSON 明文（HTML 200 风控页）
    {
        const AlbumOutcome o = FetchAlbumAgainstMock(
            [](const MockHttpRequest &) {
                MockHttpResponse r;
                r.contentType = QByteArrayLiteral("text/html");
                r.body = QByteArrayLiteral("<html>502 Bad Gateway</html>");
                return r;
            },
            QStringLiteral("3"));
        Check(QStringLiteral("D-01 非 JSON 响应 -> AlbumReady(false) 且错误含 bad envelope"),
              o.done && !o.ok && o.error.contains(QStringLiteral("bad envelope")), o.error);
        Check(QStringLiteral("D-01 非 JSON 响应不轮换域名（A=1 B=0）"),
              o.aRequests == 1 && o.bRequests == 0 && o.domain == o.hostA,
              QStringLiteral("A=%1 B=%2").arg(o.aRequests).arg(o.bRequests));
    }
    // 4) HTTP 403 / 500：拿到响应就不换域名，也不当作会话失效
    {
        const AlbumOutcome o = FetchAlbumAgainstMock(
            [](const MockHttpRequest &) {
                MockHttpResponse r;
                r.status = 403;
                r.body = QByteArrayLiteral("forbidden");
                return r;
            },
            QStringLiteral("4"));
        Check(QStringLiteral("D-01 HTTP 403 -> AlbumReady(false) 且不轮换（A=1 B=0，无重试）"),
              o.done && !o.ok && !o.error.isEmpty() && o.aRequests == 1 && o.bRequests == 0
                  && o.netAttempts == 1 && !o.sessionExpired && o.domain == o.hostA,
              QStringLiteral("A=%1 B=%2 attempts=%3 err=%4")
                  .arg(o.aRequests).arg(o.bRequests).arg(o.netAttempts).arg(o.error));
    }
    {
        const AlbumOutcome o = FetchAlbumAgainstMock(
            [](const MockHttpRequest &) {
                MockHttpResponse r;
                r.status = 500;
                r.body = QByteArrayLiteral("server exploded");
                return r;
            },
            QStringLiteral("5"));
        Check(QStringLiteral("D-01 HTTP 500 -> AlbumReady(false) 且不轮换（A=1 B=0，无重试）"),
              o.done && !o.ok && !o.error.isEmpty() && o.aRequests == 1 && o.bRequests == 0
                  && o.netAttempts == 1 && !o.sessionExpired && o.domain == o.hostA,
              QStringLiteral("A=%1 B=%2 attempts=%3 err=%4")
                  .arg(o.aRequests).arg(o.bRequests).arg(o.netAttempts).arg(o.error));
    }
    // 5) BOM 明文端到端：解密后的明文带 UTF-8 BOM；HTTP 正文（envelope）带 BOM
    {
        auto call = std::make_shared<int>(0);
        LocalHttpsServer a([call](const MockHttpRequest &req) {
            MockHttpResponse r;
            const int n = ++(*call);
            if (n == 1) {
                const QByteArray plain = QByteArrayLiteral("\xEF\xBB\xBF")
                    + QByteArrayLiteral(
                        R"({"id":"555","name":"bom-album","series":[],"series_id":"0"})");
                r.body = EnvelopeBody(plain, req);
            } else {
                const QByteArray plain = QByteArrayLiteral(
                    R"({"id":"556","name":"bom-body","series":[],"series_id":"0"})");
                r.body = QByteArrayLiteral("\xEF\xBB\xBF") + EnvelopeBody(plain, req);
            }
            return r;
        });
        if (!a.Start()) {
            Check(QStringLiteral("D-01 BOM 本地服务启动"), false,
                  QStringLiteral("QSslServer listen 失败"));
            return;
        }
        NetClient net;
        JmApi api(&net);
        api.SetDomains({a.HostPort()});
        api.SetImageDomains({a.HostPort()});
        bool done = false;
        bool ok = false;
        JmAlbum album;
        QString err;
        QMetaObject::Connection c = QObject::connect(
            &api, &JmApi::AlbumReady, [&](bool readyOk, const JmAlbum &al, const QString &e) {
                done = true;
                ok = readyOk;
                album = al;
                err = e;
            });
        api.FetchAlbum(QStringLiteral("555"));
        WaitFor(10000, [&] { return done; });
        Check(QStringLiteral("D-01 明文 JSON 带 UTF-8 BOM -> 正确解析（StripBom 端到端）"),
              done && ok && album.id == QStringLiteral("555")
                  && album.name == QStringLiteral("bom-album"),
              QStringLiteral("ok=%1 id=%2 name=%3 err=%4")
                  .arg(ok).arg(album.id, album.name, err));

        done = false;
        ok = false;
        err.clear();
        api.FetchAlbum(QStringLiteral("556"));
        WaitFor(10000, [&] { return done; });
        QObject::disconnect(c);
        Check(QStringLiteral("D-01 envelope 正文带 UTF-8 BOM -> 正确解析"),
              done && ok && album.id == QStringLiteral("556")
                  && album.name == QStringLiteral("bom-body"),
              QStringLiteral("ok=%1 id=%2 name=%3 err=%4")
                  .arg(ok).arg(album.id, album.name, err));
    }
}

void TestTransportFailureRotatesDomain()
{
    // 取一个刚关闭的临时端口作为域 A（连接拒绝的传输层失败）。
    quint16 deadPort = 0;
    {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, 0)) {
            Check(QStringLiteral("D-01 传输失败用例取空闲端口"), false,
                  probe.errorString());
            return;
        }
        deadPort = probe.serverPort();
        probe.close();
    }
    const QString deadHost = QStringLiteral("127.0.0.1:%1").arg(deadPort);

    LocalHttpsServer b([](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/album") {
            r.body = EnvelopeBody(
                QByteArrayLiteral(
                    R"({"id":"777","name":"from-domain-B","series":[],"series_id":"0"})"),
                req);
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    if (!b.Start()) {
        Check(QStringLiteral("D-01 传输失败用例域 B 服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({deadHost, b.HostPort()});
    api.SetImageDomains({b.HostPort()});
    bool done = false;
    bool ok = false;
    JmAlbum album;
    QString err;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::AlbumReady, [&](bool readyOk, const JmAlbum &al, const QString &e) {
            done = true;
            ok = readyOk;
            album = al;
            err = e;
        });
    api.FetchAlbum(QStringLiteral("777"));
    // 死端口单次尝试在本机约 4s（QNAM 连接拒绝路径），给足 30s 避免慢机误判。
    WaitFor(30000, [&] { return done; });
    QObject::disconnect(c);

    Check(QStringLiteral("D-01 传输层失败（域 A 连接拒绝）-> 轮换域 B 并成功"),
          done && ok && album.id == QStringLiteral("777")
              && album.name == QStringLiteral("from-domain-B")
              && b.CountPath("/album") == 1 && api.Domain() == b.HostPort(),
          QStringLiteral("ok=%1 err=%2 B=%3 domain=%4")
              .arg(ok).arg(err).arg(b.CountPath("/album")).arg(api.Domain()));
    Check(QStringLiteral("D-01 传输失败轮换后请求确实落到域 B"),
          !b.Requests().isEmpty()
              && b.Requests().at(0).headers.value("tokenparam").size() > 0,
          QStringLiteral("B requests=%1").arg(b.Count()));
}

void RunLocalDomainTests()
{
    if (!g_localTlsReady) {
        Skip(QStringLiteral("D-01 本地双域名 HTTPS 行为测试"),
             g_localTlsError.isEmpty() ? QStringLiteral("TLS 初始化失败") : g_localTlsError);
        return;
    }
    // 关掉 H3 探测：本地回环只需要 HTTP/1.1+TLS，避免 UDP 探测拖慢时序。
    ProxyConfig::SetHttp3Enabled(false);
    // mock 层自检：加密 -> 产品解密必须还原原文
    {
        const QString ts = QStringLiteral("1700000000");
        const QByteArray plain = QByteArrayLiteral("{\"hello\":\"world\"}");
        const QByteArray cipher = TestAes256EcbEncrypt(Pkcs7Pad(plain),
                                                       JmCrypto::Md5Hex(ts + QString::fromLatin1(JmCrypto::kDataSecret)));
        Check(QStringLiteral("D-01 测试 AES-256-ECB 加密与产品解密互逆"),
              JmCrypto::Aes256EcbDecrypt(cipher,
                                         JmCrypto::Md5Hex(ts + QString::fromLatin1(JmCrypto::kDataSecret)))
                      == Pkcs7Pad(plain)
                  && JmCrypto::DecodeRespData(cipher.toBase64(), ts) == plain);
    }

    TestLoginRotatesOnHttp401();
    TestFavorite401NoRotate(false);
    TestFavorite401NoRotate(true);
    TestFavoriteFolderOp401();
    TestChapterEmptyImagesRotates();
    TestChapterEmptyImagesTwiceFails();
    TestSettingVersionGuard();
    TestFavoriteToggleRollback();
    TestMalformedResponsesAndHttpErrors();
    TestTransportFailureRotatesDomain();
}

// ============================================================ D-02 会话流测试
//
// 通过 JM_SESSION_FILE 把 session.ini 指到隔离临时目录，断言内存 UserSession 与
// 落盘文件内容；结束时清理环境变量与临时文件。AppVm 依赖 AppContext（本目标未
// 链接 vm_app/appcontext），所以重启探测按 JmApi + SessionStore 层验证：JmApi 的
// /favorite 成功/401 信号、Cookie 携带、以及 session.ini 的保留/恢复语义。

QString ReadTextFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(f.readAll());
}

QVariant SessionIniValue(const QString &path, const char *key)
{
    QSettings s(path, QSettings::IniFormat);
    return s.value(QString::fromLatin1(key));
}

void RemoveSessionFiles(const QString &path)
{
    QFile::remove(path);
    QFile::remove(path + QStringLiteral(".bak"));
}

void TestSession401MarkExpired(const QString &path)
{
    RemoveSessionFiles(path);
    UserState &u = UserSession::Ref();
    u = UserState();
    u.loggedIn = true;
    u.name = QStringLiteral("alice");
    u.title = QStringLiteral("Lv.5");
    u.coins = 120;
    u.level = 5;
    u.favorites = 12;
    u.favoritesMax = 500;
    u.exp = 345;
    u.nextExp = 500;
    u.avs = QStringLiteral("avs-keep-001");
    u.uid = 987654;
    u.signedToday = true;
    u.proxy = QStringLiteral("自定义线路");
    u.proxyImg = QStringLiteral("图床线路");
    u.hideWordList = QStringList{QStringLiteral("屏蔽A"), QStringLiteral("屏蔽B")};
    SessionStore::Save();
    Check(QStringLiteral("D-02 保存登录态写入 session.ini 与 .bak"),
          QFileInfo::exists(path) && QFileInfo::exists(path + QStringLiteral(".bak"))
              && SessionIniValue(path, "session/loggedIn").toBool()
              && SessionIniValue(path, "session/avs").toString()
                     == QStringLiteral("avs-keep-001"),
          path);

    const QString reason = QStringLiteral("登录已失效，请重新登录");
    SessionStore::MarkExpired(reason);
    Check(QStringLiteral("D-02 401 MarkExpired：内存未登录但保留 AVS/uid 与失效原因"),
          !UserSession::User().loggedIn
              && UserSession::User().avs == QStringLiteral("avs-keep-001")
              && UserSession::User().uid == 987654
              && UserSession::User().expiredReason == reason,
          QStringLiteral("loggedIn=%1 avs=%2 reason=%3")
              .arg(UserSession::User().loggedIn)
              .arg(UserSession::User().avs, UserSession::User().expiredReason));
    Check(QStringLiteral("D-02 401 MarkExpired：session.ini loggedIn=false 且保留 avs/uid"),
          !SessionIniValue(path, "session/loggedIn").toBool()
              && SessionIniValue(path, "session/avs").toString()
                     == QStringLiteral("avs-keep-001")
              && SessionIniValue(path, "session/uid").toLongLong() == 987654,
          QStringLiteral("ini avs=%1 uid=%2")
              .arg(SessionIniValue(path, "session/avs").toString())
              .arg(SessionIniValue(path, "session/uid").toLongLong()));
    const QString expiredAt = SessionIniValue(path, "session/expiredAt").toString();
    Check(QStringLiteral("D-02 401 MarkExpired：落盘 expiredReason/expiredAt(ISO)"),
          SessionIniValue(path, "session/expiredReason").toString() == reason
              && !expiredAt.isEmpty()
              && QDateTime::fromString(expiredAt, Qt::ISODate).isValid(),
          QStringLiteral("reason=%1 at=%2")
              .arg(SessionIniValue(path, "session/expiredReason").toString(), expiredAt));

    // 模拟重启：清空内存后从磁盘 Load
    UserSession::Ref() = UserState();
    SessionStore::Load();
    const UserState after = UserSession::User();
    Check(QStringLiteral("D-02 401 重启后按未登录启动但读回 avs/expiredReason/expiredAt/uid"),
          !after.loggedIn && after.avs == QStringLiteral("avs-keep-001")
              && after.expiredReason == reason && after.expiredAt == expiredAt
              && after.uid == 987654,
          QStringLiteral("loggedIn=%1 avs=%2 reason=%3 at=%4")
              .arg(after.loggedIn).arg(after.avs, after.expiredReason, after.expiredAt));
    Check(QStringLiteral("D-02 401 重启后保留展示字段与本地偏好"),
          after.name == QStringLiteral("alice") && after.title == QStringLiteral("Lv.5")
              && after.coins == 120 && after.proxy == QStringLiteral("自定义线路")
              && after.proxyImg == QStringLiteral("图床线路")
              && after.hideWordList
                     == QStringList{QStringLiteral("屏蔽A"), QStringLiteral("屏蔽B")},
          QStringLiteral("name=%1 proxy=%2").arg(after.name, after.proxy));
}

void TestSessionBakFallback(const QString &path)
{
    RemoveSessionFiles(path);
    UserState &u = UserSession::Ref();
    u = UserState();
    u.loggedIn = true;
    u.name = QStringLiteral("bob");
    u.avs = QStringLiteral("avs-bak-777");
    u.uid = 777;
    u.proxy = QStringLiteral("线路X");
    u.hideWordList = QStringList{QStringLiteral("词1")};
    SessionStore::Save();
    QFile::remove(path);
    Check(QStringLiteral("D-02 .bak 回退前置：主文件已删且 .bak 存在"),
          !QFileInfo::exists(path) && QFileInfo::exists(path + QStringLiteral(".bak")));
    UserSession::Ref() = UserState();
    SessionStore::Load();
    const UserState after = UserSession::User();
    Check(QStringLiteral("D-02 主会话文件缺失时回退 .bak 恢复登录态"),
          after.loggedIn && after.avs == QStringLiteral("avs-bak-777")
              && after.name == QStringLiteral("bob") && after.uid == 777,
          QStringLiteral("loggedIn=%1 avs=%2").arg(after.loggedIn).arg(after.avs));
    Check(QStringLiteral("D-02 .bak 回退同时保留本地偏好"),
          after.proxy == QStringLiteral("线路X")
              && after.hideWordList == QStringList{QStringLiteral("词1")},
          after.proxy);
}

void TestLogoutClearsAvsAndDailyQuota(const QString &path)
{
    RemoveSessionFiles(path);
    UserState &u = UserSession::Ref();
    u = UserState();
    u.loggedIn = true;
    u.name = QStringLiteral("alice");
    u.title = QStringLiteral("Lv.5");
    u.coins = 120;
    u.level = 5;
    u.favorites = 12;
    u.favoritesMax = 500;
    u.exp = 345;
    u.nextExp = 500;
    u.avs = QStringLiteral("avs-logout-001");
    u.uid = 987654;
    u.signedToday = true;
    u.proxy = QStringLiteral("线路A");
    u.proxyImg = QStringLiteral("图床B");
    u.hideWordList = QStringList{QStringLiteral("屏蔽词1"), QStringLiteral("屏蔽词2")};
    SessionStore::Save();

    if (!g_localTlsReady) {
        Skip(QStringLiteral("D-02 logout 签到额度（本地 HTTPS mock）"), g_localTlsError);
        return;
    }
    const int today = QDate::currentDate().day();
    auto dailyRequestOk = std::make_shared<bool>(false);
    LocalHttpsServer a([today, dailyRequestOk](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/daily") {
            *dailyRequestOk =
                req.target.contains("user_id=987654")
                && req.headers.value("cookie") == QByteArrayLiteral("AVS=avs-logout-001");
            const QByteArray plain = QByteArrayLiteral(
                "{\"daily_id\":7,\"makeup_limit\":5,\"makeup_used\":2,\"record\":[[{\"date\":\"")
                + QByteArray::number(today)
                + QByteArrayLiteral("\",\"signed\":true}]]}");
            r.body = EnvelopeBody(plain, req);
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    if (!a.Start()) {
        Check(QStringLiteral("D-02 /daily 本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort()});
    api.SetImageDomains({a.HostPort()});
    api.RestoreSession(u.avs.toLatin1(), u.name);
    api.SetUid(u.uid);

    bool dailyDone = false;
    bool dailyOk = false;
    bool dailySigned = false;
    bool detailDone = false;
    bool detailOk = false;
    QMetaObject::Connection c1 = QObject::connect(
        &api, &JmApi::DailyReady,
        [&](bool ok, bool signedToday, int, const QString &, const QString &) {
            dailyDone = true;
            dailyOk = ok;
            dailySigned = signedToday;
        });
    QMetaObject::Connection c2 = QObject::connect(
        &api, &JmApi::DailyDetailReady,
        [&](bool ok, int, int, int, const QMap<int, bool> &, const QString &) {
            detailDone = true;
            detailOk = ok;
        });
    api.FetchDailySign();
    WaitFor(10000, [&] { return dailyDone && detailDone; });
    QObject::disconnect(c1);
    QObject::disconnect(c2);

    Check(QStringLiteral("D-02 签到信息拉取填充额度/记录"),
          dailyDone && dailyOk && dailySigned && detailDone && detailOk
              && api.SignedToday() && api.MakeupLimit() == 5 && api.MakeupUsed() == 2
              && api.SignRecord().value(today) == true && *dailyRequestOk,
          QStringLiteral("ok=%1 signed=%2 limit=%3 used=%4 rec=%5 reqOk=%6")
              .arg(dailyOk).arg(dailySigned).arg(api.MakeupLimit()).arg(api.MakeupUsed())
              .arg(api.SignRecord().size()).arg(*dailyRequestOk));

    // 退出登录：JmApi::ClearSession + SessionStore::Clear（与 AppVm::logout 相同动作）
    api.ClearSession();
    SessionStore::Clear();

    Check(QStringLiteral("D-02 logout 清空 JmApi 凭证/uid/签到额度与记录"),
          !api.LoggedIn() && api.Avs().isEmpty() && api.Uid() == 0 && !api.SignedToday()
              && api.MakeupLimit() == 0 && api.MakeupUsed() == 0
              && api.SignRecord().isEmpty(),
          QStringLiteral("avs=%1 uid=%2 signed=%3 limit=%4 used=%5 rec=%6")
              .arg(QString::fromLatin1(api.Avs())).arg(api.Uid()).arg(api.SignedToday())
              .arg(api.MakeupLimit()).arg(api.MakeupUsed()).arg(api.SignRecord().size()));

    const UserState mem = UserSession::User();
    Check(QStringLiteral("D-02 logout 清空内存账号字段与失效标记"),
          !mem.loggedIn && mem.avs.isEmpty() && mem.uid == 0 && mem.name.isEmpty()
              && mem.title.isEmpty() && mem.coins == 0 && mem.level == 0 && !mem.signedToday
              && mem.expiredReason.isEmpty() && mem.expiredAt.isEmpty(),
          QStringLiteral("loggedIn=%1 avs=%2 uid=%3 name=%4")
              .arg(mem.loggedIn).arg(mem.avs).arg(mem.uid).arg(mem.name));
    Check(QStringLiteral("D-02 logout 保留内存本地偏好（proxy/图床/屏蔽词）"),
          mem.proxy == QStringLiteral("线路A") && mem.proxyImg == QStringLiteral("图床B")
              && mem.hideWordList
                     == QStringList{QStringLiteral("屏蔽词1"), QStringLiteral("屏蔽词2")},
          QStringLiteral("proxy=%1 img=%2 words=%3")
              .arg(mem.proxy, mem.proxyImg).arg(mem.hideWordList.join(QLatin1Char(','))));

    const QStringList savedWords = SessionIniValue(path, "user/hideWords").toStringList();
    Check(QStringLiteral("D-02 logout 落盘清空 avs/uid/loggedIn/signedToday"),
          !SessionIniValue(path, "session/loggedIn").toBool()
              && SessionIniValue(path, "session/avs").toString().isEmpty()
              && SessionIniValue(path, "session/uid").toLongLong() == 0
              && !SessionIniValue(path, "session/signedToday").toBool()
              && SessionIniValue(path, "session/expiredReason").toString().isEmpty()
              && SessionIniValue(path, "session/expiredAt").toString().isEmpty(),
          QStringLiteral("avs=[%1] uid=%2")
              .arg(SessionIniValue(path, "session/avs").toString())
              .arg(SessionIniValue(path, "session/uid").toLongLong()));
    Check(QStringLiteral("D-02 logout 落盘保留 proxy/proxyImg/hideWords"),
          SessionIniValue(path, "user/proxy").toString() == QStringLiteral("线路A")
              && SessionIniValue(path, "user/proxyImg").toString() == QStringLiteral("图床B")
              && savedWords.contains(QStringLiteral("屏蔽词1"))
              && savedWords.contains(QStringLiteral("屏蔽词2")),
          QStringLiteral("proxy=%1 img=%2 words=%3")
              .arg(SessionIniValue(path, "user/proxy").toString(),
                   SessionIniValue(path, "user/proxyImg").toString(),
                   savedWords.join(QLatin1Char(','))));
    Check(QStringLiteral("D-02 logout 后 session.ini 与 .bak 无旧 AVS 残留"),
          !ReadTextFile(path).contains(QStringLiteral("avs-logout-001"))
              && !ReadTextFile(path + QStringLiteral(".bak"))
                      .contains(QStringLiteral("avs-logout-001")));

    UserSession::Ref() = UserState();
    SessionStore::Load();
    const UserState after = UserSession::User();
    Check(QStringLiteral("D-02 logout 重启后仍未登录且本地偏好读回"),
          !after.loggedIn && after.avs.isEmpty() && after.uid == 0
              && after.proxy == QStringLiteral("线路A")
              && after.hideWordList
                     == QStringList{QStringLiteral("屏蔽词1"), QStringLiteral("屏蔽词2")},
          QStringLiteral("loggedIn=%1 avs=%2 proxy=%3")
              .arg(after.loggedIn).arg(after.avs, after.proxy));
}

void TestAccountSwitchCredentials(const QString &path)
{
    if (!g_localTlsReady) {
        Skip(QStringLiteral("D-02 账号切换不串凭证（本地 HTTPS mock）"), g_localTlsError);
        return;
    }
    RemoveSessionFiles(path);
    UserState &u = UserSession::Ref();
    u = UserState();
    u.loggedIn = true;
    u.name = QStringLiteral("oldacc");
    u.avs = QStringLiteral("avs-old-111");
    u.uid = 111;
    u.title = QStringLiteral("old");
    SessionStore::Save();

    auto seenCookie = std::make_shared<QString>();
    LocalHttpsServer a([seenCookie](const MockHttpRequest &req) {
        MockHttpResponse r;
        if (RequestPath(req) == "/favorite") {
            *seenCookie = QString::fromLatin1(req.headers.value("cookie"));
            r.body = EnvelopeBody(
                QByteArrayLiteral(
                    R"({"list":[{"id":"201","name":"N1","image":"media/albums/201_3x4.jpg"}],)"
                    R"("total":1,"folder_list":[{"FID":"1","name":"默认"}]})"),
                req);
        } else {
            r.status = 404;
            r.body = QByteArrayLiteral("not found");
        }
        return r;
    });
    if (!a.Start()) {
        Check(QStringLiteral("D-02 账号切换本地服务启动"), false,
              QStringLiteral("QSslServer listen 失败"));
        return;
    }

    NetClient net;
    JmApi api(&net);
    api.SetDomains({a.HostPort()});
    api.SetImageDomains({a.HostPort()});
    api.RestoreSession(QByteArrayLiteral("avs-old-111"), QStringLiteral("oldacc"));
    api.SetUid(111);

    // 模拟 vm_app::switchAccount 的 JmApi/SessionStore 层动作：先清旧会话再装新凭证，
    // 并把 UserSession 切到新账号后落盘（AccountStore 未链接进本目标）。
    api.ClearSession();
    api.RestoreSession(QByteArrayLiteral("avs-new-222"), QStringLiteral("newacc"));
    api.SetUid(222);
    UserState &m = UserSession::Ref();
    m = UserState();
    m.loggedIn = true;
    m.name = QStringLiteral("newacc");
    m.title = QStringLiteral("new-title");
    m.avs = QStringLiteral("avs-new-222");
    m.uid = 222;
    m.coins = 800;
    m.level = 9;
    m.favorites = 3;
    m.favoritesMax = 500;
    SessionStore::Save();
    SessionStore::ClearExpiredFlag();

    bool listDone = false;
    bool listOk = false;
    QString listErr;
    QMetaObject::Connection c = QObject::connect(
        &api, &JmApi::FavoriteFolderListReady,
        [&](bool ok, const QVector<JmComicItem> &, int, const QString &,
            const QVector<JmFavoriteFolder> &, const QString &err) {
            listDone = true;
            listOk = ok;
            listErr = err;
        });
    api.FavoriteFolder(1);
    WaitFor(10000, [&] { return listDone; });
    QObject::disconnect(c);

    Check(QStringLiteral("D-02 账号切换后请求只携带新 AVS（不串旧凭证）"),
          listDone && listOk && a.CountPath("/favorite") == 1
              && *seenCookie == QStringLiteral("AVS=avs-new-222")
              && !seenCookie->contains(QStringLiteral("avs-old-111")),
          QStringLiteral("listOk=%1 cookie=%2 err=%3").arg(listOk).arg(*seenCookie, listErr));
    Check(QStringLiteral("D-02 账号切换后 JmApi 状态为新账号"),
          api.Avs() == QByteArrayLiteral("avs-new-222") && api.Uid() == 222
              && api.UserName() == QStringLiteral("newacc") && api.LoggedIn(),
          QStringLiteral("avs=%1 uid=%2 user=%3")
              .arg(QString::fromLatin1(api.Avs())).arg(api.Uid()).arg(api.UserName()));
    Check(QStringLiteral("D-02 账号切换落盘新账号且不含旧 AVS"),
          SessionIniValue(path, "session/avs").toString() == QStringLiteral("avs-new-222")
              && SessionIniValue(path, "session/uid").toLongLong() == 222
              && SessionIniValue(path, "user/name").toString() == QStringLiteral("newacc")
              && SessionIniValue(path, "session/loggedIn").toBool()
              && !ReadTextFile(path).contains(QStringLiteral("avs-old-111"))
              && !ReadTextFile(path + QStringLiteral(".bak"))
                      .contains(QStringLiteral("avs-old-111")),
          QStringLiteral("ini avs=%1 uid=%2")
              .arg(SessionIniValue(path, "session/avs").toString())
              .arg(SessionIniValue(path, "session/uid").toLongLong()));

    UserSession::Ref() = UserState();
    SessionStore::Load();
    const UserState after = UserSession::User();
    Check(QStringLiteral("D-02 账号切换重启后读回新账号会话"),
          after.loggedIn && after.avs == QStringLiteral("avs-new-222")
              && after.uid == 222 && after.name == QStringLiteral("newacc")
              && after.coins == 800 && after.level == 9,
          QStringLiteral("loggedIn=%1 avs=%2 uid=%3 name=%4")
              .arg(after.loggedIn).arg(after.avs).arg(after.uid).arg(after.name));
}

void TestSessionRestartProbe(const QString &path)
{
    if (!g_localTlsReady) {
        Skip(QStringLiteral("D-02 重启探测（本地 HTTPS mock）"), g_localTlsError);
        return;
    }
    RemoveSessionFiles(path);
    UserState &u = UserSession::Ref();
    u = UserState();
    u.loggedIn = true;
    u.name = QStringLiteral("probeuser");
    u.title = QStringLiteral("Lv.9");
    u.coins = 88;
    u.avs = QStringLiteral("avs-probe-001");
    u.uid = 987654;
    u.proxy = QStringLiteral("线路P");
    SessionStore::Save();
    SessionStore::MarkExpired(QStringLiteral("登录已失效，请重新登录"));
    UserSession::Ref() = UserState();
    SessionStore::Load();
    Check(QStringLiteral("D-02 重启探测前置：按未登录启动但凭证与失效标记仍在"),
          !UserSession::User().loggedIn
              && UserSession::User().avs == QStringLiteral("avs-probe-001")
              && !UserSession::User().expiredReason.isEmpty(),
          QStringLiteral("loggedIn=%1 avs=%2 reason=%3")
              .arg(UserSession::User().loggedIn)
              .arg(UserSession::User().avs, UserSession::User().expiredReason));

    // ---- 成功恢复：本地 /favorite 返回合法信封列表 ----
    {
        auto requestOk = std::make_shared<bool>(false);
        LocalHttpsServer a([requestOk](const MockHttpRequest &req) {
            MockHttpResponse r;
            if (RequestPath(req) == "/favorite") {
                *requestOk = req.headers.value("cookie") == QByteArrayLiteral("AVS=avs-probe-001")
                    && req.target.contains("folder_id=0") && req.target.contains("page=1");
                r.body = EnvelopeBody(
                    QByteArrayLiteral(
                        R"({"list":[{"id":"101","name":"A1","image":"media/albums/101_3x4.jpg"}],)"
                        R"("total":1,"folder_list":[{"FID":"1","name":"默认"},)"
                        R"({"FID":"2","name":"追更"}]})"),
                    req);
            } else {
                r.status = 404;
                r.body = QByteArrayLiteral("not found");
            }
            return r;
        });
        if (!a.Start()) {
            Check(QStringLiteral("D-02 探测成功用例本地服务启动"), false,
                  QStringLiteral("QSslServer listen 失败"));
            return;
        }
        NetClient net;
        JmApi api(&net);
        api.SetDomains({a.HostPort()});
        api.SetImageDomains({a.HostPort()});
        const UserState loaded = UserSession::User();
        api.RestoreSession(loaded.avs.toLatin1(), loaded.name);
        api.SetUid(loaded.uid);

        bool sessionExpired = false;
        bool listDone = false;
        bool listOk = false;
        QString folderId;
        QVector<JmComicItem> items;
        QVector<JmFavoriteFolder> folders;
        QString listErr;
        bool favDone = false;
        bool favOk = false;
        QMetaObject::Connection c1 = QObject::connect(
            &api, &JmApi::SessionExpired, [&](const QString &) { sessionExpired = true; });
        QMetaObject::Connection c2 = QObject::connect(
            &api, &JmApi::FavoriteFolderListReady,
            [&](bool ok, const QVector<JmComicItem> &its, int, const QString &fid,
                const QVector<JmFavoriteFolder> &flds, const QString &err) {
                listDone = true;
                listOk = ok;
                folderId = fid;
                items = its;
                folders = flds;
                listErr = err;
            });
        QMetaObject::Connection c3 = QObject::connect(
            &api, &JmApi::FavoriteReady,
            [&](bool ok, const QVector<JmComicItem> &, int, const QString &) {
                favDone = true;
                favOk = ok;
            });
        api.FavoriteFolder(1);
        WaitFor(10000, [&] { return listDone && favDone; });
        QObject::disconnect(c1);
        QObject::disconnect(c2);
        QObject::disconnect(c3);

        Check(QStringLiteral("D-02 重启探测成功：FavoriteFolderListReady(ok=true) 列表/收藏夹解析"),
              listDone && listOk && favDone && favOk && !sessionExpired
                  && folderId == QStringLiteral("0") && items.size() == 1
                  && items.at(0).id == QStringLiteral("101") && folders.size() == 2
                  && folders.at(0).id == QStringLiteral("1")
                  && folders.at(0).name == QStringLiteral("默认")
                  && folders.at(1).id == QStringLiteral("2")
                  && folders.at(1).name == QStringLiteral("追更"),
              QStringLiteral("ok=%1 err=%2 items=%3 folders=%4")
                  .arg(listOk).arg(listErr).arg(items.size()).arg(folders.size()));
        Check(QStringLiteral("D-02 重启探测请求带保留的 AVS Cookie 且只打域 A"),
              *requestOk && a.CountPath("/favorite") == 1 && a.Count() == 1,
              QStringLiteral("reqOk=%1 count=%2").arg(*requestOk).arg(a.Count()));

        // 模拟 AppVm 成功恢复动作：写回 loggedIn=true、清失效标记并落盘，
        // 再重启验证持久化状态（appcontext/vm_app 未链接，本层用 SessionStore API 验证）。
        UserState &live = UserSession::Ref();
        live.loggedIn = true;
        live.expiredReason.clear();
        live.expiredAt.clear();
        SessionStore::Save();
        SessionStore::ClearExpiredFlag();
        UserSession::Ref() = UserState();
        SessionStore::Load();
        const UserState restored = UserSession::User();
        Check(QStringLiteral("D-02 探测成功后 SessionStore 恢复已登录并清失效标记"),
              restored.loggedIn && restored.avs == QStringLiteral("avs-probe-001")
                  && restored.uid == 987654
                  && restored.expiredReason.isEmpty() && restored.expiredAt.isEmpty()
                  && SessionIniValue(path, "session/expiredReason").toString().isEmpty(),
              QStringLiteral("loggedIn=%1 avs=%2 reason=%3")
                  .arg(restored.loggedIn)
                  .arg(restored.avs, restored.expiredReason));
    }

    // ---- 失败保持未登录：本地 /favorite 返回 envelope code 401 ----
    {
        RemoveSessionFiles(path);
        UserState &f = UserSession::Ref();
        f = UserState();
        f.loggedIn = true;
        f.name = QStringLiteral("probeuser");
        f.avs = QStringLiteral("avs-probe-002");
        f.uid = 987654;
        SessionStore::Save();
        SessionStore::MarkExpired(QStringLiteral("登录已失效，请重新登录"));
        UserSession::Ref() = UserState();
        SessionStore::Load();

        LocalHttpsServer a([](const MockHttpRequest &) {
            MockHttpResponse r;
            r.body = ErrorEnvelopeBody(401, QStringLiteral("please login first"));
            return r;
        });
        if (!a.Start()) {
            Check(QStringLiteral("D-02 探测失败用例本地服务启动"), false,
                  QStringLiteral("QSslServer listen 失败"));
            return;
        }
        NetClient net;
        JmApi api(&net);
        api.SetDomains({a.HostPort()});
        api.SetImageDomains({a.HostPort()});
        const UserState loaded = UserSession::User();
        api.RestoreSession(loaded.avs.toLatin1(), loaded.name);
        api.SetUid(loaded.uid);

        int sessionExpiredCount = 0;
        QString expiredMsg;
        bool listDone = false;
        bool listOk = true;
        QString listErr;
        QMetaObject::Connection c1 = QObject::connect(
            &api, &JmApi::SessionExpired, [&](const QString &msg) {
                ++sessionExpiredCount;
                expiredMsg = msg;
                // 镜像 AppVm::Wire 的 SessionExpired 处理（保留凭证、仅标记失效）
                SessionStore::MarkExpired(msg);
                UserSession::Ref().loggedIn = false;
            });
        QMetaObject::Connection c2 = QObject::connect(
            &api, &JmApi::FavoriteFolderListReady,
            [&](bool ok, const QVector<JmComicItem> &, int, const QString &,
                const QVector<JmFavoriteFolder> &, const QString &err) {
                listDone = true;
                listOk = ok;
                listErr = err;
            });
        api.FavoriteFolder(1);
        WaitFor(10000, [&] { return listDone; });
        QObject::disconnect(c1);
        QObject::disconnect(c2);

        Check(QStringLiteral("D-02 重启探测失败(401)：SessionExpired 且 FavoriteFolderListReady(false)"),
              listDone && !listOk && !listErr.isEmpty() && sessionExpiredCount == 1
                  && expiredMsg == QStringLiteral("登录已失效，请重新登录"),
              QStringLiteral("done=%1 ok=%2 err=%3 expired=%4")
                  .arg(listDone).arg(listOk).arg(listErr).arg(sessionExpiredCount));
        Check(QStringLiteral("D-02 重启探测失败(401)：JmApi 清内存凭证但 SessionStore 保留 AVS 且维持未登录"),
              api.Avs().isEmpty() && api.Uid() == 0 && !UserSession::User().loggedIn
                  && UserSession::User().avs == QStringLiteral("avs-probe-002")
                  && !SessionIniValue(path, "session/loggedIn").toBool()
                  && SessionIniValue(path, "session/avs").toString()
                         == QStringLiteral("avs-probe-002")
                  && !SessionIniValue(path, "session/expiredReason").toString().isEmpty()
                  && QDateTime::fromString(
                         SessionIniValue(path, "session/expiredAt").toString(), Qt::ISODate)
                         .isValid()
                  && a.CountPath("/favorite") == 1,
              QStringLiteral("apiAvs=%1 userLoggedIn=%2 iniAvs=%3 iniReason=%4")
                  .arg(QString::fromLatin1(api.Avs()))
                  .arg(UserSession::User().loggedIn)
                  .arg(SessionIniValue(path, "session/avs").toString(),
                       SessionIniValue(path, "session/expiredReason").toString()));

        UserSession::Ref() = UserState();
        SessionStore::Load();
        const UserState after = UserSession::User();
        Check(QStringLiteral("D-02 重启探测失败后再次重启：仍按未登录启动且保留凭证"),
              !after.loggedIn && after.avs == QStringLiteral("avs-probe-002")
                  && after.expiredReason == expiredMsg && !after.expiredAt.isEmpty(),
              QStringLiteral("loggedIn=%1 avs=%2 reason=%3")
                  .arg(after.loggedIn).arg(after.avs, after.expiredReason));
    }

    // ---- 网络传输失败：不当作会话失效，不触发 SessionExpired，保留凭证 ----
    {
        RemoveSessionFiles(path);
        UserState &f = UserSession::Ref();
        f = UserState();
        f.loggedIn = true;
        f.avs = QStringLiteral("avs-probe-003");
        f.uid = 987654;
        SessionStore::Save();
        SessionStore::MarkExpired(QStringLiteral("登录已失效，请重新登录"));
        UserSession::Ref() = UserState();
        SessionStore::Load();

        quint16 deadPort = 0;
        {
            QTcpServer probe;
            if (!probe.listen(QHostAddress::LocalHost, 0)) {
                Check(QStringLiteral("D-02 探测传输失败用例取空闲端口"), false,
                      probe.errorString());
                return;
            }
            deadPort = probe.serverPort();
            probe.close();
        }
        NetClient net;
        JmApi api(&net);
        api.SetDomains({QStringLiteral("127.0.0.1:%1").arg(deadPort)});
        api.SetImageDomains({QStringLiteral("127.0.0.1:%1").arg(deadPort)});
        const UserState loaded = UserSession::User();
        api.RestoreSession(loaded.avs.toLatin1(), loaded.name);
        api.SetUid(loaded.uid);

        int sessionExpiredCount = 0;
        bool listDone = false;
        bool listOk = true;
        QString listErr;
        QMetaObject::Connection c1 = QObject::connect(
            &api, &JmApi::SessionExpired, [&](const QString &) { ++sessionExpiredCount; });
        QMetaObject::Connection c2 = QObject::connect(
            &api, &JmApi::FavoriteFolderListReady,
            [&](bool ok, const QVector<JmComicItem> &, int, const QString &,
                const QVector<JmFavoriteFolder> &, const QString &err) {
                listDone = true;
                listOk = ok;
                listErr = err;
            });
        api.FavoriteFolder(1);
        WaitFor(30000, [&] { return listDone; });
        QObject::disconnect(c1);
        QObject::disconnect(c2);

        Check(QStringLiteral("D-02 重启探测传输失败：FavoriteFolderListReady(false) 且不发 SessionExpired"),
              listDone && !listOk && !listErr.isEmpty() && sessionExpiredCount == 0,
              QStringLiteral("done=%1 ok=%2 err=%3 expired=%4")
                  .arg(listDone).arg(listOk).arg(listErr).arg(sessionExpiredCount));
        Check(QStringLiteral("D-02 重启探测传输失败：JmApi 保留凭证且会话仍按未登录"),
              api.Avs() == QByteArrayLiteral("avs-probe-003") && api.LoggedIn()
                  && !UserSession::User().loggedIn
                  && UserSession::User().avs == QStringLiteral("avs-probe-003")
                  && SessionIniValue(path, "session/avs").toString()
                         == QStringLiteral("avs-probe-003"),
              QStringLiteral("apiAvs=%1 userLoggedIn=%2")
                  .arg(QString::fromLatin1(api.Avs()))
                  .arg(UserSession::User().loggedIn));
    }
}

void RunSessionFlow(const QString &sessionPath)
{
    ProxyConfig::SetHttp3Enabled(false);
    qputenv("JM_SESSION_FILE", sessionPath.toUtf8());
    RemoveSessionFiles(sessionPath);
    Check(QStringLiteral("D-02 JM_SESSION_FILE 覆盖 session.ini 路径"),
          QDir::cleanPath(SessionStore::Path()) == QDir::cleanPath(sessionPath),
          QStringLiteral("got=%1 want=%2").arg(SessionStore::Path(), sessionPath));

    TestSession401MarkExpired(sessionPath);
    TestSessionBakFallback(sessionPath);
    TestLogoutClearsAvsAndDailyQuota(sessionPath);
    TestAccountSwitchCredentials(sessionPath);
    TestSessionRestartProbe(sessionPath);

    UserSession::Ref() = UserState();
    RemoveSessionFiles(sessionPath);
    qunsetenv("JM_SESSION_FILE");
}

int RunLive()
{
    NetClient net;
    JmApi api(&net);
    api.SetDomains(JmApi::DefaultDomains());
    api.SetImageDomains(JmApi::DefaultImageDomains());

    // 1) /setting：tokenparam 已用 2.1.15；服务端返回的 jm3_version 覆盖 appVersion。
    bool settingDone = false;
    bool settingOk = false;
    QString settingVer;
    QString settingErr;
    QMetaObject::Connection cs = QObject::connect(
        &api, &JmApi::SettingReady,
        [&](bool ok, const QString &ver, const QString &err) {
            settingDone = true;
            settingOk = ok;
            settingVer = ver;
            settingErr = err;
        });
    api.FetchSetting();
    WaitFor(30000, [&] { return settingDone; });
    QObject::disconnect(cs);
    Check(QStringLiteral("live /setting ok"), settingDone && settingOk,
          QStringLiteral("done=%1 err=%2").arg(settingDone).arg(settingErr));
    Check(QStringLiteral("live jm3_version non-empty"), !settingVer.trimmed().isEmpty(),
          settingVer);
    std::printf("       appVersion=%s\n", qPrintable(api.AppVersion()));
    Check(QStringLiteral("live appVersion not downgraded"),
          api.AppVersion().startsWith(QStringLiteral("2.1")), api.AppVersion());

    // 2) JM 前缀 + 单章节本子：FetchAlbum("JM1471982") 必须归一化后拿到 1471982。
    bool albumDone = false;
    bool albumOk = false;
    JmAlbum album;
    QString albumErr;
    QMetaObject::Connection ca = QObject::connect(
        &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
            albumDone = true;
            albumOk = ok;
            album = a;
            albumErr = err;
        });
    api.FetchAlbum(QStringLiteral("JM1471982"));
    WaitFor(30000, [&] { return albumDone; });
    QObject::disconnect(ca);
    Check(QStringLiteral("live /album JM1471982 ok"), albumDone && albumOk, albumErr);
    Check(QStringLiteral("live album id normalized"), album.id == QStringLiteral("1471982"),
          album.id);
    Check(QStringLiteral("live album has chapters"), !album.chapters.isEmpty(),
          QString::number(album.chapters.size()));
    std::printf("       album='%s' liked=%d series_id=%s chapters=%d\n", qPrintable(album.name),
                int(album.liked), qPrintable(album.seriesId), int(album.chapters.size()));

    // 3) 章节页图 + scramble：真网跑通空图片列表的换域名重试路径（正常情况首发即成功）。
    bool chapterDone = false;
    bool chapterOk = false;
    JmChapterDetail chapter;
    QString chapterErr;
    QMetaObject::Connection cc = QObject::connect(
        &api, &JmApi::ChapterReady,
        [&](bool ok, const JmChapterDetail &c, const QString &err) {
            chapterDone = true;
            chapterOk = ok;
            chapter = c;
            chapterErr = err;
        });
    api.FetchChapter(QStringLiteral("313833"));
    WaitFor(30000, [&] { return chapterDone; });
    QObject::disconnect(cc);
    Check(QStringLiteral("live /chapter ok"), chapterDone && chapterOk, chapterErr);
    Check(QStringLiteral("live chapter images > 0"), !chapter.images.isEmpty(),
          QString::number(chapter.images.size()));
    Check(QStringLiteral("live chapter scramble id"), !chapter.scrambleId.isEmpty(),
          chapter.scrambleId);
    std::printf("       chapter=%s pages=%d scramble=%s\n", qPrintable(chapter.name),
                int(chapter.images.size()), qPrintable(chapter.scrambleId));

    // 4) allow_redirect：313833 是上面那一章的 ID。若 /album 把它识别为章节，
    //    series_id 就是父本子，FetchAlbum 应已自动重定向（album.id != 313833）。
    bool redirDone = false;
    bool redirOk = false;
    JmAlbum redir;
    QString redirErr;
    QMetaObject::Connection cr = QObject::connect(
        &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
            redirDone = true;
            redirOk = ok;
            redir = a;
            redirErr = err;
        });
    api.FetchAlbum(QStringLiteral("313833"));
    WaitFor(30000, [&] { return redirDone; });
    QObject::disconnect(cr);
    Check(QStringLiteral("live /album 313833 ok"), redirDone && redirOk, redirErr);
    std::printf("       redir probe: requested=313833 id=%s series_id=%s chapters=%d\n",
                qPrintable(redir.id), qPrintable(redir.seriesId), int(redir.chapters.size()));
    Check(QStringLiteral("live redirect resolved (id==series_id or series_id==0)"),
          redir.seriesId.trimmed().isEmpty() || redir.seriesId == QLatin1String("0")
              || redir.id == redir.seriesId,
          QStringLiteral("id=%1 series=%2").arg(redir.id, redir.seriesId));

    // 5) 真正拿一个章节 ID 验证 allow_redirect：album 313833 的 series 里的
    //    第一个与父本子不同的 id，用 /album 请求它，应被重定向回 313833。
    QString chapterId;
    for (const JmChapter &c : redir.chapters) {
        if (!c.id.isEmpty() && c.id != redir.id) {
            chapterId = c.id;
            break;
        }
    }
    if (chapterId.isEmpty()) {
        Check(QStringLiteral("live redirect probe has a chapter id"), false,
              QStringLiteral("album %1 series is empty").arg(redir.id));
    } else {
        bool rdDone = false;
        bool rdOk = false;
        JmAlbum rd;
        QString rdErr;
        QMetaObject::Connection crd = QObject::connect(
            &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
                rdDone = true;
                rdOk = ok;
                rd = a;
                rdErr = err;
            });
        api.FetchAlbum(chapterId);
        WaitFor(30000, [&] { return rdDone; });
        QObject::disconnect(crd);
        std::printf("       redirect: chapter %s -> album id=%s series_id=%s\n",
                    qPrintable(chapterId), qPrintable(rd.id), qPrintable(rd.seriesId));
        Check(QStringLiteral("live chapter id redirects to parent album"),
              rdDone && rdOk && rd.id == redir.id && rd.seriesId == redir.id,
              QStringLiteral("err=%1 got id=%2 series=%3 want id=%4")
                  .arg(rdErr, rd.id, rd.seriesId, redir.id));
    }
    return 0;
}

}  // namespace

int main(int argc, char **argv)
{
    // 配置/数据隔离：在任何 AppPaths / ProxyConfig / SessionStore 访问之前设好，
    // 确保离线用例不读写真实 ui.ini / session.ini（--live 同样受益）。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_api_parity"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);
    // 本地回环 mock 与死端口用例都不应走系统代理；TLS 证书在此注入默认配置，
    // 必须早于任何 NetClient/QNetworkAccessManager 创建。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    InitLocalTls();

    QTemporaryDir isoRoot(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("jm-host-api-parity-XXXXXX")));
    if (!isoRoot.isValid()) {
        Check(QStringLiteral("隔离临时目录创建"), false, QStringLiteral("QTemporaryDir 不可用"));
        std::printf("\n%s\n", "FAILED");
        std::printf("PASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
        return 2;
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
        std::printf("\n%s\n", "FAILED");
        std::printf("PASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
        return 2;
    }

    const bool live = app.arguments().contains(QStringLiteral("--live"));

    std::printf("== API parity (offline) ==\n");
    RunVersionConstants();
    RunNormalizeId();
    RunStripBom();
    RunImageHeaders();
    RunSignKeywords();
    RunAlbumFields();
    RunRetryBudget();
    RunLocalDomainTests();
    RunSessionFlow(QDir(isoRoot.path()).filePath(QStringLiteral("session/session.ini")));

    if (live) {
        std::printf("\n== API parity (live) ==\n");
        RunLive();
    }

    const char *verdict = g_fail != 0 ? "FAILED" : (g_skip != 0 ? "PASS (with SKIP)" : "ALL PASS");
    std::printf("\n%s\n", verdict);
    std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
    if (g_fail != 0)
        return 1;
    if (g_skip != 0)
        return 3;
    return 0;
}
