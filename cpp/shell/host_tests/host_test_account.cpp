// E2E host test for JmAccount's web-form flows.
//
// 本地 QTcpServer 按 jm_account.cpp 的真实站点契约应答：
//   GET  /signup, /lost, /confirm   -> 表单页 + Set-Cookie（可注入多 Cookie / 404）
//   POST /signup                    -> toastr success / duplicate error（可注入 500 / 200 无 toastr）
//   POST /lost                      -> toastr success / unknown email error
//   POST /confirm                   -> toastr success / bad credential error
//   GET  /captcha                   -> 图片字节 + Content-Type（可注入 404）
//
// 故障注入覆盖（D-06）：
//   * 换域名重试：主 base 传输层失败（提交被断开 / 连接被拒绝）→ 轮换到第二 base 重试 POST；
//     HTTP 4xx/5xx 说明已连上站点，不换域名；只配一个 base 时按现状不重试；
//   * 2xx 无 toastr / 结构损坏 → 按实现回退为"已提交"（不崩、不伪造 toastr 文案）；
//   * 转义引号 / 单引号 / 中文 toastr 文案完整解析并反转义，不截断、不串位；
//   * 多个 Set-Cookie 合并、无新 Set-Cookie 时保留旧会话、同名覆盖；
//   * 测试启动即隔离：Qt test mode + JM_UI_CONFIG/JM_DATA_DIR 指向临时目录，
//     域名表通过 JM_WEB_BASE 指向 127.0.0.1 本地服务（不触真实外网）。
//
// 每个检查打印 [PASS]/[FAIL]；末尾打印汇总行，退出码 0/1/3。

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <QVector>

#include <cstdio>
#include <functional>

#include "app_paths.h"
#include "jm_account.h"

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;
int g_total = 0;

void Check(const QString &name, bool ok, const QString &detail = QString())
{
    ++g_total;
    if (ok) {
        ++g_pass;
        std::printf("[PASS] %s\n", qPrintable(name));
    } else {
        ++g_fail;
        std::printf("[FAIL] %s", qPrintable(name));
        if (!detail.isEmpty())
            std::printf("  <- %s", qPrintable(detail));
        std::printf("\n");
    }
    std::fflush(stdout);
}

void PrintSummary()
{
    std::printf("\naccount E2E summary: %d passed, %d failed, %d checks\n", g_pass, g_fail, g_total);
    std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
    std::fflush(stdout);
}

int ExitCode()
{
    if (g_fail > 0)
        return 1;
    return g_skip > 0 ? 3 : 0;   // 有 SKIP（环境不足）→ ENV 3，不得 exit 0
}

QString Field(const QByteArray &body, const QString &key)
{
    const QUrlQuery q(QString::fromUtf8(body));
    return q.queryItemValue(key, QUrl::FullyDecoded);
}

QString ChineseHex(const char *hex)
{
    return QString::fromUtf8(QByteArray::fromHex(hex));
}

// 与 jm_account.cpp 内置默认域名对应：测试期间任何日志/配置里都不允许出现。
const char *kRealWebDomains[] = {
    "comic18j-jjeg.cc",
    "18comic.vip",
    "jmcomic.me",
    "18comic.tw",
    "jmcomic-zzz.org",
};

bool ContainsRealDomain(const QString &text)
{
    for (const char *d : kRealWebDomains) {
        if (text.contains(QLatin1String(d)))
            return true;
    }
    return false;
}

// 把文案编码成 JS 双引号字符串里的转义形式（服务端 Toastr 用，允许文案带引号/中文）
QByteArray JsEscape(const QString &s)
{
    QByteArray out;
    const QByteArray utf8 = s.toUtf8();
    out.reserve(utf8.size() + 8);
    for (const char c : utf8) {
        if (c == '\\' || c == '"')
            out += '\\';
        if (c == '\n') {
            out += "\\n";
            continue;
        }
        if (c == '\r') {
            out += "\\r";
            continue;
        }
        out += c;
    }
    return out;
}

QByteArray ToastrBody(bool ok, const QString &message)
{
    return QByteArray("<html><body><script>toastr['")
           + (ok ? "success" : "error") + "'](\"" + JsEscape(message)
           + "\");</script></body></html>";
}

QByteArray PngBytes()
{
    return QByteArray::fromBase64(
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
}

QStringList g_logs;

void AttachLogs(JmAccount &account)
{
    QObject::connect(&account, &JmAccount::Log, &account, [](const QString &line) {
        g_logs << line;
    });
}

bool LogsSinceContain(int from, const QString &needle)
{
    for (int i = from < 0 ? 0 : from; i < g_logs.size(); ++i) {
        if (g_logs.at(i).contains(needle))
            return true;
    }
    return false;
}

struct HttpRequest
{
    QString method;
    QString path;
    QByteArray body;
    QHash<QString, QString> headers;
};

struct QueuedReply
{
    int status = 200;
    QByteArray body;
    QByteArray contentType;
    QStringList extraHeaders;
};

class MockAccountServer : public QObject
{
public:
    bool Start()
    {
        connect(&server_, &QTcpServer::newConnection, this, &MockAccountServer::OnNewConnection);
        return server_.listen(QHostAddress::LocalHost, 0);
    }

    QString BaseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }

    int Count() const { return requests_.size(); }
    int DroppedConnections() const { return dropped_; }

    bool RequestAt(int index, HttpRequest *out) const
    {
        if (!out || index < 0 || index >= requests_.size())
            return false;
        *out = requests_.at(index);
        return true;
    }

    int PendingReplies() const
    {
        int n = 0;
        for (auto it = replies_.constBegin(); it != replies_.constEnd(); ++it)
            n += it.value().size();
        return n;
    }

    // 传输层故障注入：所有连接 accept 后立即 abort（模拟域名不可达/连接被重置）
    void SetDropAllConnections(bool drop) { dropAll_ = drop; }
    // GET 正常应答，POST 收到请求后直接 abort（模拟提交阶段连接被断开）
    void SetDropPost(bool drop) { dropPost_ = drop; }

    void EnqueueGet(const QString &path, int status, const QByteArray &body,
                    const QByteArray &contentType = QByteArray("text/html; charset=utf-8"),
                    const QStringList &extraHeaders = {})
    {
        EnqueueReply(QStringLiteral("GET"), path, status, body, contentType, extraHeaders);
    }

    void EnqueuePost(const QString &path, int status, const QByteArray &body,
                     const QByteArray &contentType = QByteArray("text/html; charset=utf-8"),
                     const QStringList &extraHeaders = {})
    {
        EnqueueReply(QStringLiteral("POST"), path, status, body, contentType, extraHeaders);
    }

private:
    void EnqueueReply(const QString &method, const QString &path, int status,
                      const QByteArray &body, const QByteArray &contentType,
                      const QStringList &extraHeaders)
    {
        QueuedReply r;
        r.status = status;
        r.body = body;
        r.contentType = contentType;
        r.extraHeaders = extraHeaders;
        replies_[method + QLatin1Char(' ') + path].append(r);
    }

    void OnNewConnection()
    {
        while (QTcpSocket *sock = server_.nextPendingConnection()) {
            if (dropAll_) {
                ++dropped_;
                sock->abort();
                sock->deleteLater();
                continue;
            }
            connect(sock, &QTcpSocket::readyRead, this, [this, sock] { OnRead(sock); });
            connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
                buffers_.remove(sock);
                sock->deleteLater();
            });
        }
    }

    void OnRead(QTcpSocket *sock)
    {
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();

        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;

        const QByteArray head = buf.left(headEnd);
        QList<QByteArray> lines = head.split('\n');
        if (lines.isEmpty()) {
            sock->abort();
            return;
        }

        const QList<QByteArray> first = lines.first().trimmed().simplified().split(' ');
        if (first.size() < 2) {
            sock->abort();
            return;
        }

        HttpRequest req;
        req.method = QString::fromLatin1(first.at(0));
        QString target = QString::fromLatin1(first.at(1));
        req.path = target.section(QLatin1Char('?'), 0, 0);

        qint64 contentLength = 0;
        for (int i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const int colon = line.indexOf(':');
            if (colon <= 0)
                continue;
            const QString key = QString::fromLatin1(line.left(colon).trimmed().toLower());
            const QString value = QString::fromUtf8(line.mid(colon + 1).trimmed());
            req.headers.insert(key, value);
            if (key == QLatin1String("content-length"))
                contentLength = line.mid(colon + 1).trimmed().toLongLong();
        }

        const int total = headEnd + 4 + int(contentLength);
        if (buf.size() < total)
            return;

        req.body = buf.mid(headEnd + 4, int(contentLength));
        buf.remove(0, total);
        buffers_.remove(sock);

        requests_.append(req);
        Handle(sock, req);
    }

    void Handle(QTcpSocket *sock, const HttpRequest &req)
    {
        // 故障注入：POST 阶段直接断开（请求已记录，但客户端拿不到任何响应字节）
        if (dropPost_ && req.method == QLatin1String("POST")) {
            sock->abort();
            return;
        }

        // 队列化的一次性应答优先于默认站点契约
        const QString key = req.method + QLatin1Char(' ') + req.path;
        auto it = replies_.find(key);
        if (it != replies_.end() && !it.value().isEmpty()) {
            const QueuedReply r = it.value().takeFirst();
            Reply(sock, r.status, r.body, r.contentType, r.extraHeaders);
            return;
        }

        if (req.method == QLatin1String("GET") && req.path == QLatin1String("/captcha")) {
            Reply(sock, 200, PngBytes(), "image/png", {"Set-Cookie: jm_sess=acct-session; Path=/"});
            return;
        }

        if (req.method == QLatin1String("GET")) {
            if (req.path == QLatin1String("/signup") || req.path == QLatin1String("/lost")
                || req.path == QLatin1String("/confirm")) {
                Reply(sock, 200, "<html><body><form method=\"post\"></form></body></html>",
                      "text/html; charset=utf-8",
                      {"Set-Cookie: jm_sess=acct-session; Path=/; HttpOnly"});
                return;
            }
            Reply(sock, 404, "not found", "text/plain");
            return;
        }

        if (req.method == QLatin1String("POST") && req.path == QLatin1String("/signup")) {
            const QString user = Field(req.body, QStringLiteral("username"));
            const bool duplicate = user == QLatin1String("taken");
            const bool valid = user == QLatin1String("alice")
                               && Field(req.body, QStringLiteral("password")) == QLatin1String("secret123")
                               && Field(req.body, QStringLiteral("email")) == QLatin1String("alice@example.com")
                               && Field(req.body, QStringLiteral("verification")) == QLatin1String("AB12")
                               && Field(req.body, QStringLiteral("password_confirm")) == QLatin1String("secret123")
                               && Field(req.body, QStringLiteral("gender")) == QLatin1String("Male")
                               && Field(req.body, QStringLiteral("age")) == QLatin1String("on")
                               && Field(req.body, QStringLiteral("terms")) == QLatin1String("on")
                               && req.body.endsWith("submit_signup=");
            if (duplicate)
                Reply(sock, 200, ToastrBody(false, QStringLiteral("Username already exists")),
                      "text/html; charset=utf-8");
            else if (valid)
                Reply(sock, 200, ToastrBody(true, QStringLiteral("Register success")),
                      "text/html; charset=utf-8");
            else
                Reply(sock, 200, ToastrBody(false, QStringLiteral("Invalid registration form")),
                      "text/html; charset=utf-8");
            return;
        }

        if (req.method == QLatin1String("POST") && req.path == QLatin1String("/lost")) {
            const QString email = Field(req.body, QStringLiteral("email"));
            const bool submitOk = Field(req.body, QStringLiteral("submit_lost"))
                                  == ChineseHex("e681a2e5bea9e5af86e7a2bc");
            if (email == QLatin1String("alice@example.com") && submitOk)
                Reply(sock, 200, ToastrBody(true, QStringLiteral("Reset mail sent")),
                      "text/html; charset=utf-8");
            else if (email == QLatin1String("unknown@example.com"))
                Reply(sock, 200, ToastrBody(false, QStringLiteral("Unknown email")),
                      "text/html; charset=utf-8");
            else
                Reply(sock, 200, ToastrBody(false, QStringLiteral("Invalid reset form")),
                      "text/html; charset=utf-8");
            return;
        }

        if (req.method == QLatin1String("POST") && req.path == QLatin1String("/confirm")) {
            const bool submitOk = Field(req.body, QStringLiteral("submit_confirm"))
                                  == ChineseHex("e799bce98081454d41494c");
            const bool valid = Field(req.body, QStringLiteral("username")) == QLatin1String("alice")
                               && Field(req.body, QStringLiteral("password")) == QLatin1String("secret123")
                               && submitOk;
            if (valid)
                Reply(sock, 200, ToastrBody(true, QStringLiteral("Verification mail sent")),
                      "text/html; charset=utf-8");
            else
                Reply(sock, 200, ToastrBody(false, QStringLiteral("Invalid username or token")),
                      "text/html; charset=utf-8");
            return;
        }

        Reply(sock, 404, "not found", "text/plain");
    }

    static const char *ReasonPhrase(int status)
    {
        switch (status) {
        case 200: return "OK";
        case 201: return "Created";
        case 302: return "Found";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 500: return "Internal Server Error";
        default: return "Status";
        }
    }

    void Reply(QTcpSocket *sock, int status, const QByteArray &body,
               const QByteArray &contentType, const QStringList &extraHeaders = {})
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;

        QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + ReasonPhrase(status)
                          + "\r\n";
        if (!contentType.isEmpty())
            head += "Content-Type: " + contentType + "\r\n";
        head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        for (const QString &h : extraHeaders)
            head += h.toUtf8() + "\r\n";
        head += "Connection: close\r\n\r\n";

        sock->write(head + body);
        sock->flush();
        sock->disconnectFromHost();
    }

    QTcpServer server_;
    QHash<QTcpSocket *, QByteArray> buffers_;
    QVector<HttpRequest> requests_;
    QHash<QString, QVector<QueuedReply>> replies_;
    bool dropAll_ = false;
    bool dropPost_ = false;
    int dropped_ = 0;
};

struct Outcome
{
    bool received = false;
    bool ok = false;
    QString message;
    QByteArray image;
    QString contentType;
    QString error;
};

QString Desc(const Outcome &o)
{
    return QStringLiteral("received=%1 ok=%2 message='%3' error='%4'")
        .arg(o.received ? QStringLiteral("yes") : QStringLiteral("no"),
             o.ok ? QStringLiteral("true") : QStringLiteral("false"), o.message, o.error);
}

Outcome RunRegister(JmAccount &account, const QString &user, const QString &email,
                    const QString &password, const QString &password2,
                    const QString &gender, const QString &captcha)
{
    Outcome o;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const auto conn = QObject::connect(
        &account, &JmAccount::RegisterFinished, &loop,
        [&](bool ok, const QString &message) {
            o.received = true;
            o.ok = ok;
            o.message = message;
            loop.quit();
        });
    account.Register(user, email, password, password2, gender, captcha);
    timer.start(20000);
    loop.exec();
    QObject::disconnect(conn);
    return o;
}

Outcome RunReset(JmAccount &account, const QString &email)
{
    Outcome o;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const auto conn = QObject::connect(
        &account, &JmAccount::ResetPasswordFinished, &loop,
        [&](bool ok, const QString &message) {
            o.received = true;
            o.ok = ok;
            o.message = message;
            loop.quit();
        });
    account.ResetPassword(email);
    timer.start(20000);
    loop.exec();
    QObject::disconnect(conn);
    return o;
}

Outcome RunResend(JmAccount &account, const QString &user, const QString &password)
{
    Outcome o;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const auto conn = QObject::connect(
        &account, &JmAccount::VerifyMailFinished, &loop,
        [&](bool ok, const QString &message) {
            o.received = true;
            o.ok = ok;
            o.message = message;
            loop.quit();
        });
    account.ResendVerifyMail(user, password);
    timer.start(20000);
    loop.exec();
    QObject::disconnect(conn);
    return o;
}

Outcome RunCaptcha(JmAccount &account)
{
    Outcome o;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const auto conn = QObject::connect(
        &account, &JmAccount::CaptchaReady, &loop,
        [&](bool ok, const QByteArray &image, const QString &contentType, const QString &error) {
            o.received = true;
            o.ok = ok;
            o.image = image;
            o.contentType = contentType;
            o.error = error;
            loop.quit();
        });
    account.FetchCaptcha();
    timer.start(20000);
    loop.exec();
    QObject::disconnect(conn);
    return o;
}

}  // namespace

int main(int argc, char *argv[])
{
    // 配置/数据隔离：必须在任何 AppPaths / QSettings / 网络对象之前生效。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_account"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    // 清掉宿主可能带入的域名覆盖，稍后显式指向本地测试服务
    qunsetenv("JM_WEB_BASE");

    QTemporaryDir isoRoot(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-host-account-XXXXXX")));
    if (!isoRoot.isValid()) {
        std::printf("[SKIP] 隔离临时目录创建失败（%s）\n", qPrintable(QDir::tempPath()));
        ++g_skip;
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

    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    Check(QStringLiteral("隔离: Qt test mode 已开启"), QStandardPaths::isTestModeEnabled());
    Check(QStringLiteral("隔离: JM_UI_CONFIG 指向临时配置目录"),
          gotCfg == QDir(cfgDir).absolutePath() && gotCfg.startsWith(tmpBase, Qt::CaseInsensitive),
          QStringLiteral("config=%1").arg(gotCfg));
    Check(QStringLiteral("隔离: JM_DATA_DIR 指向临时数据目录"),
          gotData == QDir(dataDir).absolutePath() && gotData.startsWith(tmpBase, Qt::CaseInsensitive),
          QStringLiteral("data=%1").arg(gotData));
    Check(QStringLiteral("隔离: 临时配置目录不残留真实 ui.ini"),
          QFileInfo(AppPaths::ConfigFile(QStringLiteral("ui.ini"))).absolutePath()
                  == QDir(cfgDir).absolutePath()
              && !QFileInfo::exists(AppPaths::ConfigFile(QStringLiteral("ui.ini"))),
          AppPaths::ConfigFile(QStringLiteral("ui.ini")));

    // 宿主可能配置了系统代理；本测试只连 127.0.0.1 本地服务。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    MockAccountServer server;
    MockAccountServer backup;
    if (!server.Start() || !backup.Start()) {
        Check(QStringLiteral("本地账号服务 listen 127.0.0.1"), false,
              QStringLiteral("QTcpServer::listen 失败"));
        PrintSummary();
        return ExitCode();
    }
    std::printf("local account server: %s (backup %s)\n", qPrintable(server.BaseUrl()),
                qPrintable(backup.BaseUrl()));

    // 测试接入 JM_WEB_BASE：构造 JmAccount 之前先把域名表指向本地服务，
    // 避免真实 ui.ini / 内置默认域名泄漏进测试请求。
    const QStringList envBases = {server.BaseUrl(), backup.BaseUrl()};
    qputenv("JM_WEB_BASE", envBases.join(QLatin1Char(',')).toUtf8());

    JmAccount account;
    AttachLogs(account);

    Check(QStringLiteral("JM_WEB_BASE: 域名表来自本地测试服务"), account.Bases() == envBases,
          account.Bases().join(QLatin1Char(',')));
    bool allLoopback = true;
    for (const QString &b : account.Bases())
        allLoopback = allLoopback && b.startsWith(QStringLiteral("http://127.0.0.1:"));
    Check(QStringLiteral("JM_WEB_BASE: 所有 base 均为 127.0.0.1 环回"), allLoopback,
          account.Bases().join(QLatin1Char(',')));
    Check(QStringLiteral("JM_WEB_BASE: 不含内置真实站点域名"),
          !ContainsRealDomain(account.Bases().join(QLatin1Char(','))),
          account.Bases().join(QLatin1Char(',')));
    Check(QStringLiteral("JM_WEB_BASE: 初始 CurrentBase 指向首个本地服务"),
          account.CurrentBase() == server.BaseUrl(), account.CurrentBase());

    // JM_WEB_BASE 优先级：ui.ini 里残留 webUrls 也不能盖过环境变量
    {
        const QString iniPath = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
        QFile ini(iniPath);
        const bool wrote = ini.open(QIODevice::WriteOnly)
                           && ini.write("[update]\nwebUrls=https://stale-web.invalid\n") > 0;
        ini.close();
        const QStringList bases = JmAccount::DefaultWebBases();
        Check(QStringLiteral("JM_WEB_BASE: 优先于 ui.ini update/webUrls"), wrote && bases == envBases,
              bases.join(QLatin1Char(',')));
        ini.remove();
        Check(QStringLiteral("JM_WEB_BASE: 清理临时 ui.ini"), !QFileInfo::exists(iniPath));
    }

    // JM_WEB_BASE 解析：逗号分隔、空白裁剪、忽略空项
    {
        const QByteArray saved = qgetenv("JM_WEB_BASE");
        qputenv("JM_WEB_BASE", QStringLiteral("  %1 , , %2  ")
                                   .arg(server.BaseUrl(), backup.BaseUrl())
                                   .toUtf8());
        const QStringList parsed = JmAccount::DefaultWebBases();
        Check(QStringLiteral("JM_WEB_BASE: 逗号分隔/空白裁剪/忽略空项"), parsed == envBases,
              parsed.join(QLatin1Char('|')));
        qputenv("JM_WEB_BASE", saved);
    }

    // ---- /signup success -------------------------------------------------
    int mark = server.Count();
    Outcome reg = RunRegister(account, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                              QStringLiteral("secret123"), QStringLiteral("secret123"),
                              QStringLiteral("Male"), QStringLiteral("AB12"));
    Check("signup success: signal received", reg.received, Desc(reg));
    Check("signup success: ok=true", reg.ok, Desc(reg));
    Check("signup success: message", reg.message.contains(QLatin1String("Register success")), Desc(reg));
    Check("signup success: GET then POST", server.Count() == mark + 2,
          QStringLiteral("requests=%1 expected=%2").arg(server.Count()).arg(mark + 2));

    HttpRequest pre;
    HttpRequest post;
    const bool hasPre = server.RequestAt(mark, &pre);
    const bool hasPost = server.RequestAt(mark + 1, &post);
    Check("signup success: pre-GET /signup",
          hasPre && pre.method == QLatin1String("GET") && pre.path == QLatin1String("/signup"));
    Check("signup success: POST /signup",
          hasPost && post.method == QLatin1String("POST") && post.path == QLatin1String("/signup"));
    const QByteArray expectedSignup =
        "username=alice&password=secret123&email=alice%40example.com&verification=AB12"
        "&password_confirm=secret123&gender=Male&age=on&terms=on&submit_signup=";
    Check("signup success: exact form body", hasPost && post.body == expectedSignup,
          hasPost ? QString::fromUtf8(post.body) : QStringLiteral("missing request"));
    Check("signup success: session cookie reused on POST",
          hasPost && post.headers.value(QStringLiteral("cookie")).contains(QLatin1String("jm_sess=")),
          hasPost ? post.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing request"));
    Check("signup success: Referer /signup",
          hasPost && post.headers.value(QStringLiteral("referer")).endsWith(QLatin1String("/signup")),
          hasPost ? post.headers.value(QStringLiteral("referer")) : QStringLiteral("missing request"));

    // ---- /signup duplicate ----------------------------------------------
    mark = server.Count();
    Outcome dup = RunRegister(account, QStringLiteral("taken"), QStringLiteral("taken@example.com"),
                              QStringLiteral("secret123"), QStringLiteral("secret123"),
                              QStringLiteral("Female"), QStringLiteral("ZZZ9"));
    Check("signup duplicate: signal received", dup.received, Desc(dup));
    Check("signup duplicate: failed clearly",
          dup.received && !dup.ok && dup.message.contains(QLatin1String("already exists")), Desc(dup));
    Check("signup duplicate: GET then POST", server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));

    // ---- /lost success ---------------------------------------------------
    mark = server.Count();
    Outcome lost = RunReset(account, QStringLiteral("alice@example.com"));
    Check("reset success: signal received", lost.received, Desc(lost));
    Check("reset success: ok=true", lost.ok, Desc(lost));
    Check("reset success: message", lost.message.contains(QLatin1String("Reset mail sent")), Desc(lost));
    Check("reset success: GET then POST", server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));
    HttpRequest lostPost;
    const bool hasLostPost = server.RequestAt(mark + 1, &lostPost);
    Check("reset success: POST /lost",
          hasLostPost && lostPost.method == QLatin1String("POST")
              && lostPost.path == QLatin1String("/lost"));
    Check("reset success: email field",
          hasLostPost && Field(lostPost.body, QStringLiteral("email")) == QLatin1String("alice@example.com"),
          hasLostPost ? QString::fromUtf8(lostPost.body) : QStringLiteral("missing request"));
    Check("reset success: submit_lost field",
          hasLostPost
              && Field(lostPost.body, QStringLiteral("submit_lost")) == ChineseHex("e681a2e5bea9e5af86e7a2bc"),
          hasLostPost ? Field(lostPost.body, QStringLiteral("submit_lost")) : QStringLiteral("missing request"));

    // ---- /lost unknown ---------------------------------------------------
    mark = server.Count();
    Outcome lostBad = RunReset(account, QStringLiteral("unknown@example.com"));
    Check("reset unknown email: signal received", lostBad.received, Desc(lostBad));
    Check("reset unknown email: failed clearly",
          lostBad.received && !lostBad.ok && lostBad.message.contains(QLatin1String("Unknown email")),
          Desc(lostBad));

    // ---- /confirm success ------------------------------------------------
    mark = server.Count();
    Outcome verify = RunResend(account, QStringLiteral("alice"), QStringLiteral("secret123"));
    Check("confirm success: signal received", verify.received, Desc(verify));
    Check("confirm success: ok=true", verify.ok, Desc(verify));
    Check("confirm success: message",
          verify.message.contains(QLatin1String("Verification mail sent")), Desc(verify));
    Check("confirm success: GET then POST", server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));
    HttpRequest verifyPost;
    const bool hasVerifyPost = server.RequestAt(mark + 1, &verifyPost);
    Check("confirm success: POST /confirm",
          hasVerifyPost && verifyPost.method == QLatin1String("POST")
              && verifyPost.path == QLatin1String("/confirm"));
    Check("confirm success: username/password fields",
          hasVerifyPost && Field(verifyPost.body, QStringLiteral("username")) == QLatin1String("alice")
              && Field(verifyPost.body, QStringLiteral("password")) == QLatin1String("secret123"),
          hasVerifyPost ? QString::fromUtf8(verifyPost.body) : QStringLiteral("missing request"));
    Check("confirm success: submit_confirm field",
          hasVerifyPost
              && Field(verifyPost.body, QStringLiteral("submit_confirm"))
                     == ChineseHex("e799bce98081454d41494c"),
          hasVerifyPost ? Field(verifyPost.body, QStringLiteral("submit_confirm"))
                        : QStringLiteral("missing request"));

    // ---- /confirm bad token ---------------------------------------------
    mark = server.Count();
    Outcome verifyBad = RunResend(account, QStringLiteral("alice"), QStringLiteral("wrong-token"));
    Check("confirm bad token: signal received", verifyBad.received, Desc(verifyBad));
    Check("confirm bad token: failed clearly",
          verifyBad.received && !verifyBad.ok
              && verifyBad.message.contains(QLatin1String("Invalid username or token")),
          Desc(verifyBad));

    // ---- /captcha --------------------------------------------------------
    mark = server.Count();
    Outcome captcha = RunCaptcha(account);
    Check("captcha: signal received", captcha.received, Desc(captcha));
    Check("captcha: ok=true", captcha.ok, Desc(captcha));
    Check("captcha: image non-empty", !captcha.image.isEmpty(),
          QStringLiteral("bytes=%1 error=%2").arg(captcha.image.size()).arg(captcha.error));
    Check("captcha: PNG bytes", captcha.image.startsWith(QByteArray("\x89PNG", 4)),
          QStringLiteral("bytes=%1").arg(captcha.image.size()));
    Check("captcha: Content-Type image/png",
          captcha.contentType.contains(QLatin1String("image/png"), Qt::CaseInsensitive),
          captcha.contentType);
    Check("captcha: no error", captcha.error.isEmpty(), captcha.error);
    Check("captcha: one GET /captcha", server.Count() == mark + 1,
          QStringLiteral("requests=%1").arg(server.Count()));
    HttpRequest capReq;
    const bool hasCap = server.RequestAt(mark, &capReq);
    Check("captcha: GET /captcha", hasCap && capReq.method == QLatin1String("GET")
                                      && capReq.path == QLatin1String("/captcha"));
    Check("captcha: Referer /signup",
          hasCap && capReq.headers.value(QStringLiteral("referer")).endsWith(QLatin1String("/signup")),
          hasCap ? capReq.headers.value(QStringLiteral("referer")) : QStringLiteral("missing request"));

    Check(QStringLiteral("基线流程只访问首个 base（备用 base 0 请求）"), backup.Count() == 0,
          QStringLiteral("backup=%1").arg(backup.Count()));

    // ---- 2xx 无 toastr ---------------------------------------------------
    mark = server.Count();
    server.EnqueuePost(QStringLiteral("/signup"), 200, "<html><body>OK</body></html>");
    Outcome noToastr = RunRegister(account, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                                   QStringLiteral("secret123"), QStringLiteral("secret123"),
                                   QStringLiteral("Male"), QStringLiteral("AB12"));
    Check(QStringLiteral("2xx 无 toastr: signal received"), noToastr.received, Desc(noToastr));
    Check(QStringLiteral("2xx 无 toastr: 按实现回退为已提交成功"), noToastr.ok, Desc(noToastr));
    Check(QStringLiteral("2xx 无 toastr: 文案为已提交并带 HTTP 200"),
          noToastr.message.contains(QStringLiteral("注册请求已提交"))
              && noToastr.message.contains(QStringLiteral("HTTP 200")),
          Desc(noToastr));
    Check(QStringLiteral("2xx 无 toastr: 仍为 GET+POST 两次请求"), server.Count() == mark + 2,
          QStringLiteral("requests=%1 expected=%2").arg(server.Count()).arg(mark + 2));

    mark = server.Count();
    server.EnqueuePost(QStringLiteral("/lost"), 200,
                       QStringLiteral("<html><body><script>toastr['error'](\"未闭合</script></body></html>").toUtf8());
    Outcome brokenToastr = RunReset(account, QStringLiteral("alice@example.com"));
    Check(QStringLiteral("2xx toastr 结构损坏: 不崩溃且回退为已提交"),
          brokenToastr.received && brokenToastr.ok
              && brokenToastr.message.contains(QStringLiteral("找回密码请求已提交"))
              && brokenToastr.message.contains(QStringLiteral("HTTP 200")),
          Desc(brokenToastr));
    Check(QStringLiteral("2xx toastr 结构损坏: 仍为 GET+POST 两次请求"), server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));

    // ---- POST 500 / POST 404 / GET 404 -----------------------------------
    mark = server.Count();
    int backupMark = backup.Count();
    const QString baseBefore500 = account.CurrentBase();
    server.EnqueuePost(QStringLiteral("/signup"), 500, "internal error", "text/plain");
    Outcome post500 = RunRegister(account, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                                  QStringLiteral("secret123"), QStringLiteral("secret123"),
                                  QStringLiteral("Male"), QStringLiteral("AB12"));
    Check(QStringLiteral("POST 500: signal received"), post500.received, Desc(post500));
    Check(QStringLiteral("POST 500: ok=false 且 message=HTTP 500"),
          post500.received && !post500.ok && post500.message == QStringLiteral("HTTP 500"),
          Desc(post500));
    Check(QStringLiteral("POST 500: 仍为 GET+POST 两次请求"), server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));
    Check(QStringLiteral("POST 500: 已连上站点不换域名（备用 base 无请求）"),
          backup.Count() == backupMark,
          QStringLiteral("backup=%1 expected=%2").arg(backup.Count()).arg(backupMark));
    Check(QStringLiteral("POST 500: CurrentBase 保持不变"), account.CurrentBase() == baseBefore500,
          account.CurrentBase());

    mark = server.Count();
    backupMark = backup.Count();
    server.EnqueuePost(QStringLiteral("/lost"), 404, "not found", "text/plain");
    Outcome post404 = RunReset(account, QStringLiteral("alice@example.com"));
    Check(QStringLiteral("POST 404 /lost: ok=false 且 message=HTTP 404"),
          post404.received && !post404.ok && post404.message == QStringLiteral("HTTP 404"),
          Desc(post404));
    Check(QStringLiteral("POST 404 /lost: 仍为 GET+POST 两次请求"), server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));
    Check(QStringLiteral("POST 404 /lost: 不换域名（备用 base 无请求）"), backup.Count() == backupMark,
          QStringLiteral("backup=%1").arg(backup.Count()));

    // 表单页预取 GET 404 不致命：POST 仍照常提交
    {
        JmAccount fresh;
        AttachLogs(fresh);
        fresh.SetBases(envBases);
        mark = server.Count();
        server.EnqueueGet(QStringLiteral("/signup"), 404, "not found", "text/plain");
        Outcome r = RunRegister(fresh, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                                QStringLiteral("secret123"), QStringLiteral("secret123"),
                                QStringLiteral("Male"), QStringLiteral("AB12"));
        Check(QStringLiteral("GET 表单页 404: 预取失败不致命，POST 仍成功"),
              r.received && r.ok && r.message.contains(QStringLiteral("Register success")), Desc(r));
        Check(QStringLiteral("GET 表单页 404: 仍为 GET+POST 两次请求"), server.Count() == mark + 2,
              QStringLiteral("requests=%1").arg(server.Count()));
        HttpRequest g;
        HttpRequest p;
        const bool hg = server.RequestAt(mark, &g);
        const bool hp = server.RequestAt(mark + 1, &p);
        Check(QStringLiteral("GET 表单页 404: 首个请求为 GET /signup"),
              hg && g.method == QLatin1String("GET") && g.path == QLatin1String("/signup"));
        Check(QStringLiteral("GET 表单页 404: 404 响应不写入 Cookie"),
              hp && p.headers.value(QStringLiteral("cookie")).isEmpty(),
              hp ? p.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing request"));
    }

    // 验证码 GET 404：CaptchaReady 明确失败
    {
        JmAccount fresh;
        AttachLogs(fresh);
        fresh.SetBases(envBases);
        server.EnqueueGet(QStringLiteral("/captcha"), 404, "not found", "text/plain");
        Outcome c = RunCaptcha(fresh);
        Check(QStringLiteral("GET /captcha 404: signal received"), c.received, Desc(c));
        Check(QStringLiteral("GET /captcha 404: ok=false 且 error=HTTP 404"),
              c.received && !c.ok && c.image.isEmpty() && c.error == QStringLiteral("HTTP 404"),
              Desc(c));
    }

    // ---- toastr 转义引号 -------------------------------------------------
    {
        const QByteArray html = QStringLiteral(
            "<script>toastr['error'](\"账号 \\\"alice\\\" 不存在，it's taken\");</script>").toUtf8();
        const auto parsed = JmAccount::ParseToastr(html);
        Check(QStringLiteral("toastr 转义引号: 完整解析不截断（含单引号/中文）"),
              !parsed.first && parsed.second == QStringLiteral("账号 \"alice\" 不存在，it's taken"),
              QStringLiteral("ok=%1 msg='%2'").arg(parsed.first).arg(parsed.second));

        const QByteArray multi = QStringLiteral(
            "<script>toastr['error'](\"第一条\");"
            "toastr['error'](\"第二条 \\\"x\\\"\");</script>").toUtf8();
        const auto pm = JmAccount::ParseToastr(multi);
        Check(QStringLiteral("toastr 多条 error: 换行拼接并反转义"),
              !pm.first && pm.second == QStringLiteral("第一条\n第二条 \"x\""),
              QStringLiteral("msg='%1'").arg(pm.second));

        const QByteArray both = QStringLiteral(
            "<script>toastr['error'](\"服务器错误\");"
            "toastr['success'](\"注册成功 \\\"AB12\\\"\");</script>").toUtf8();
        const auto pb = JmAccount::ParseToastr(both);
        Check(QStringLiteral("toastr error+success 共存: success 优先且反转义"),
              pb.first && pb.second == QStringLiteral("注册成功 \"AB12\""),
              QStringLiteral("ok=%1 msg='%2'").arg(pb.first).arg(pb.second));

        const auto pn = JmAccount::ParseToastr("<html><body>OK</body></html>");
        Check(QStringLiteral("toastr 无标记: 返回 false+空文案"), !pn.first && pn.second.isEmpty(),
              QStringLiteral("msg='%1'").arg(pn.second));

        const auto pbroken = JmAccount::ParseToastr(
            QStringLiteral("<script>toastr['error'](\"未闭合</script>").toUtf8());
        Check(QStringLiteral("toastr 结构损坏: 不误解析不崩溃"),
              !pbroken.first && pbroken.second.isEmpty(),
              QStringLiteral("msg='%1'").arg(pbroken.second));
    }

    mark = server.Count();
    const QString quotedErr = QStringLiteral("邮箱 \"alice\" 不存在，it's invalid");
    server.EnqueuePost(QStringLiteral("/lost"), 200, ToastrBody(false, quotedErr));
    Outcome e2eErr = RunReset(account, QStringLiteral("alice@example.com"));
    Check(QStringLiteral("toastr E2E 转义错误文案: 完整且反转义"),
          e2eErr.received && !e2eErr.ok && e2eErr.message == quotedErr, Desc(e2eErr));
    Check(QStringLiteral("toastr E2E 转义错误文案: 请求次数"), server.Count() == mark + 2,
          QStringLiteral("requests=%1").arg(server.Count()));

    const QString quotedOk = QStringLiteral("验证码 \"AB12\" 已发送，it's ok");
    server.EnqueuePost(QStringLiteral("/confirm"), 200, ToastrBody(true, quotedOk));
    Outcome e2eOk = RunResend(account, QStringLiteral("alice"), QStringLiteral("secret123"));
    Check(QStringLiteral("toastr E2E 转义成功文案: 完整且反转义"),
          e2eOk.received && e2eOk.ok && e2eOk.message == quotedOk, Desc(e2eOk));
    Check(QStringLiteral("故障注入应答队列全部消费"), server.PendingReplies() == 0,
          QStringLiteral("pending=%1").arg(server.PendingReplies()));

    // ---- Cookie 合并 -----------------------------------------------------
    {
        MockAccountServer cookieServer;
        if (!cookieServer.Start()) {
            Check(QStringLiteral("Cookie: 本地服务 listen"), false);
        } else {
            JmAccount cookieAccount;
            AttachLogs(cookieAccount);
            cookieAccount.SetBases({cookieServer.BaseUrl()});
            const QByteArray formHtml = "<html><body><form method=\"post\"></form></body></html>";

            // 1) 一次响应多个 Set-Cookie：都带进 POST（属性只保留 name=value）
            cookieServer.EnqueueGet(QStringLiteral("/signup"), 200, formHtml, "text/html; charset=utf-8",
                                    {QStringLiteral("Set-Cookie: jm_sess=acct-session; Path=/; HttpOnly"),
                                     QStringLiteral("Set-Cookie: jm_uid=u-42; Path=/; SameSite=Lax")});
            Outcome r1 = RunRegister(cookieAccount, QStringLiteral("alice"),
                                     QStringLiteral("alice@example.com"), QStringLiteral("secret123"),
                                     QStringLiteral("secret123"), QStringLiteral("Male"),
                                     QStringLiteral("AB12"));
            Check(QStringLiteral("Cookie: 多 Set-Cookie 场景注册成功"),
                  r1.received && r1.ok && r1.message.contains(QStringLiteral("Register success")),
                  Desc(r1));
            HttpRequest cg;
            HttpRequest cp;
            const bool hcg = cookieServer.RequestAt(0, &cg);
            const bool hcp = cookieServer.RequestAt(1, &cp);
            Check(QStringLiteral("Cookie: 预取 GET 不带 Cookie"),
                  hcg && cg.headers.value(QStringLiteral("cookie")).isEmpty(),
                  hcg ? cg.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));
            Check(QStringLiteral("Cookie: 多个 Set-Cookie 合并后带入 POST"),
                  hcp && cp.headers.value(QStringLiteral("cookie"))
                             == QStringLiteral("jm_sess=acct-session; jm_uid=u-42"),
                  hcp ? cp.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));

            // 2) 响应没有再下发 Set-Cookie：旧会话保持不变并继续复用
            cookieServer.EnqueueGet(QStringLiteral("/captcha"), 200, PngBytes(), "image/png");
            Outcome c1 = RunCaptcha(cookieAccount);
            HttpRequest cap1;
            const bool hcap1 = cookieServer.RequestAt(2, &cap1);
            Check(QStringLiteral("Cookie: 后续请求带合并后的 Cookie"),
                  c1.received && c1.ok && hcap1
                      && cap1.headers.value(QStringLiteral("cookie"))
                             == QStringLiteral("jm_sess=acct-session; jm_uid=u-42"),
                  hcap1 ? cap1.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));

            Outcome c2 = RunCaptcha(cookieAccount);
            HttpRequest cap2;
            const bool hcap2 = cookieServer.RequestAt(3, &cap2);
            Check(QStringLiteral("Cookie: 响应无新 Set-Cookie 时保留旧 Cookie"),
                  c2.received && c2.ok && hcap2
                      && cap2.headers.value(QStringLiteral("cookie"))
                             == QStringLiteral("jm_sess=acct-session; jm_uid=u-42"),
                  hcap2 ? cap2.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));

            // 3) 同一响应同名 Set-Cookie：后值覆盖前值且不重复
            cookieServer.EnqueueGet(QStringLiteral("/signup"), 200, formHtml, "text/html; charset=utf-8",
                                    {QStringLiteral("Set-Cookie: jm_sess=first; Path=/"),
                                     QStringLiteral("Set-Cookie: jm_sess=second; Path=/")});
            Outcome r2 = RunRegister(cookieAccount, QStringLiteral("alice"),
                                     QStringLiteral("alice@example.com"), QStringLiteral("secret123"),
                                     QStringLiteral("secret123"), QStringLiteral("Male"),
                                     QStringLiteral("AB12"));
            HttpRequest g4;
            HttpRequest p5;
            const bool hg4 = cookieServer.RequestAt(4, &g4);
            const bool hp5 = cookieServer.RequestAt(5, &p5);
            const QString cookieAt4 = hg4 ? g4.headers.value(QStringLiteral("cookie")) : QString();
            const QString cookieAt5 = hp5 ? p5.headers.value(QStringLiteral("cookie")) : QString();
            Check(QStringLiteral("Cookie: 同名覆盖前请求携带上一响应会话"),
                  r2.received && r2.ok && hg4
                      && cookieAt4.contains(QStringLiteral("jm_sess=acct-session")),
                  QStringLiteral("cookie='%1'").arg(cookieAt4));
            Check(QStringLiteral("Cookie: 同名覆盖后 POST 使用新值且不重复"),
                  hp5 && !cookieAt5.isEmpty() && cookieAt5.contains(QStringLiteral("jm_sess=second"))
                      && !cookieAt5.contains(QStringLiteral("jm_sess=first"))
                      && !cookieAt5.contains(QStringLiteral("jm_sess=acct-session"))
                      && cookieAt5.count(QStringLiteral("jm_sess=")) == 1,
                  QStringLiteral("cookie='%1'").arg(cookieAt5));
            Check(QStringLiteral("Cookie: 两次注册共 6 次本地请求"), cookieServer.Count() == 6,
                  QStringLiteral("requests=%1").arg(cookieServer.Count()));
            Check(QStringLiteral("Cookie: 应答队列全部消费"), cookieServer.PendingReplies() == 0,
                  QStringLiteral("pending=%1").arg(cookieServer.PendingReplies()));
        }
    }

    // ---- 换域名重试：POST 传输层失败（主 base 预取成功、提交被断开） -----
    {
        MockAccountServer flaky;
        MockAccountServer healthy;
        if (!flaky.Start() || !healthy.Start()) {
            Check(QStringLiteral("换域名重试: 本地服务 listen"), false);
        } else {
            flaky.SetDropPost(true);
            JmAccount retryAccount;
            AttachLogs(retryAccount);
            retryAccount.SetBases({flaky.BaseUrl(), healthy.BaseUrl()});
            const int logMark = g_logs.size();

            Outcome r = RunRegister(retryAccount, QStringLiteral("alice"),
                                    QStringLiteral("alice@example.com"), QStringLiteral("secret123"),
                                    QStringLiteral("secret123"), QStringLiteral("Male"),
                                    QStringLiteral("AB12"));
            Check(QStringLiteral("换域名重试: 最终成功"),
                  r.received && r.ok && r.message.contains(QStringLiteral("Register success")), Desc(r));
            Check(QStringLiteral("换域名重试: 主 base 收到预取 GET 与失败 POST 各一次"),
                  flaky.Count() == 2, QStringLiteral("flaky=%1").arg(flaky.Count()));
            Check(QStringLiteral("换域名重试: 第二 base 收到 1 次 POST"),
                  healthy.Count() == 1, QStringLiteral("healthy=%1").arg(healthy.Count()));
            HttpRequest fg;
            HttpRequest fp;
            HttpRequest hp;
            const bool hfg = flaky.RequestAt(0, &fg);
            const bool hfp = flaky.RequestAt(1, &fp);
            const bool hhp = healthy.RequestAt(0, &hp);
            Check(QStringLiteral("换域名重试: 主 base 先 GET /signup"),
                  hfg && fg.method == QLatin1String("GET") && fg.path == QLatin1String("/signup"));
            Check(QStringLiteral("换域名重试: 主 base 的 POST 携带预取 Cookie"),
                  hfp && !fp.headers.value(QStringLiteral("cookie")).isEmpty(),
                  hfp ? fp.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));
            Check(QStringLiteral("换域名重试: 第二 base 收到 POST /signup 且表单体一致"),
                  hhp && hp.method == QLatin1String("POST") && hp.path == QLatin1String("/signup")
                      && hp.body == expectedSignup,
                  hhp ? QString::fromUtf8(hp.body) : QStringLiteral("missing"));
            Check(QStringLiteral("换域名重试: 换站后不带旧站点 Cookie"),
                  hhp && hp.headers.value(QStringLiteral("cookie")).isEmpty(),
                  hhp ? hp.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));
            Check(QStringLiteral("换域名重试: CurrentBase 切到第二 base"),
                  retryAccount.CurrentBase() == healthy.BaseUrl(), retryAccount.CurrentBase());
            Check(QStringLiteral("换域名重试: 日志记录 base 轮换"),
                  LogsSinceContain(logMark, QStringLiteral("account base ->"))
                      && LogsSinceContain(logMark, healthy.BaseUrl()));
        }
    }

    // ---- 换域名重试：所有 base 都连不上（连接被立即断开）→ 用尽后失败 --
    {
        MockAccountServer deadA;
        MockAccountServer deadB;
        if (!deadA.Start() || !deadB.Start()) {
            Check(QStringLiteral("换域名重试(全失败): 本地服务 listen"), false);
        } else {
            deadA.SetDropAllConnections(true);
            deadB.SetDropAllConnections(true);
            JmAccount twoCfg;
            AttachLogs(twoCfg);
            twoCfg.SetBases({deadA.BaseUrl(), deadB.BaseUrl()});
            const int logMark = g_logs.size();

            Outcome r = RunRegister(twoCfg, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                                    QStringLiteral("secret123"), QStringLiteral("secret123"),
                                    QStringLiteral("Male"), QStringLiteral("AB12"));
            Check(QStringLiteral("换域名重试(全失败): signal received"), r.received, Desc(r));
            Check(QStringLiteral("换域名重试(全失败): ok=false 且带传输层错误"),
                  r.received && !r.ok && !r.message.isEmpty()
                      && !r.message.startsWith(QStringLiteral("HTTP ")),
                  Desc(r));
            Check(QStringLiteral("换域名重试(全失败): 主 base 尝试 GET+POST 共 2 次连接"),
                  deadA.DroppedConnections() == 2,
                  QStringLiteral("dropped=%1").arg(deadA.DroppedConnections()));
            Check(QStringLiteral("换域名重试(全失败): 第二 base 仅重试 POST 1 次"),
                  deadB.DroppedConnections() == 1,
                  QStringLiteral("dropped=%1").arg(deadB.DroppedConnections()));
            Check(QStringLiteral("换域名重试(全失败): CurrentBase 停在第二 base"),
                  twoCfg.CurrentBase() == deadB.BaseUrl(), twoCfg.CurrentBase());
            Check(QStringLiteral("换域名重试(全失败): 日志记录 base 轮换"),
                  LogsSinceContain(logMark, QStringLiteral("account base ->"))
                      && LogsSinceContain(logMark, deadB.BaseUrl()));
        }
    }

    // ---- 换域名重试：主 base 连接被拒绝（预留端口后关闭）→ 第二 base 成功
    {
        QString deadBase;
        {
            QTcpServer probe;
            if (probe.listen(QHostAddress::LocalHost, 0)) {
                deadBase = QStringLiteral("http://127.0.0.1:%1").arg(probe.serverPort());
                probe.close();
            }
        }
        MockAccountServer healthy2;
        if (deadBase.isEmpty() || !healthy2.Start()) {
            Check(QStringLiteral("连接拒绝换域名: 本地服务准备"), false);
        } else {
            JmAccount refusedAccount;
            AttachLogs(refusedAccount);
            refusedAccount.SetBases({deadBase, healthy2.BaseUrl()});
            const int logMark = g_logs.size();

            Outcome r = RunRegister(refusedAccount, QStringLiteral("alice"),
                                    QStringLiteral("alice@example.com"), QStringLiteral("secret123"),
                                    QStringLiteral("secret123"), QStringLiteral("Male"),
                                    QStringLiteral("AB12"));
            Check(QStringLiteral("连接拒绝换域名: 第二 base 重试成功"),
                  r.received && r.ok && r.message.contains(QStringLiteral("Register success")),
                  Desc(r));
            Check(QStringLiteral("连接拒绝换域名: 第二 base 收到 1 次 POST"),
                  healthy2.Count() == 1, QStringLiteral("healthy=%1").arg(healthy2.Count()));
            HttpRequest hp;
            const bool hhp = healthy2.RequestAt(0, &hp);
            Check(QStringLiteral("连接拒绝换域名: 重试请求为 POST /signup 且无 Cookie"),
                  hhp && hp.method == QLatin1String("POST") && hp.path == QLatin1String("/signup")
                      && hp.headers.value(QStringLiteral("cookie")).isEmpty(),
                  hhp ? hp.headers.value(QStringLiteral("cookie")) : QStringLiteral("missing"));
            Check(QStringLiteral("连接拒绝换域名: CurrentBase 切到第二 base"),
                  refusedAccount.CurrentBase() == healthy2.BaseUrl(), refusedAccount.CurrentBase());
            Check(QStringLiteral("连接拒绝换域名: 日志记录 base 轮换"),
                  LogsSinceContain(logMark, QStringLiteral("account base ->"))
                      && LogsSinceContain(logMark, healthy2.BaseUrl()));
        }
    }

    // ---- 只配置一个 base：传输层失败按现状不重试 -------------------------
    {
        MockAccountServer single;
        if (!single.Start()) {
            Check(QStringLiteral("单 base: 本地服务 listen"), false);
        } else {
            single.SetDropPost(true);
            JmAccount one;
            AttachLogs(one);
            one.SetBases({single.BaseUrl()});
            const int logMark = g_logs.size();

            Outcome r = RunRegister(one, QStringLiteral("alice"), QStringLiteral("alice@example.com"),
                                    QStringLiteral("secret123"), QStringLiteral("secret123"),
                                    QStringLiteral("Male"), QStringLiteral("AB12"));
            Check(QStringLiteral("单 base: 传输失败信号收到且 ok=false"),
                  r.received && !r.ok && !r.message.isEmpty()
                      && !r.message.startsWith(QStringLiteral("HTTP ")),
                  Desc(r));
            Check(QStringLiteral("单 base: 只有 GET+POST 两次请求（无重试）"), single.Count() == 2,
                  QStringLiteral("requests=%1").arg(single.Count()));
            Check(QStringLiteral("单 base: CurrentBase 保持不变"),
                  one.CurrentBase() == single.BaseUrl(), one.CurrentBase());
            Check(QStringLiteral("单 base: 无 base 轮换日志"),
                  !LogsSinceContain(logMark, QStringLiteral("account base ->")));
        }
    }

    // ---- 不触外网收尾断言 ------------------------------------------------
    Check(QStringLiteral("日志未出现内置真实站点域名"),
          !ContainsRealDomain(g_logs.join(QLatin1Char('\n'))));
    {
        static const QRegularExpression urlRe(QStringLiteral("https?://[^\\s/]+"));
        int urlCount = 0;
        bool allLocal = true;
        QString firstNonLocal;
        for (const QString &line : g_logs) {
            auto it = urlRe.globalMatch(line);
            while (it.hasNext()) {
                const QString url = it.next().captured(0);
                ++urlCount;
                if (!url.startsWith(QStringLiteral("http://127.0.0.1:"))) {
                    allLocal = false;
                    if (firstNonLocal.isEmpty())
                        firstNonLocal = url;
                }
            }
        }
        Check(QStringLiteral("日志中所有 URL 均指向 127.0.0.1"), allLocal && urlCount > 0,
              QStringLiteral("urls=%1 nonLocal='%2'").arg(urlCount).arg(firstNonLocal));
        std::printf("[info] captured log lines=%d, url refs=%d (all 127.0.0.1)\n", int(g_logs.size()),
                    urlCount);
    }

    PrintSummary();
    return ExitCode();
}
