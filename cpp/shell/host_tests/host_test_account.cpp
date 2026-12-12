// E2E host test for JmAccount's web-form flows.
//
// A local QTcpServer speaks the site contract observed in jm_account.cpp:
//   GET  /signup, /lost, /confirm   -> form page + Set-Cookie
//   POST /signup                    -> toastr success / duplicate error
//   POST /lost                      -> toastr success / unknown email error
//   POST /confirm                   -> toastr success / bad credential error
//   GET  /captcha                   -> image bytes + Content-Type
//
// Every check prints [PASS]/[FAIL]; any failure exits with code 1.

#include <QCoreApplication>
#include <QEventLoop>
#include <QHash>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <QVector>

#include <cstdio>
#include <functional>

#include "jm_account.h"

namespace {

int g_pass = 0;
int g_fail = 0;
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

QString Field(const QByteArray &body, const QString &key)
{
    const QUrlQuery q(QString::fromUtf8(body));
    return q.queryItemValue(key, QUrl::FullyDecoded);
}

QString ChineseHex(const char *hex)
{
    return QString::fromUtf8(QByteArray::fromHex(hex));
}

struct HttpRequest
{
    QString method;
    QString path;
    QByteArray body;
    QHash<QString, QString> headers;
};

class AccountServer : public QObject
{
public:
    bool Start()
    {
        connect(&server_, &QTcpServer::newConnection, this, &AccountServer::OnNewConnection);
        return server_.listen(QHostAddress::LocalHost, 0);
    }

    QString BaseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }

    int Count() const { return requests_.size(); }

    bool RequestAt(int index, HttpRequest *out) const
    {
        if (!out || index < 0 || index >= requests_.size())
            return false;
        *out = requests_.at(index);
        return true;
    }

private:
    void OnNewConnection()
    {
        while (QTcpSocket *sock = server_.nextPendingConnection()) {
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
        if (req.method == QLatin1String("GET") && req.path == QLatin1String("/captcha")) {
            const QByteArray png = QByteArray::fromBase64(
                "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
            Reply(sock, 200, png, "image/png", {"Set-Cookie: jm_sess=acct-session; Path=/"});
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
                Reply(sock, 200, Toastr(false, "Username already exists"), "text/html; charset=utf-8");
            else if (valid)
                Reply(sock, 200, Toastr(true, "Register success"), "text/html; charset=utf-8");
            else
                Reply(sock, 200, Toastr(false, "Invalid registration form"), "text/html; charset=utf-8");
            return;
        }

        if (req.method == QLatin1String("POST") && req.path == QLatin1String("/lost")) {
            const QString email = Field(req.body, QStringLiteral("email"));
            const bool submitOk = Field(req.body, QStringLiteral("submit_lost"))
                                  == ChineseHex("e681a2e5bea9e5af86e7a2bc");
            if (email == QLatin1String("alice@example.com") && submitOk)
                Reply(sock, 200, Toastr(true, "Reset mail sent"), "text/html; charset=utf-8");
            else if (email == QLatin1String("unknown@example.com"))
                Reply(sock, 200, Toastr(false, "Unknown email"), "text/html; charset=utf-8");
            else
                Reply(sock, 200, Toastr(false, "Invalid reset form"), "text/html; charset=utf-8");
            return;
        }

        if (req.method == QLatin1String("POST") && req.path == QLatin1String("/confirm")) {
            const bool submitOk = Field(req.body, QStringLiteral("submit_confirm"))
                                  == ChineseHex("e799bce98081454d41494c");
            const bool valid = Field(req.body, QStringLiteral("username")) == QLatin1String("alice")
                               && Field(req.body, QStringLiteral("password")) == QLatin1String("secret123")
                               && submitOk;
            if (valid)
                Reply(sock, 200, Toastr(true, "Verification mail sent"), "text/html; charset=utf-8");
            else
                Reply(sock, 200, Toastr(false, "Invalid username or token"), "text/html; charset=utf-8");
            return;
        }

        Reply(sock, 404, "not found", "text/plain");
    }

    static QByteArray Toastr(bool ok, const QByteArray &message)
    {
        return QByteArray("<html><body><script>toastr['")
               + (ok ? "success" : "error") + "'](\"" + message
               + "\");</script></body></html>";
    }

    void Reply(QTcpSocket *sock, int status, const QByteArray &body,
               const QByteArray &contentType, const QStringList &extraHeaders = {})
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;

        const char *reason = status == 200 ? "OK" : "Not Found";
        QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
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
    QCoreApplication app(argc, argv);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    QTemporaryDir config;
    if (config.isValid())
        qputenv("JM_UI_CONFIG", config.path().toUtf8());

    AccountServer server;
    if (!server.Start()) {
        std::printf("[FAIL] local account server listen failed\n");
        return 1;
    }
    std::printf("local account server: %s\n", qPrintable(server.BaseUrl()));

    JmAccount account;
    account.SetBases({server.BaseUrl()});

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

    std::printf("\naccount E2E summary: %d passed, %d failed, %d checks\n", g_pass, g_fail, g_total);
    return g_fail == 0 ? 0 : 1;
}
