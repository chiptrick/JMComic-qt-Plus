// 更新包下载 E2E + 更新检查/配置判定 宿主测试：链接真实的 update_checker.cpp，
// 由本地 QTcpServer 提供确定性的 HTTP 响应（不走外网）。
//
// 覆盖：
//   /pkg      200 + 已知字节 + 正确 sha256 -> 成功，落盘字节完全一致
//   /badsha   同样字节，但调用方传入错误 sha256 -> 失败，不留最终包 / .part
//   /trunc    声明 Content-Length 大于实际后断开 -> 失败，不留最终包 / .part
//   /status0  不返回 HTTP 状态直接断开 -> 失败，不留最终包 / .part
//   /cancel   慢速响应 + cancel() 返回 true -> 快速中止，cancelled=true，不留产物
//   /404      服务器返回 404 -> 失败，不留产物
//   /html     200 + text/html 错误页 -> 失败（不是安装包），不留产物
//   /empty    200 + 空正文 -> 失败，不留产物
//   /oversize Content-Length 超过 kMaxPackageBytes(2 GiB) -> 提前中止，不留产物
//   /nolen    无 Content-Length 流式正文（配合 JM_UPDATE_MAX_PACKAGE_BYTES 小上限）-> 拒绝
//   /timeout  读完请求后挂起不应答；/slowhead 延迟响应超过客户端静默超时 -> 超时失败
//   DownloadPackage 入参守卫：空/非法/非 http(s) 地址、空 dest、空/非法 sha、
//     目录创建失败、临时文件不可写；空 progress/cancel 回调与空出参不崩溃
//   版本/配置判定纯函数表驱动：VersionWeight / IsNewer / ParseVersionText / ParseConfig
//   版本比较性质：反对称性、传递性（严格全序样本集）
//   UpdateChecker::Check / FetchConfig / RotateBase：本地 base 服务器驱动，
//     验证主 base 传输失败后轮换到备用 base、HTTP 404 不轮换、预发布第四段、
//     changelog 失败、checking_ 重入守卫、非法 base 地址、配置落盘
//   FileNameFromUrl 安全裁剪 / DefaultBases / ReleaseLine / SetBases
//
// 线程模型：update_checker.h 明确要求 DownloadPackage 在工作线程调用。
// 因此下载在工作线程内执行，主线程只跑 QTcpServer 的事件循环；两边通过
// QThread::finished -> QEventLoop::quit -> wait() 同步。入参守卫与纯函数直接在
// 主线程调用（守卫在进入事件循环前即返回）。
//
// 超时/上限：DownloadPackage 默认静默超时 180s、单包上限 2 GiB；回归通过环境变量
//   JM_UPDATE_IDLE_TIMEOUT_MS（本测试用 400ms）与 JM_UPDATE_MAX_PACKAGE_BYTES
//   （本测试用 1 MiB）缩短/收紧，不等待 3 分钟，也不会写出超大文件。
//
// 退出码：0=全部通过；1=存在失败；3=环境不可用（临时目录/隔离/端口监听失败）。
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QMetaObject>
#include <QNetworkProxy>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <functional>

#include "../ui/app_paths.h"
#include "update_checker.h"

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;

constexpr int kExitPass = 0;
constexpr int kExitFail = 1;
constexpr int kExitEnv = 3;

void PrintSummary()
{
    std::printf("\n%d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
}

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
    std::printf("[SKIP] %s  <- %s\n", name.toUtf8().constData(),
                detail.toUtf8().constData());
    std::fflush(stdout);
}

QString BoolStr(bool v)
{
    return v ? QStringLiteral("true") : QStringLiteral("false");
}

QByteArray MakeKnownPackage()
{
    QByteArray data;
    data.reserve(200 * 1024);
    data.append("JMComic update package E2E\n");
    quint32 x = 0x12345678u;
    while (data.size() < 200 * 1024) {
        x = x * 1664525u + 1013904223u;
        data.append(char((x >> 24) & 0xff));
    }
    return data;
}

QString Sha256Hex(const QByteArray &data)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

const QByteArray kPackage = MakeKnownPackage();
const QString kPackageSha = Sha256Hex(kPackage);

// 与 update_checker.cpp 的 kMaxPackageBytes 对齐（2 GiB）
constexpr qint64 kMaxPackageBytes = qint64(2) * 1024 * 1024 * 1024;

const QByteArray kVersionBody = QByteArrayLiteral("v1.3.9\n");
const QByteArray kPreVersionBody = QByteArrayLiteral("v1.3.9.1\n");
const QByteArray kChangelogBody =
    QStringLiteral("1) 测试更新日志第一行\n2) 第二行：修复若干问题\n").toUtf8();
const QByteArray kConfigBody = QByteArrayLiteral(
    "Ver=99\n"
    "UrlList=https://web1.example,https://web2.example\n"
    "Url2List=https://api1.example,https://api2.example,https://api3.example\n"
    "PicUrlList=https://img1.example,https://img2.example\n"
    "ProxyApiUrl=https://api1.example\n"
    "CdnApiUrl=https://api1.example\n"
    "HeaderVer=9.9.9\n"
    "VerTime=2027-1-1\n");

void RemoveArtifacts(const QString &dest)
{
    QFile::remove(dest);
    QFile::remove(dest + QStringLiteral(".part"));
}

struct DownloadResult
{
    bool ok = false;
    bool cancelled = false;
    QString err;
    int progressCalls = 0;
    qint64 lastDone = -1;
    qint64 lastTotal = -1;
    qint64 elapsedMs = 0;
};

// 按生产用法在独立线程调用 DownloadPackage；主线程继续处理 QTcpServer 事件。
// cancelAfterMs < 0 表示不取消。
DownloadResult RunDownload(const QString &url, const QString &dest,
                           const QString &sha256, int cancelAfterMs = -1)
{
    DownloadResult r;
    QThread *thread = QThread::create([&] {
        QElapsedTimer cancelClock;
        QElapsedTimer elapsed;
        cancelClock.start();
        elapsed.start();
        r.ok = UpdateChecker::DownloadPackage(
            url, dest, sha256,
            [&r](qint64 done, qint64 total) {
                ++r.progressCalls;
                r.lastDone = done;
                r.lastTotal = total;
            },
            [&cancelClock, cancelAfterMs] {
                return cancelAfterMs >= 0 && cancelClock.elapsed() > cancelAfterMs;
            },
            &r.err, &r.cancelled);
        r.elapsedMs = elapsed.elapsed();
    });
    QEventLoop loop;
    QObject::connect(thread, &QThread::finished, &loop, &QEventLoop::quit);
    thread->start();
    loop.exec();
    thread->wait();
    delete thread;
    return r;
}

// 入参守卫/纯失败分支（进入事件循环前就返回）直接在主线程同步调用，免线程开销。
DownloadResult RunDownloadDirect(const QString &url, const QString &dest,
                                 const QString &sha256)
{
    DownloadResult r;
    QElapsedTimer elapsed;
    elapsed.start();
    r.ok = UpdateChecker::DownloadPackage(
        url, dest, sha256,
        [&r](qint64 done, qint64 total) {
            ++r.progressCalls;
            r.lastDone = done;
            r.lastTotal = total;
        },
        [] { return false; },
        &r.err, &r.cancelled);
    r.elapsedMs = elapsed.elapsed();
    return r;
}

// 空 progress / cancel 回调 + 空 err/cancelled 出参：验证不会空指针解引用。
DownloadResult RunDownloadBare(const QString &url, const QString &dest,
                               const QString &sha256)
{
    DownloadResult r;
    QThread *thread = QThread::create([&] {
        QElapsedTimer elapsed;
        elapsed.start();
        r.ok = UpdateChecker::DownloadPackage(url, dest, sha256, {}, {}, nullptr, nullptr);
        r.elapsedMs = elapsed.elapsed();
    });
    QEventLoop loop;
    QObject::connect(thread, &QThread::finished, &loop, &QEventLoop::quit);
    thread->start();
    loop.exec();
    thread->wait();
    delete thread;
    return r;
}

// 本地 HTTP 服务。每个路径对应一个确定性分支；只解析请求头，不需要请求体。
class PackageServer : public QObject
{
public:
    bool Start()
    {
        connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *sock = server_.nextPendingConnection()) {
                buffers_.insert(sock, QByteArray());
                connect(sock, &QTcpSocket::readyRead, this, [this, sock] {
                    OnReadyRead(sock);
                });
                connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
                    buffers_.remove(sock);
                    sock->deleteLater();
                });
            }
        });
        return server_.listen(QHostAddress::LocalHost, 0);
    }

    QString Url(const QString &path) const
    {
        return QStringLiteral("http://127.0.0.1:%1%2")
            .arg(server_.serverPort())
            .arg(path);
    }

    // 请求记录（主线程访问）：断言实际打到的路径/查询串与 base 轮换次数。
    QStringList Requests() const { return requests_; }
    int CountRequests(const QString &prefix) const
    {
        int n = 0;
        for (const QString &t : requests_) {
            if (t.startsWith(prefix))
                ++n;
        }
        return n;
    }
    void ClearRequests() { requests_.clear(); }

    // 更新检查/配置路由的可配置响应正文
    QByteArray versionBody_ = kVersionBody;
    QByteArray preVersionBody_ = kPreVersionBody;
    QByteArray changelogBody_ = kChangelogBody;
    int changelogStatus_ = 200;
    QByteArray configBody_ = kConfigBody;
    int versionDelayMs_ = 0;

private:
    void OnReadyRead(QTcpSocket *sock)
    {
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();
        int headEnd = -1;
        while ((headEnd = buf.indexOf("\r\n\r\n")) >= 0) {
            const QByteArray head = buf.left(headEnd);
            buf.remove(0, headEnd + 4);

            const int lineEnd = head.indexOf("\r\n");
            const QByteArray firstLine = lineEnd >= 0 ? head.left(lineEnd) : head;
            const QList<QByteArray> parts = firstLine.split(' ');
            if (parts.size() < 2) {
                sock->abort();
                return;
            }
            const QByteArray rawTarget = parts.at(1);
            requests_ << QString::fromLatin1(rawTarget);
            QByteArray target = rawTarget;
            const int query = target.indexOf('?');
            if (query >= 0)
                target.truncate(query);
            Handle(sock, QString::fromLatin1(target));
            return;
        }
    }

    void Handle(QTcpSocket *sock, const QString &path)
    {
        // base 轮换模拟专用前缀（base 带路径，例如 http://host/dropbase）：
        //   /dropbase*  直接断开（传输层失败，不写任何 HTTP 字节）
        //   /missingbase/* 404（已连上，HTTP 错误不应触发轮换）
        if (path.startsWith(QLatin1String("/dropbase"))) {
            sock->abort();
            return;
        }
        if (path.startsWith(QLatin1String("/missingbase"))) {
            SendText(sock, 404, QByteArrayLiteral("not found\n"));
            return;
        }
        // 更新检查/配置路由
        if (path == QLatin1String("/version.txt") || path == QLatin1String("/version_pre.txt")) {
            const QByteArray body =
                path == QLatin1String("/version.txt") ? versionBody_ : preVersionBody_;
            if (versionDelayMs_ > 0) {
                QTimer::singleShot(versionDelayMs_, sock, [this, sock, body] {
                    SendText(sock, 200, body);
                });
            } else {
                SendText(sock, 200, body);
            }
            return;
        }
        if (path == QLatin1String("/config.txt")) {
            SendText(sock, 200, configBody_);
            return;
        }
        if (path.startsWith(QLatin1String("/v")) && path.endsWith(QLatin1String(".txt"))) {
            if (changelogStatus_ == 200)
                SendText(sock, 200, changelogBody_);
            else
                SendText(sock, changelogStatus_, QByteArrayLiteral("changelog missing\n"));
            return;
        }
        // 更新包下载路由
        if (path == QLatin1String("/pkg") || path == QLatin1String("/badsha")) {
            SendResponse(sock, 200, kPackage);
        } else if (path == QLatin1String("/trunc")) {
            // 头里声明完整长度，只写一小段就关闭：模拟连接中断 / 传输截断。
            SendResponse(sock, 200, kPackage.left(4096), kPackage.size());
        } else if (path == QLatin1String("/status0")) {
            // 一个字节 HTTP 响应都不写，直接断开：QNAM 拿不到 HTTP 状态码。
            sock->abort();
        } else if (path == QLatin1String("/cancel")) {
            SendSlow(sock);
        } else if (path == QLatin1String("/404")) {
            SendText(sock, 404, QByteArrayLiteral("not found\n"));
        } else if (path == QLatin1String("/html")) {
            SendHtml(sock, 200,
                     QByteArrayLiteral("<html><body><h1>502 Bad Gateway</h1></body></html>"));
        } else if (path == QLatin1String("/empty")) {
            SendResponse(sock, 200, QByteArray());
        } else if (path == QLatin1String("/oversize")) {
            SendOversize(sock);
        } else if (path == QLatin1String("/nolen")) {
            SendNoLength(sock);
        } else if (path == QLatin1String("/timeout")) {
            // 读完请求后不返回任何字节：客户端只能靠静默超时中止。
        } else if (path == QLatin1String("/slowhead")) {
            // 延迟 1500ms 才发响应：配合短客户端超时应先触发客户端超时。
            QTimer::singleShot(1500, sock, [this, sock] { SendResponse(sock, 200, kPackage); });
        } else {
            SendResponse(sock, 404, QByteArrayLiteral("not found"));
        }
    }

    void SendResponse(QTcpSocket *sock, int status, const QByteArray &body,
                      qint64 declaredLength = -1,
                      const QByteArray &contentType =
                          QByteArrayLiteral("application/octet-stream"))
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const qint64 length = declaredLength >= 0 ? declaredLength : body.size();
        QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " X\r\n";
        resp += "Content-Type: " + contentType + "\r\n";
        resp += "Content-Length: " + QByteArray::number(length) + "\r\n";
        resp += "Connection: close\r\n\r\n";
        resp += body;
        sock->write(resp);
        sock->disconnectFromHost();
    }

    void SendText(QTcpSocket *sock, int status, const QByteArray &body)
    {
        SendResponse(sock, status, body, -1, QByteArrayLiteral("text/plain; charset=utf-8"));
    }

    void SendHtml(QTcpSocket *sock, int status, const QByteArray &body)
    {
        SendResponse(sock, status, body, -1, QByteArrayLiteral("text/html; charset=utf-8"));
    }

    // 声明 Content-Length = kMaxPackageBytes + 1；先发 1024 字节并按 20ms 持续慢速
    // 追加小段（QNAM 的 downloadProgress 约每 100ms 才上报一次，需要持续有数据触发），
    // 连接保持 2.5s：客户端应在 downloadProgress(total) 处提前拒绝。
    void SendOversize(QTcpSocket *sock)
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const qint64 declared = kMaxPackageBytes + 1;
        QByteArray head = "HTTP/1.1 200 X\r\n"
                          "Content-Type: application/octet-stream\r\n"
                          "Content-Length: " + QByteArray::number(declared) + "\r\n"
                          "Connection: close\r\n\r\n";
        sock->write(head);
        sock->write(QByteArray(1024, '\0'));
        auto *timer = new QTimer(sock);
        timer->setInterval(20);
        connect(timer, &QTimer::timeout, sock, [sock, timer] {
            if (sock->state() != QAbstractSocket::ConnectedState) {
                timer->stop();
                return;
            }
            sock->write(QByteArray(1024, '\0'));
        });
        timer->start();
        // 保持连接 2.5s 再断开：若客户端没有提前中止，用例耗时会明显变长。
        QTimer::singleShot(2500, sock, [sock] {
            if (sock->state() == QAbstractSocket::ConnectedState)
                sock->disconnectFromHost();
        });
    }

    // 无 Content-Length 的流式响应体（Connection: close 定界），共 1.5 MiB：
    // 配合 JM_UPDATE_MAX_PACKAGE_BYTES=1 MiB 验证"响应体超过上限"的拒绝路径。
    void SendNoLength(QTcpSocket *sock)
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const QByteArray head = "HTTP/1.1 200 X\r\n"
                                "Content-Type: application/octet-stream\r\n"
                                "Connection: close\r\n\r\n";
        sock->write(head);
        const qint64 total = 1536 * 1024;
        auto *timer = new QTimer(sock);
        timer->setInterval(10);
        timer->setProperty("sent", 0);
        connect(timer, &QTimer::timeout, sock, [sock, timer, total] {
            if (sock->state() != QAbstractSocket::ConnectedState) {
                timer->stop();
                return;
            }
            qint64 sent = timer->property("sent").toLongLong();
            if (sent >= total) {
                timer->stop();
                sock->disconnectFromHost();
                return;
            }
            const qint64 n = qMin<qint64>(128 * 1024, total - sent);
            sock->write(QByteArray(int(n), 'd'));
            sent += n;
            timer->setProperty("sent", sent);
            if (sent >= total) {
                timer->stop();
                sock->disconnectFromHost();
            }
        });
        timer->start();
    }

    void SendSlow(QTcpSocket *sock)
    {
        const qint64 total = 1024 * 1024;
        QByteArray head = "HTTP/1.1 200 OK\r\n"
                          "Content-Type: application/octet-stream\r\n"
                          "Content-Length: " + QByteArray::number(total) + "\r\n"
                          "Connection: close\r\n\r\n";
        sock->write(head);

        auto *timer = new QTimer(sock);
        timer->setInterval(10);
        timer->setProperty("sent", 0);
        connect(timer, &QTimer::timeout, sock, [sock, timer, total] {
            if (sock->state() != QAbstractSocket::ConnectedState) {
                timer->stop();
                return;
            }
            qint64 sent = timer->property("sent").toLongLong();
            const qint64 n = qMin<qint64>(1024, total - sent);
            if (n <= 0) {
                timer->stop();
                sock->disconnectFromHost();
                return;
            }
            sock->write(QByteArray(int(n), 'c'));
            sent += n;
            timer->setProperty("sent", sent);
        });
        timer->start();
    }

    QTcpServer server_;
    QHash<QTcpSocket *, QByteArray> buffers_;
    QStringList requests_;
};

bool ReadFile(const QString &path, QByteArray *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    *out = f.readAll();
    return true;
}

// ------------------------------------------------------------ 更新检查测试夹具

struct CheckRun
{
    bool finished = false;
    bool ok = false;
    bool hasUpdate = false;
    QString newVersion;
    QString error;
    bool changelogReady = false;
    bool changelogOk = false;
    QString changelogVersion;
    QString changelogText;
    QString changelogError;
    QStringList logs;
};

CheckRun RunCheck(UpdateChecker &checker, int timeoutMs = 5000)
{
    CheckRun r;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const QMetaObject::Connection logConn = QObject::connect(
        &checker, &UpdateChecker::Log, &loop, [&r](const QString &line) { r.logs << line; });
    const QMetaObject::Connection finConn = QObject::connect(
        &checker, &UpdateChecker::CheckFinished, &loop,
        [&r, &loop](bool ok, bool hasUpdate, const QString &newVersion, const QString &error) {
            r.finished = true;
            r.ok = ok;
            r.hasUpdate = hasUpdate;
            r.newVersion = newVersion;
            r.error = error;
            // 有更新时继续等 ChangelogReady；否则本次检查到此结束。
            if (!ok || !hasUpdate)
                loop.quit();
        });
    const QMetaObject::Connection changelogConn = QObject::connect(
        &checker, &UpdateChecker::ChangelogReady, &loop,
        [&r, &loop](bool ok, const QString &newVersion, const QString &text,
                    const QString &error) {
            r.changelogReady = true;
            r.changelogOk = ok;
            r.changelogVersion = newVersion;
            r.changelogText = text;
            r.changelogError = error;
            loop.quit();
        });
    timer.start(timeoutMs);
    checker.Check();
    // 非法 base URL 等错误会在 Check() 内同步回调，此时 loop 还没 exec。
    if (!r.finished)
        loop.exec();
    else if (r.ok && r.hasUpdate && !r.changelogReady)
        loop.exec();
    timer.stop();
    QObject::disconnect(logConn);
    QObject::disconnect(finConn);
    QObject::disconnect(changelogConn);
    return r;
}

struct ConfigRun
{
    bool ready = false;
    bool ok = false;
    UpdateChecker::Config config;
    QString error;
};

ConfigRun RunFetchConfig(UpdateChecker &checker, int timeoutMs = 5000)
{
    ConfigRun r;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    const QMetaObject::Connection conn = QObject::connect(
        &checker, &UpdateChecker::ConfigReady, &loop,
        [&r, &loop](bool ok, const UpdateChecker::Config &config, const QString &error) {
            r.ready = true;
            r.ok = ok;
            r.config = config;
            r.error = error;
            loop.quit();
        });
    timer.start(timeoutMs);
    checker.FetchConfig();
    if (!r.ready)
        loop.exec();
    timer.stop();
    QObject::disconnect(conn);
    return r;
}

// ---------------------------------------------------------------- 纯函数表驱动

void TestVersionWeight()
{
    struct Case
    {
        const char *version;
        bool pre;
        int want;
    };
    const Case cases[] = {
        // 非预发布：a*1000+b*100+c*10 后 //10（第四段忽略），与 Python 口径一致
        {"1", false, 100},
        {"1.0", false, 100},
        {"1.0.0", false, 100},
        {"0.0", false, 0},
        {"0.0.1", false, 1},
        {"v1.3.7", false, 137},
        {"v1.3.9", false, 139},
        {"1.2.3", false, 123},
        {"2.9", false, 290},
        {"2.10", false, 300},
        {"1.9.9", false, 199},
        {"1.10.0", false, 200},
        {"1.3.10", false, 140},
        {"v1.3.7.5", false, 137},
        {"1.2.3.4", false, 123},
        {"1.2.3.4.5", false, 123},
        {"01.003.0007", false, 137},
        {"1.3.7-beta", false, 137},
        {"v1.3.7+build5", false, 137},
        {"1.x.3", false, 130},
        {"", false, -1},
        {"abc", false, -1},
        {"v", false, -1},
        {"...", false, -1},
        {"   ", false, -1},
        // 预发布：四段全部参与比较（a*1000+b*100+c*10+d）
        {"1.0", true, 1000},
        {"1.0.0.0", true, 1000},
        {"0.0.0", true, 0},
        {"1.2.3", true, 1230},
        {"1.2.3.4", true, 1234},
        {"v1.3.7", true, 1370},
        {"v1.3.7.5", true, 1375},
        {"v1.3.9", true, 1390},
        {"1.2.3.4.5", true, 1234},
        {"v1.3.7+build5", true, 1375},
        {"2.10", true, 3000},
        {"", true, -1},
        {"abc", true, -1},
    };
    for (const Case &c : cases) {
        const QString version = QString::fromLatin1(c.version);
        const int got = UpdateChecker::VersionWeight(version, c.pre);
        const QString name = QStringLiteral("VersionWeight(\"%1\", pre=%2) == %3")
                                 .arg(version)
                                 .arg(BoolStr(c.pre))
                                 .arg(c.want);
        Check(name, got == c.want, QStringLiteral("got=%1").arg(got));
    }
}

void TestIsNewer()
{
    struct Case
    {
        const char *remote;
        const char *local;
        bool pre;
        bool want;
    };
    const Case cases[] = {
        {"v1.3.9", "v1.3.7", false, true},
        {"v1.3.7", "v1.3.9", false, false},
        {"v1.3.7", "v1.3.7", false, false},
        {"v1.3.2", "v1.3.7", false, false},
        {"1.3.10", "1.3.9", false, true},      // 数值比较：10 > 9
        {"2.10", "2.9", false, true},          // 数值比较：10 > 9
        {"2.9", "2.10", false, false},
        {"1.0.0", "1.0", false, false},        // 补零等价
        {"1.0", "1.0.0", false, false},
        {"v1.3.7", "1.3.7", false, false},     // v 前缀不影响权重
        {"v1.3.7.5", "v1.3.7", false, false},  // 非预发布忽略第四段
        {"v1.3.7.5", "v1.3.7", true, true},    // 预发布比较第四段
        {"v1.3.7", "v1.3.7.5", true, false},
        {"v1.3.8.0", "v1.3.7.5", true, true},
        {"1.2.3.4", "1.2.3.5", true, false},
        {"1.2.3.5", "1.2.3.4", true, true},
        {"1.3.7-beta", "1.3.7", false, false},    // 后缀非数字被忽略
        {"v1.3.7+build5", "v1.3.7", false, false},
        {"v1.3.7+build5", "v1.3.7", true, true},  // +build5 的第 4 段视为 5
        {"v2.0", "v1.9", false, true},
        // 非法输入：任一侧无数字段一律 false（两向均 false）
        {"", "v1.3.7", false, false},
        {"v1.3.7", "", false, false},
        {"abc", "v1.3.7", false, false},
        {"v1.3.9", "abc", false, false},
        {"abc", "def", false, false},
    };
    for (const Case &c : cases) {
        const QString remote = QString::fromLatin1(c.remote);
        const QString local = QString::fromLatin1(c.local);
        const bool got = UpdateChecker::IsNewer(remote, local, c.pre);
        const QString name = QStringLiteral("IsNewer(\"%1\", \"%2\", pre=%3) == %4")
                                 .arg(remote)
                                 .arg(local)
                                 .arg(BoolStr(c.pre))
                                 .arg(BoolStr(c.want));
        const QString detail = QStringLiteral("got=%1 weight(remote)=%2 weight(local)=%3")
                                   .arg(BoolStr(got))
                                   .arg(UpdateChecker::VersionWeight(remote, c.pre))
                                   .arg(UpdateChecker::VersionWeight(local, c.pre));
        Check(name, got == c.want, detail);
    }
}

void TestVersionOrdering()
{
    // 反对称性：对任意成对合法版本，IsNewer(a,b) == !IsNewer(b,a)；权值相等时两者均 false。
    // 非法输入（Weight<0）两向均 false，不参与互补断言，单独验证。
    const QStringList sample = {
        QStringLiteral("v0.0.0"),   QStringLiteral("v0.0.1"),      QStringLiteral("v0.9.9"),
        QStringLiteral("v1"),       QStringLiteral("v1.0"),        QStringLiteral("v1.0.0"),
        QStringLiteral("v1.3.2"),   QStringLiteral("v1.3.7"),      QStringLiteral("v1.3.7-beta"),
        QStringLiteral("v1.3.7.5"), QStringLiteral("v1.3.9"),      QStringLiteral("v1.5.0"),
        QStringLiteral("v2.0"),     QStringLiteral("v2.9"),        QStringLiteral("v2.10"),
    };
    for (bool pre : {false, true}) {
        int pairs = 0;
        int bad = 0;
        QString firstBad;
        for (int i = 0; i < sample.size(); ++i) {
            for (int j = i + 1; j < sample.size(); ++j) {
                const QString &a = sample.at(i);
                const QString &b = sample.at(j);
                const int wa = UpdateChecker::VersionWeight(a, pre);
                const int wb = UpdateChecker::VersionWeight(b, pre);
                const bool ab = UpdateChecker::IsNewer(a, b, pre);
                const bool ba = UpdateChecker::IsNewer(b, a, pre);
                const bool ok = (wa == wb)
                                    ? (!ab && !ba)
                                    : (ab == (wa > wb) && ba == (wb > wa) && ab == !ba);
                ++pairs;
                if (!ok) {
                    ++bad;
                    if (firstBad.isEmpty()) {
                        firstBad = QStringLiteral("%1(%2) vs %3(%4): ab=%5 ba=%6")
                                       .arg(a)
                                       .arg(wa)
                                       .arg(b)
                                       .arg(wb)
                                       .arg(BoolStr(ab), BoolStr(ba));
                    }
                }
            }
        }
        Check(QStringLiteral("版本反对称性 pre=%1（%2 对）").arg(BoolStr(pre)).arg(pairs),
              bad == 0, QStringLiteral("%1 对不满足，首个：%2").arg(bad).arg(firstBad));
    }

    const QStringList invalid = {QString(), QStringLiteral("abc"), QStringLiteral("v"),
                                 QStringLiteral("...")};
    int invalidBad = 0;
    for (const QString &a : invalid) {
        for (const QString &b : sample) {
            if (UpdateChecker::IsNewer(a, b) || UpdateChecker::IsNewer(b, a))
                ++invalidBad;
        }
        for (const QString &b : invalid) {
            if (UpdateChecker::IsNewer(a, b) || UpdateChecker::IsNewer(b, a))
                ++invalidBad;
        }
    }
    Check(QStringLiteral("非法版本两向比较恒为 false"), invalidBad == 0,
          QStringLiteral("违反次数=%1").arg(invalidBad));

    // 传递性/严格全序样本：按权重严格递减排列（预发布比较第四段，样本单独给出）。
    const QStringList descendingStable = {
        QStringLiteral("v2.0.0"), QStringLiteral("v1.9.9"), QStringLiteral("v1.5.0"),
        QStringLiteral("v1.3.9"), QStringLiteral("v1.3.7"), QStringLiteral("v1.3.2"),
        QStringLiteral("v1.0.0"), QStringLiteral("v0.9.9"), QStringLiteral("v0.0.1"),
        QStringLiteral("v0.0.0"),
    };
    const QStringList descendingPre = {
        QStringLiteral("v2.0.0"),   QStringLiteral("v1.9.9.9"), QStringLiteral("v1.9.9"),
        QStringLiteral("v1.5.0.1"), QStringLiteral("v1.5.0"),   QStringLiteral("v1.3.9.9"),
        QStringLiteral("v1.3.9"),   QStringLiteral("v1.3.7.5"), QStringLiteral("v1.3.7"),
        QStringLiteral("v1.0.0"),
    };
    for (bool pre : {false, true}) {
        const QStringList &seq = pre ? descendingPre : descendingStable;
        const int n = seq.size();
        int weightOrderBad = 0;
        for (int i = 0; i + 1 < n; ++i) {
            if (UpdateChecker::VersionWeight(seq.at(i), pre)
                <= UpdateChecker::VersionWeight(seq.at(i + 1), pre))
                ++weightOrderBad;
        }
        Check(QStringLiteral("传递性样本权重严格递减 pre=%1").arg(BoolStr(pre)),
              weightOrderBad == 0, QStringLiteral("破坏=%1").arg(weightOrderBad));

        int pairBad = 0;
        int triples = 0;
        int transBad = 0;
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                if (!UpdateChecker::IsNewer(seq.at(i), seq.at(j), pre)
                    || UpdateChecker::IsNewer(seq.at(j), seq.at(i), pre))
                    ++pairBad;
            }
        }
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                for (int k = j + 1; k < n; ++k) {
                    ++triples;
                    const bool ab = UpdateChecker::IsNewer(seq.at(i), seq.at(j), pre);
                    const bool bc = UpdateChecker::IsNewer(seq.at(j), seq.at(k), pre);
                    const bool ac = UpdateChecker::IsNewer(seq.at(i), seq.at(k), pre);
                    if (ab && bc && !ac)
                        ++transBad;
                }
            }
        }
        Check(QStringLiteral("版本传递性/严格全序 pre=%1（%2 对 / %3 组三元）")
                  .arg(BoolStr(pre))
                  .arg(n * (n - 1) / 2)
                  .arg(triples),
              pairBad == 0 && transBad == 0,
              QStringLiteral("pairBad=%1 transBad=%2").arg(pairBad).arg(transBad));
    }
}

void TestParseVersionText()
{
    struct Case
    {
        const char *in;
        const char *want;
    };
    const Case cases[] = {
        {"v1.3.9", "v1.3.9"},
        {"v1.3.9\n", "v1.3.9"},
        {"  1.2  \r\n", "1.2"},
        {"1.2.3.4", "1.2.3.4"},
        {"v0.0.1", "v0.0.1"},
        {"v01.02.03", "v01.02.03"},
        {"<html><body>502 Bad Gateway</body></html>", ""},
        {"", ""},
        {"   ", ""},
        {"1", ""},
        {"1.2.3.4.5", ""},
        {"1234.1.1", ""},
        {"v1.3.9-beta", ""},
        {"vv1.2.3", ""},
        {"1..3", ""},
    };
    for (const Case &c : cases) {
        const QByteArray input = QByteArray(c.in);
        const QString got = UpdateChecker::ParseVersionText(input);
        const QString want = QString::fromLatin1(c.want);
        const QString name = QStringLiteral("ParseVersionText(\"%1\") == \"%2\"")
                                 .arg(QString::fromUtf8(input).trimmed())
                                 .arg(want);
        Check(name, got == want, QStringLiteral("got=\"%1\"").arg(got));
    }
    const QByteArray tooLong(40, '1');
    Check(QStringLiteral("ParseVersionText 超长正文返回空"),
          UpdateChecker::ParseVersionText(tooLong).isEmpty());
}

void TestParseConfig()
{
    // 1. 完整 key=value 配置（与 update_mock_server.py 的 config.txt 同构）
    {
        bool ok = false;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(kConfigBody, &ok);
        Check(QStringLiteral("ParseConfig 完整配置 ok=true"), ok && c.ok,
              QStringLiteral("ok=%1 c.ok=%2").arg(BoolStr(ok), BoolStr(c.ok)));
        const bool fieldsOk =
            c.ver == 99 && c.verTime == QLatin1String("2027-1-1")
            && c.headerVer == QLatin1String("9.9.9")
            && c.webUrls
                   == QStringList({QStringLiteral("https://web1.example"),
                                   QStringLiteral("https://web2.example")})
            && c.apiUrls.size() == 3 && c.imageUrls.size() == 2
            && c.proxyApi == QLatin1String("https://api1.example")
            && c.cdnApi == QLatin1String("https://api1.example");
        Check(QStringLiteral("ParseConfig 完整配置字段值"), fieldsOk,
              QStringLiteral("ver=%1 verTime=%2 header=%3 web=%4 api=%5 img=%6")
                  .arg(c.ver)
                  .arg(c.verTime)
                  .arg(c.headerVer)
                  .arg(c.webUrls.size())
                  .arg(c.apiUrls.size())
                  .arg(c.imageUrls.size()));
    }
    // 2. 最小合法：仅 Ver>0
    {
        bool ok = false;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=1\n"), &ok);
        Check(QStringLiteral("ParseConfig 仅 Ver=1 -> ok"),
              ok && c.ok && c.ver == 1 && c.webUrls.isEmpty(), QStringLiteral("ver=%1").arg(c.ver));
    }
    // 3. 最小合法：无 Ver 仅 Web 域名
    {
        bool ok = false;
        const UpdateChecker::Config c =
            UpdateChecker::ParseConfig(QByteArrayLiteral("UrlList=https://only.example\n"), &ok);
        Check(QStringLiteral("ParseConfig 仅 UrlList -> ok 且 ver=0"),
              ok && c.ok && c.ver == 0
                  && c.webUrls == QStringList({QStringLiteral("https://only.example")}),
              QStringLiteral("ver=%1 web=%2").arg(c.ver).arg(c.webUrls.join(QStringLiteral("|"))));
    }
    // 4. 缺关键字段：只有 HeaderVer/ProxyApiUrl -> 字段仍解析但 ok=false
    {
        bool ok = true;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(
            QByteArrayLiteral("HeaderVer=1.0\nProxyApiUrl=https://p.example\n"), &ok);
        Check(QStringLiteral("ParseConfig 缺 Ver/域名表 -> ok=false（字段仍解析）"),
              !ok && !c.ok && c.headerVer == QLatin1String("1.0")
                  && c.proxyApi == QLatin1String("https://p.example") && c.webUrls.isEmpty()
                  && c.apiUrls.isEmpty(),
              QStringLiteral("ok=%1 header=%2 proxy=%3").arg(BoolStr(ok), c.headerVer, c.proxyApi));
    }
    // 5. 空 / 空白 / 纯注释
    {
        const QList<QByteArray> inputs = {
            QByteArray(),
            QByteArrayLiteral("   \n\t\r\n"),
            QByteArrayLiteral("# Ver=9\n#UrlList=https://x\n"),
        };
        int bad = 0;
        for (const QByteArray &input : inputs) {
            bool ok = true;
            const UpdateChecker::Config c = UpdateChecker::ParseConfig(input, &ok);
            if (ok || c.ok || c.ver != 0)
                ++bad;
        }
        Check(QStringLiteral("ParseConfig 空/空白/纯注释输入 -> ok=false"), bad == 0,
              QStringLiteral("失败输入数=%1").arg(bad));
    }
    // 6. 非法 JSON（实现协议是 key=value，不是 JSON）
    {
        bool ok = true;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(
            QByteArrayLiteral("{\"Ver\": 99, \"UrlList\": \"https://x.example\"}"), &ok);
        Check(QStringLiteral("ParseConfig JSON 文本 -> ok=false（格式为 key=value）"),
              !ok && !c.ok && c.ver == 0 && c.webUrls.isEmpty(),
              QStringLiteral("ok=%1 ver=%2 web=%3")
                  .arg(BoolStr(ok))
                  .arg(c.ver)
                  .arg(c.webUrls.size()));
    }
    // 7. 含额外/未知字段：忽略但 ok 仍成立
    {
        bool ok = false;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(
            QByteArrayLiteral("Ver=5\nUnknownKey=foo\nFutureKey=1\n"), &ok);
        Check(QStringLiteral("ParseConfig 额外字段忽略"), ok && c.ok && c.ver == 5,
              QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));
    }
    // 8. 版本非数字 / 负数 / 0
    {
        bool ok = true;
        UpdateChecker::Config c =
            UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=abc\n"), &ok);
        Check(QStringLiteral("ParseConfig Ver 非数字且无域名 -> ok=false, ver=0"),
              !ok && !c.ok && c.ver == 0, QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));

        ok = true;
        c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=abc\nUrlList=https://a.example\n"), &ok);
        Check(QStringLiteral("ParseConfig Ver 非数字但有 UrlList -> ok=true, ver=0"),
              ok && c.ok && c.ver == 0 && c.webUrls.size() == 1,
              QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));

        ok = true;
        c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=12abc\n"), &ok);
        Check(QStringLiteral("ParseConfig Ver 尾部非数字 -> ok=false, ver=0"),
              !ok && !c.ok && c.ver == 0, QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));

        ok = true;
        c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=-1\n"), &ok);
        Check(QStringLiteral("ParseConfig Ver 负数 -> ok=false, ver=-1"),
              !ok && !c.ok && c.ver == -1, QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));

        ok = true;
        c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=0\n"), &ok);
        Check(QStringLiteral("ParseConfig Ver=0 -> ok=false"),
              !ok && !c.ok && c.ver == 0, QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));
    }
    // 9. 空格/CRLF/空域名项裁剪
    {
        bool ok = false;
        const UpdateChecker::Config c = UpdateChecker::ParseConfig(
            QByteArrayLiteral("Ver = 12 \r\nUrlList = https://a.example , , https://b.example \r\n"),
            &ok);
        Check(QStringLiteral("ParseConfig 空白与 CRLF 裁剪"),
              ok && c.ok && c.ver == 12
                  && c.webUrls
                         == QStringList({QStringLiteral("https://a.example"),
                                         QStringLiteral("https://b.example")}),
              QStringLiteral("ok=%1 ver=%2 web=%3")
                  .arg(BoolStr(ok))
                  .arg(c.ver)
                  .arg(c.webUrls.join(QStringLiteral("|"))));
    }
    // 10. 无 '=' / 以 '=' 开头行忽略；重复键后者覆盖
    {
        bool ok = true;
        UpdateChecker::Config c =
            UpdateChecker::ParseConfig(QByteArrayLiteral("garbage\n=Value\nVer=3\n"), &ok);
        Check(QStringLiteral("ParseConfig 无=行忽略，Ver=3 生效"), ok && c.ok && c.ver == 3,
              QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));
        ok = true;
        c = UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=1\nVer=2\n"), &ok);
        Check(QStringLiteral("ParseConfig 重复键后值覆盖"), ok && c.ok && c.ver == 2,
              QStringLiteral("ok=%1 ver=%2").arg(BoolStr(ok)).arg(c.ver));
    }
    // 11. ok 指针可空 + 空 UrlList 项被剔除
    {
        const UpdateChecker::Config c =
            UpdateChecker::ParseConfig(QByteArrayLiteral("Ver=7\n"), nullptr);
        Check(QStringLiteral("ParseConfig ok 指针为空不崩溃"), c.ok && c.ver == 7,
              QStringLiteral("ok=%1 ver=%2").arg(BoolStr(c.ok)).arg(c.ver));
        bool ok = true;
        const UpdateChecker::Config emptyList = UpdateChecker::ParseConfig(
            QByteArrayLiteral("UrlList=, ,\nVer=1\n"), &ok);
        Check(QStringLiteral("ParseConfig 空 UrlList 项剔除"),
              ok && emptyList.ok && emptyList.webUrls.isEmpty() && emptyList.apiUrls.isEmpty(),
              QStringLiteral("ok=%1 web=%2").arg(BoolStr(ok)).arg(emptyList.webUrls.size()));
    }
}

void TestFileNameFromUrl()
{
    struct Case
    {
        const char *url;
        const char *want;
    };
    const Case cases[] = {
        {"https://example.com/dir/JMComic-update.zip", "JMComic-update.zip"},
        {"https://example.com/dir/", "update-package.bin"},
        {"", "update-package.bin"},
        {"https://example.com/a/my file (1).zip", "myfile1.zip"},
        {"https://example.com/.hidden", "hidden"},
        {"https://example.com/a/../../etc/passwd", "passwd"},
    };
    for (const Case &c : cases) {
        const QString url = QString::fromLatin1(c.url);
        const QString got = UpdateChecker::FileNameFromUrl(url);
        const QString want = QString::fromLatin1(c.want);
        Check(QStringLiteral("FileNameFromUrl(\"%1\") == \"%2\"").arg(url).arg(want),
              got == want, QStringLiteral("got=\"%1\"").arg(got));
    }
    const QString longUrl = QStringLiteral("https://example.com/")
                            + QString(130, QLatin1Char('a')) + QStringLiteral(".zip");
    const QString longName = UpdateChecker::FileNameFromUrl(longUrl);
    Check(QStringLiteral("FileNameFromUrl 超长文件名截断到 120 且保留后缀"),
          longName.size() == 120 && longName.endsWith(QStringLiteral(".zip")),
          QStringLiteral("len=%1 name=%2").arg(longName.size()).arg(longName));
}

void TestUpdateCheckerStatics()
{
    QCoreApplication::setApplicationVersion(QString());
    Check(QStringLiteral("ApplicationVersion 空版本回退 0.0"),
          UpdateChecker::ApplicationVersion() == QLatin1String("0.0"),
          UpdateChecker::ApplicationVersion());

    qunsetenv("JM_UPDATE_BASE");
    const QStringList defaults = UpdateChecker::DefaultBases();
    Check(QStringLiteral("DefaultBases 默认 3 个线上 base"),
          defaults.size() == 3
              && defaults.first() == QLatin1String("https://app.jpacg.cc/JMComic"),
          defaults.join(QStringLiteral(",")));
    qputenv("JM_UPDATE_BASE", " http://127.0.0.1:1/a ,, http://127.0.0.1:2/b ");
    const QStringList envBases = UpdateChecker::DefaultBases();
    Check(QStringLiteral("DefaultBases 读取 JM_UPDATE_BASE 并裁剪空项"),
          envBases
              == QStringList({QStringLiteral("http://127.0.0.1:1/a"),
                              QStringLiteral("http://127.0.0.1:2/b")}),
          envBases.join(QStringLiteral("|")));
    qputenv("JM_UPDATE_BASE", " , ");
    const QStringList fallback = UpdateChecker::DefaultBases();
    Check(QStringLiteral("DefaultBases 环境变量全空回退默认"), fallback == defaults,
          fallback.join(QStringLiteral("|")));
    qunsetenv("JM_UPDATE_BASE");

    UpdateChecker checker;
    const QStringList def = checker.Bases();
    checker.SetBases({});
    Check(QStringLiteral("SetBases 空列表不修改现有 base"),
          checker.Bases() == def && def.size() == 3, checker.Bases().join(QStringLiteral("|")));
    const QStringList two = {QStringLiteral("http://127.0.0.1:1"),
                             QStringLiteral("http://127.0.0.1:2")};
    checker.SetBases(two);
    Check(QStringLiteral("SetBases 设置自定义列表"), checker.Bases() == two);

    qunsetenv("JM_APP_VERSION");
    Check(QStringLiteral("ReleaseLine 默认 v1.3.7"),
          UpdateChecker::ReleaseLine() == QLatin1String("v1.3.7"), UpdateChecker::ReleaseLine());
    qputenv("JM_APP_VERSION", " v2.3.4 ");
    Check(QStringLiteral("ReleaseLine 读取 JM_APP_VERSION 并裁剪"),
          UpdateChecker::ReleaseLine() == QLatin1String("v2.3.4"), UpdateChecker::ReleaseLine());
    qputenv("JM_APP_VERSION", "v1.3.7");
}

}  // namespace

int main(int argc, char *argv[])
{
    // 配置/数据隔离：在任何 AppPaths / ProxyConfig 访问之前设好，
    // 绝不读写真实的 ui.ini / session.ini / 数据目录。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_update"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    QTemporaryDir isoRoot(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("jm-host-update-XXXXXX")));
    if (!isoRoot.isValid()) {
        Skip(QStringLiteral("隔离临时目录创建"), QStringLiteral("QTemporaryDir 不可用"));
        PrintSummary();
        return kExitEnv;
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
    if (!isolated) {
        Skip(QStringLiteral("配置/数据目录隔离到临时目录"),
             QStringLiteral("config=%1 data=%2").arg(gotCfg, gotData));
        PrintSummary();
        return kExitEnv;
    }
    Check(QStringLiteral("配置/数据目录隔离到临时目录"), true);

    // 宿主可能配置了系统代理；本测试必须直连 127.0.0.1。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    PackageServer server;
    if (!server.Start()) {
        Skip(QStringLiteral("本地 HTTP 服务启动"), QStringLiteral("QTcpServer::listen 失败"));
        PrintSummary();
        return kExitEnv;
    }
    std::printf("local http server: %s\n", server.Url(QString()).toUtf8().constData());

    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-update-XXXXXX")));
    if (!tmp.isValid()) {
        Skip(QStringLiteral("临时目录创建"), QStringLiteral("QTemporaryDir 不可用"));
        PrintSummary();
        return kExitEnv;
    }

    // ---------------------------------------------------------------- /pkg
    {
        const QString dest = tmp.filePath(QStringLiteral("ok/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/pkg")), dest, kPackageSha);

        Check(QStringLiteral("/pkg 正确包下载成功"), r.ok, r.err);
        Check(QStringLiteral("/pkg cancelled=false"), !r.cancelled);
        Check(QStringLiteral("/pkg 进度回调到达完整大小"),
              r.progressCalls > 0 && r.lastDone == kPackage.size()
                  && r.lastTotal == kPackage.size(),
              QStringLiteral("calls=%1 lastDone=%2 lastTotal=%3 size=%4")
                  .arg(r.progressCalls)
                  .arg(r.lastDone)
                  .arg(r.lastTotal)
                  .arg(kPackage.size()));

        QByteArray got;
        const bool readOk = ReadFile(dest, &got);
        Check(QStringLiteral("/pkg 最终文件存在且可读"), readOk);
        Check(QStringLiteral("/pkg 文件大小一致"), readOk && got.size() == kPackage.size(),
              QStringLiteral("got=%1 want=%2").arg(got.size()).arg(kPackage.size()));
        Check(QStringLiteral("/pkg 文件字节完全一致"), readOk && got == kPackage);
        Check(QStringLiteral("/pkg 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ------------------------------------------------------------- /badsha
    {
        const QString dest = tmp.filePath(QStringLiteral("badsha/JMComic-update.zip"));
        RemoveArtifacts(dest);
        const QString wrongSha = QString(64, QLatin1Char('0'));

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/badsha")), dest, wrongSha);

        Check(QStringLiteral("/badsha 错误 sha256 判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/badsha 给出 sha256 错误信息"),
              r.err.contains(QStringLiteral("sha256"), Qt::CaseInsensitive), r.err);
        Check(QStringLiteral("/badsha 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/badsha 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // -------------------------------------------------------------- /trunc
    {
        const QString dest = tmp.filePath(QStringLiteral("trunc/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/trunc")), dest, kPackageSha);

        Check(QStringLiteral("/trunc 截断响应判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/trunc 给出错误信息"), !r.err.isEmpty());
        Check(QStringLiteral("/trunc 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/trunc 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ------------------------------------------------------------ /status0
    {
        const QString dest = tmp.filePath(QStringLiteral("status0/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/status0")), dest, kPackageSha);

        Check(QStringLiteral("/status0 无 HTTP 状态判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/status0 给出错误信息"), !r.err.isEmpty());
        Check(QStringLiteral("/status0 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/status0 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ------------------------------------------------------------- /cancel
    {
        const QString dest = tmp.filePath(QStringLiteral("cancel/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/cancel")), dest, kPackageSha, 500);

        Check(QStringLiteral("/cancel 取消后判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        // 取消判定必须成立：update_checker.cpp 曾用 QLatin1String("已取消") 比较
        // UTF-8 中文（Latin-1 装不下中文，被截断），cancelled 出参恒为 false。
        // 已改成 QStringLiteral；这里把它从 INFO 升级为断言，防止回归。
        Check(QStringLiteral("/cancel 取消出参 cancelled=true"), r.cancelled,
              QStringLiteral("cancelled=%1").arg(r.cancelled));
        Check(QStringLiteral("/cancel 错误信息包含取消"),
              r.err.contains(QStringLiteral("取消")), r.err);
        Check(QStringLiteral("/cancel 快速中止（<5s）"), r.elapsedMs < 5000,
              QStringLiteral("elapsed=%1ms").arg(r.elapsedMs));
        Check(QStringLiteral("/cancel 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/cancel 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ---------------------------------------------------------------- /404
    {
        const QString dest = tmp.filePath(QStringLiteral("notfound/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/404")), dest, kPackageSha);

        Check(QStringLiteral("/404 判定失败"), !r.ok, QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/404 错误信息含 404/Not Found"),
              r.err.contains(QStringLiteral("404"))
                  || r.err.contains(QStringLiteral("Not Found"), Qt::CaseInsensitive),
              r.err);
        Check(QStringLiteral("/404 cancelled=false"), !r.cancelled);
        Check(QStringLiteral("/404 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/404 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ---------------------------------------------------------------- /html
    {
        const QString dest = tmp.filePath(QStringLiteral("html/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/html")), dest, kPackageSha);

        Check(QStringLiteral("/html 200 错误页判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/html 错误信息指明不是安装包/text/html"),
              r.err.contains(QStringLiteral("不是安装包"))
                  && r.err.contains(QStringLiteral("text/html"), Qt::CaseInsensitive),
              r.err);
        Check(QStringLiteral("/html 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/html 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // --------------------------------------------------------------- /empty
    {
        const QString dest = tmp.filePath(QStringLiteral("empty/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/empty")), dest, kPackageSha);

        Check(QStringLiteral("/empty 空正文判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/empty 错误信息含为空"), r.err.contains(QStringLiteral("为空")), r.err);
        Check(QStringLiteral("/empty 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/empty 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // ------------------------------------------------------------ /oversize
    {
        // Content-Length 构造为 kMaxPackageBytes + 1（2 GiB + 1），服务端只发 1024 字节
        // 并保持连接 2.5s：客户端必须在 downloadProgress/Content-Length 检查处提前中止。
        const QString dest = tmp.filePath(QStringLiteral("oversize/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/oversize")), dest, kPackageSha);

        Check(QStringLiteral("/oversize 超 kMaxPackageBytes 判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/oversize 错误信息含上限"), r.err.contains(QStringLiteral("上限")),
              r.err);
        Check(QStringLiteral("/oversize 提前中止（<2000ms，不等服务端断开）"),
              r.elapsedMs < 2000,
              QStringLiteral("elapsed=%1ms err=%2").arg(r.elapsedMs).arg(r.err));
        Check(QStringLiteral("/oversize 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/oversize 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));
    }

    // --------------------------------------------------------------- /nolen
    {
        // 无 Content-Length 的流式正文（1.5 MiB）配合小上限 1 MiB：命中正文累计上限分支。
        qputenv("JM_UPDATE_MAX_PACKAGE_BYTES", "1048576");
        const QString dest = tmp.filePath(QStringLiteral("nolen/JMComic-update.zip"));
        RemoveArtifacts(dest);

        const DownloadResult r = RunDownload(
            server.Url(QStringLiteral("/nolen")), dest, kPackageSha);

        Check(QStringLiteral("/nolen 响应体超可配置上限判定失败"), !r.ok,
              QStringLiteral("返回值=%1").arg(r.ok));
        Check(QStringLiteral("/nolen 错误信息含大小上限"),
              r.err.contains(QStringLiteral("大小上限")), r.err);
        Check(QStringLiteral("/nolen 不留下最终包"), !QFileInfo::exists(dest));
        Check(QStringLiteral("/nolen 不留下 .part"),
              !QFileInfo::exists(dest + QStringLiteral(".part")));

        // 同一上限下 200 KiB 正常包仍成功：证明环境变量生效且不是无条件拒绝。
        const QString destOk = tmp.filePath(QStringLiteral("nolen-ok/JMComic-update.zip"));
        RemoveArtifacts(destOk);
        const DownloadResult ok = RunDownload(
            server.Url(QStringLiteral("/pkg")), destOk, kPackageSha);
        Check(QStringLiteral("/nolen 上限内 /pkg 仍成功"), ok.ok, ok.err);
        QByteArray got;
        const bool readOk = ReadFile(destOk, &got);
        Check(QStringLiteral("/nolen 上限内落盘字节一致"), readOk && got == kPackage,
              QStringLiteral("got=%1 want=%2").arg(got.size()).arg(kPackage.size()));
        qunsetenv("JM_UPDATE_MAX_PACKAGE_BYTES");
    }

    // ------------------------------------------------ /timeout 与 /slowhead
    {
        // 客户端静默超时收紧为 400ms（环境变量覆盖，默认 180s）。
        qputenv("JM_UPDATE_IDLE_TIMEOUT_MS", "400");
        {
            const QString dest = tmp.filePath(QStringLiteral("timeout/JMComic-update.zip"));
            RemoveArtifacts(dest);

            const DownloadResult r = RunDownload(
                server.Url(QStringLiteral("/timeout")), dest, kPackageSha);

            Check(QStringLiteral("/timeout 静默超时判定失败"), !r.ok,
                  QStringLiteral("返回值=%1").arg(r.ok));
            Check(QStringLiteral("/timeout 错误信息含超时"), r.err.contains(QStringLiteral("超时")),
                  r.err);
            Check(QStringLiteral("/timeout 未误标为取消"), !r.cancelled);
            Check(QStringLiteral("/timeout 在短超时内返回（300-3000ms）"),
                  r.elapsedMs >= 300 && r.elapsedMs < 3000,
                  QStringLiteral("elapsed=%1ms").arg(r.elapsedMs));
            Check(QStringLiteral("/timeout 不留下最终包"), !QFileInfo::exists(dest));
            Check(QStringLiteral("/timeout 不留下 .part"),
                  !QFileInfo::exists(dest + QStringLiteral(".part")));
        }
        {
            // /slowhead 延迟 1500ms 才发响应：400ms 静默超时应先失败，证明是客户端超时。
            const QString dest = tmp.filePath(QStringLiteral("slowhead/JMComic-update.zip"));
            RemoveArtifacts(dest);

            const DownloadResult r = RunDownload(
                server.Url(QStringLiteral("/slowhead")), dest, kPackageSha);

            Check(QStringLiteral("/slowhead 服务端延迟超过客户端超时判定失败"), !r.ok,
                  QStringLiteral("返回值=%1").arg(r.ok));
            Check(QStringLiteral("/slowhead 错误信息含超时"), r.err.contains(QStringLiteral("超时")),
                  r.err);
            Check(QStringLiteral("/slowhead 早于服务端响应返回（<1500ms）"),
                  r.elapsedMs < 1500, QStringLiteral("elapsed=%1ms").arg(r.elapsedMs));
            Check(QStringLiteral("/slowhead 不留下最终包"), !QFileInfo::exists(dest));
            Check(QStringLiteral("/slowhead 不留下 .part"),
                  !QFileInfo::exists(dest + QStringLiteral(".part")));
        }
        qunsetenv("JM_UPDATE_IDLE_TIMEOUT_MS");
    }

    // ----------------------------------------- DownloadPackage 入参守卫分支
    {
        const int reqBefore = server.Requests().size();
        const QString guardDest = tmp.filePath(QStringLiteral("guard/JMComic-update.zip"));
        RemoveArtifacts(guardDest);

        // 守卫 1：空 url / QUrl 非法 / scheme 为空 / 非 http(s) scheme
        struct BadUrlCase
        {
            QString url;
            bool needHttpSchemeWord;
        };
        const QList<BadUrlCase> badUrls = {
            {QStringLiteral("/local/path/pkg.zip"), false},
            {QStringLiteral("http://[bad"), false},
            {QStringLiteral("file:///C:/Windows/win.ini"), true},
            {QStringLiteral("ftp://127.0.0.1/pkg.zip"), true},
            {QStringLiteral("C:/temp/pkg.zip"), true},
        };
        {
            const DownloadResult r = RunDownloadDirect(QString(), guardDest, kPackageSha);
            Check(QStringLiteral("守卫: 空 url 拒绝且错误含地址非法"),
                  !r.ok && r.err.contains(QStringLiteral("地址非法")) && r.progressCalls == 0
                      && !r.cancelled,
                  r.err);
            Check(QStringLiteral("守卫: 空 url 不创建文件"),
                  !QFileInfo::exists(guardDest)
                      && !QFileInfo::exists(guardDest + QStringLiteral(".part")));
        }
        for (const BadUrlCase &c : badUrls) {
            RemoveArtifacts(guardDest);
            const DownloadResult r = RunDownloadDirect(c.url, guardDest, kPackageSha);
            const bool errOk = r.err.contains(QStringLiteral("地址非法"))
                && (!c.needHttpSchemeWord || r.err.contains(QStringLiteral("http/https")));
            Check(QStringLiteral("守卫: 非法/非 http(s) url 拒绝 (%1)").arg(c.url),
                  !r.ok && errOk && r.progressCalls == 0 && !r.cancelled,
                  QStringLiteral("ok=%1 err=%2").arg(BoolStr(r.ok), r.err));
            Check(QStringLiteral("守卫: 拒绝 url 不创建文件 (%1)").arg(c.url),
                  !QFileInfo::exists(guardDest)
                      && !QFileInfo::exists(guardDest + QStringLiteral(".part")));
        }

        // 守卫 2：空落盘路径
        {
            const DownloadResult r = RunDownloadDirect(
                server.Url(QStringLiteral("/pkg")), QString(), kPackageSha);
            Check(QStringLiteral("守卫: 空落盘路径拒绝且错误含落盘路径为空"),
                  !r.ok && r.err.contains(QStringLiteral("落盘路径为空")) && r.progressCalls == 0
                      && !r.cancelled,
                  r.err);
        }

        // 守卫 3：sha 缺失/全空白
        const QStringList missingShas = {QString(), QStringLiteral("   \t ")};
        for (const QString &sha : missingShas) {
            RemoveArtifacts(guardDest);
            const DownloadResult r =
                RunDownloadDirect(server.Url(QStringLiteral("/pkg")), guardDest, sha);
            Check(QStringLiteral("守卫: 缺失/空白 sha 拒绝（\"%1\"）").arg(sha),
                  !r.ok && r.err.contains(QStringLiteral("sha256")) && r.progressCalls == 0
                      && !r.cancelled,
                  r.err);
            Check(QStringLiteral("守卫: 缺失 sha 不创建文件（\"%1\"）").arg(sha),
                  !QFileInfo::exists(guardDest)
                      && !QFileInfo::exists(guardDest + QStringLiteral(".part")));
        }

        // 守卫 4：sha256 格式非法（长度/非十六进制）
        const QStringList badShas = {
            QString(63, QLatin1Char('a')),
            QString(63, QLatin1Char('a')) + QLatin1Char('g'),
            QString(65, QLatin1Char('0')),
            QStringLiteral("0x") + QString(62, QLatin1Char('0')),
        };
        for (const QString &sha : badShas) {
            RemoveArtifacts(guardDest);
            const DownloadResult r =
                RunDownloadDirect(server.Url(QStringLiteral("/pkg")), guardDest, sha);
            Check(QStringLiteral("守卫: 非法 sha 格式拒绝（len=%1）").arg(sha.size()),
                  !r.ok && r.err.contains(QStringLiteral("格式非法")) && r.progressCalls == 0
                      && !r.cancelled,
                  r.err);
            Check(QStringLiteral("守卫: 非法 sha 不创建文件（len=%1）").arg(sha.size()),
                  !QFileInfo::exists(guardDest)
                      && !QFileInfo::exists(guardDest + QStringLiteral(".part")));
        }

        // 守卫 5：目录创建失败（父路径被普通文件占位）
        {
            const QString blocker = tmp.filePath(QStringLiteral("guard-blocker"));
            {
                QFile f(blocker);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    f.write("x");
                    f.close();
                }
            }
            const QString dest =
                tmp.filePath(QStringLiteral("guard-blocker/sub/JMComic-update.zip"));
            const DownloadResult r =
                RunDownloadDirect(server.Url(QStringLiteral("/pkg")), dest, kPackageSha);
            Check(QStringLiteral("守卫: 目录创建失败拒绝且错误含无法创建目录"),
                  !r.ok && r.err.contains(QStringLiteral("无法创建目录")) && r.progressCalls == 0
                      && !r.cancelled,
                  r.err);
            Check(QStringLiteral("守卫: 目录创建失败不创建文件"),
                  !QFileInfo::exists(dest)
                      && !QFileInfo::exists(dest + QStringLiteral(".part")));
        }

        // 额外健壮性：.part 路径被目录占用 -> 无法写入临时文件
        {
            const QString dest = tmp.filePath(QStringLiteral("guard-part/JMComic-update.zip"));
            QDir().mkpath(QFileInfo(dest).absolutePath());
            const QString partDir = dest + QStringLiteral(".part");
            QDir().mkpath(partDir);
            const DownloadResult r =
                RunDownloadDirect(server.Url(QStringLiteral("/pkg")), dest, kPackageSha);
            Check(QStringLiteral("守卫: 临时文件不可写拒绝且错误含无法写入临时文件"),
                  !r.ok && r.err.contains(QStringLiteral("无法写入临时文件")) && r.progressCalls == 0,
                  r.err);
            Check(QStringLiteral("守卫: 临时文件不可写不留下最终包"),
                  !QFileInfo::exists(dest) && QFileInfo(partDir).isDir());
            QDir().rmdir(partDir);
            QDir().rmdir(QFileInfo(dest).absolutePath());
        }

        Check(QStringLiteral("守卫: 拒绝分支均未触达网络（无新增请求）"),
              server.Requests().size() == reqBefore,
              QStringLiteral("before=%1 after=%2").arg(reqBefore).arg(server.Requests().size()));

        // 空 progress/cancel 回调 + 空 err/cancelled 出参：正常下载成功且不崩溃
        {
            const QString dest = tmp.filePath(QStringLiteral("bare/JMComic-update.zip"));
            RemoveArtifacts(dest);
            const DownloadResult r =
                RunDownloadBare(server.Url(QStringLiteral("/pkg")), dest, kPackageSha);
            Check(QStringLiteral("空 progress/cancel 与空出参: /pkg 成功"), r.ok);
            QByteArray got;
            const bool readOk = ReadFile(dest, &got);
            Check(QStringLiteral("空 progress/cancel 与空出参: 落盘字节一致"),
                  readOk && got == kPackage,
                  QStringLiteral("got=%1 want=%2").arg(got.size()).arg(kPackage.size()));
            Check(QStringLiteral("空 progress/cancel 与空出参: 不留 .part"),
                  !QFileInfo::exists(dest + QStringLiteral(".part")));
        }
    }

    // ------------------------------------------------------ 纯函数表驱动
    std::printf("\n-- VersionWeight / IsNewer / ParseVersionText / ParseConfig --\n");
    TestVersionWeight();
    TestIsNewer();
    TestVersionOrdering();
    TestParseVersionText();
    TestParseConfig();
    TestFileNameFromUrl();
    TestUpdateCheckerStatics();

    // --------------------------- UpdateChecker::Check / FetchConfig / RotateBase
    std::printf("\n-- UpdateChecker::Check / FetchConfig / RotateBase --\n");
    qputenv("JM_APP_VERSION", "v1.3.7");
    qunsetenv("JM_UPDATE_PRERELEASE");
    qunsetenv("JM_UPDATE_BASE");

    // Check：远端更新 -> CheckFinished(hasUpdate) + 自动拉 changelog
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.9\n");
        server.changelogBody_ = kChangelogBody;
        server.changelogStatus_ = 200;
        server.versionDelayMs_ = 0;
        server.ClearRequests();

        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        checker.SetPreRelease(false);

        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 新版本: CheckFinished ok/hasUpdate"),
              r.finished && r.ok && r.hasUpdate,
              QStringLiteral("finished=") + BoolStr(r.finished) + QStringLiteral(" ok=")
                  + BoolStr(r.ok) + QStringLiteral(" hasUpdate=") + BoolStr(r.hasUpdate)
                  + QStringLiteral(" err=") + r.error);
        Check(QStringLiteral("Check 新版本: newVersion=v1.3.9"),
              r.newVersion == QLatin1String("v1.3.9"), r.newVersion);
        const QString verReq =
            server.Requests().isEmpty() ? QString() : server.Requests().first();
        Check(QStringLiteral("Check 请求 /version.txt 带 version/platform 查询串"),
              verReq.startsWith(QLatin1String("/version.txt?"))
                  && verReq.contains(QStringLiteral("version=v1.3.7"))
                  && verReq.contains(QStringLiteral("platform=")),
              verReq);
        Check(QStringLiteral("Check 新版本: ChangelogReady ok 且拿到正文"),
              r.changelogReady && r.changelogOk
                  && r.changelogVersion == QLatin1String("v1.3.9")
                  && r.changelogText.contains(QStringLiteral("测试更新日志第一行")),
              QStringLiteral("ready=") + BoolStr(r.changelogReady) + QStringLiteral(" ok=")
                  + BoolStr(r.changelogOk) + QStringLiteral(" ver=") + r.changelogVersion
                  + QStringLiteral(" err=") + r.changelogError);
        Check(QStringLiteral("Check 新版本: 拉取 /v1.3.9.txt 日志"),
              server.CountRequests(QStringLiteral("/v1.3.9.txt?")) == 1,
              server.Requests().join(QStringLiteral(" , ")));
    }

    // Check：远端与本地同版本 -> ok=true, hasUpdate=false，不拉 changelog
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.7\n");
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 同版本: ok=true hasUpdate=false"),
              r.finished && r.ok && !r.hasUpdate && r.newVersion == QLatin1String("v1.3.7"),
              QStringLiteral("ok=") + BoolStr(r.ok) + QStringLiteral(" hasUpdate=")
                  + BoolStr(r.hasUpdate) + QStringLiteral(" ver=") + r.newVersion
                  + QStringLiteral(" err=") + r.error);
        Check(QStringLiteral("Check 同版本: 不拉取 changelog"),
              !r.changelogReady && server.Requests().size() == 1,
              server.Requests().join(QStringLiteral(" , ")));
    }

    // Check：远端更旧
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.2\n");
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 旧版本: ok=true hasUpdate=false newVersion=v1.3.2"),
              r.finished && r.ok && !r.hasUpdate && r.newVersion == QLatin1String("v1.3.2"),
              QStringLiteral("ok=") + BoolStr(r.ok) + QStringLiteral(" hasUpdate=")
                  + BoolStr(r.hasUpdate) + QStringLiteral(" ver=") + r.newVersion);
    }

    // Check：返回 HTML 错误页（200 text/html） -> 版本格式不符
    {
        server.versionBody_ = QByteArrayLiteral("<html><body>502 Bad Gateway</body></html>");
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check HTML 错误页: ok=false 且报版本文件格式不符"),
              r.finished && !r.ok && !r.hasUpdate && r.newVersion.isEmpty()
                  && r.error.contains(QStringLiteral("版本文件格式不符")),
              r.error);
        Check(QStringLiteral("Check HTML 错误页: 不拉取 changelog"),
              !r.changelogReady && server.Requests().size() == 1,
              server.Requests().join(QStringLiteral(" , ")));
    }

    // Check：预发布通道（SetPreRelease -> /version_pre.txt，比较第四段）
    {
        server.preVersionBody_ = QByteArrayLiteral("v1.3.7.5\n");
        server.changelogStatus_ = 200;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        checker.SetPreRelease(true);
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 预发布: 请求 /version_pre.txt 而非 /version.txt"),
              server.CountRequests(QStringLiteral("/version_pre.txt?")) == 1
                  && server.CountRequests(QStringLiteral("/version.txt?")) == 0,
              server.Requests().join(QStringLiteral(" , ")));
        Check(QStringLiteral("Check 预发布: 1.3.7.5 > 1.3.7 且拉取 /v1.3.7.5.txt"),
              r.finished && r.ok && r.hasUpdate
                  && r.newVersion == QLatin1String("v1.3.7.5") && r.changelogReady
                  && r.changelogOk
                  && server.CountRequests(QStringLiteral("/v1.3.7.5.txt?")) == 1,
              QStringLiteral("finished=") + BoolStr(r.finished) + QStringLiteral(" ok=")
                  + BoolStr(r.ok) + QStringLiteral(" hasUpdate=") + BoolStr(r.hasUpdate)
                  + QStringLiteral(" ver=") + r.newVersion + QStringLiteral(" cl=")
                  + BoolStr(r.changelogOk) + QStringLiteral(" err=") + r.changelogError);
    }

    // Check：非预发布忽略第四段（v1.3.7.5 与 v1.3.7 权重相同）
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.7.5\n");
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        checker.SetPreRelease(false);
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 非预发布忽略第四段（v1.3.7.5 == v1.3.7）"),
              r.finished && r.ok && !r.hasUpdate && r.newVersion == QLatin1String("v1.3.7.5"),
              QStringLiteral("ok=") + BoolStr(r.ok) + QStringLiteral(" hasUpdate=")
                  + BoolStr(r.hasUpdate) + QStringLiteral(" ver=") + r.newVersion);
    }

    // Check：changelog 拉取失败不影响 CheckFinished(hasUpdate)
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.9\n");
        server.changelogStatus_ = 404;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        const CheckRun r = RunCheck(checker);
        server.changelogStatus_ = 200;
        Check(QStringLiteral("Check changelog 404: CheckFinished 仍 ok+hasUpdate"),
              r.finished && r.ok && r.hasUpdate && r.newVersion == QLatin1String("v1.3.9"),
              r.error);
        Check(QStringLiteral("Check changelog 404: ChangelogReady ok=false 且错误含 404"),
              r.changelogReady && !r.changelogOk && r.changelogError.contains(QStringLiteral("404")),
              r.changelogError);
    }

    // Check：HTTP 404 不触发 base 轮换（已连上，不是传输层失败）
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.9\n");
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QStringLiteral("/missingbase")), server.Url(QString())});
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check HTTP 404: 判定失败且错误含 404"),
              r.finished && !r.ok && !r.hasUpdate && r.error.contains(QStringLiteral("404")),
              r.error);
        Check(QStringLiteral("Check HTTP 404: 不轮换到备用 base"),
              server.CountRequests(QStringLiteral("/missingbase/version.txt")) == 1
                  && server.CountRequests(QStringLiteral("/version.txt?")) == 0,
              server.Requests().join(QStringLiteral(" , ")));
        bool rotated = false;
        for (const QString &l : r.logs) {
            if (l.contains(QStringLiteral("update base ->")))
                rotated = true;
        }
        Check(QStringLiteral("Check HTTP 404: 不产生 update base 轮换日志"), !rotated,
              r.logs.join(QStringLiteral(" | ")));
    }

    // Check：非法 base URL 在 GetText 内同步拒绝，不发网络请求
    {
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({QStringLiteral("http://[bad")});
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("Check 非法 base URL 快速失败且错误含 更新地址非法"),
              r.finished && !r.ok && r.error.contains(QStringLiteral("更新地址非法")), r.error);
        Check(QStringLiteral("Check 非法 base URL 不发任何请求"), server.Requests().isEmpty(),
              server.Requests().join(QStringLiteral(" , ")));
    }

    // Check：进行中重复调用被 checking_ 守卫忽略（只发一次请求）
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.7\n");
        server.versionDelayMs_ = 300;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        bool finished = false;
        bool ok = true;
        bool hasUpdate = true;
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        const QMetaObject::Connection conn = QObject::connect(
            &checker, &UpdateChecker::CheckFinished, &loop,
            [&](bool k, bool u, const QString &, const QString &) {
                finished = true;
                ok = k;
                hasUpdate = u;
                loop.quit();
            });
        QTimer::singleShot(60, &checker, [&checker] { checker.Check(); });
        guard.start(3000);
        checker.Check();
        if (!finished)
            loop.exec();
        guard.stop();
        QObject::disconnect(conn);
        server.versionDelayMs_ = 0;
        Check(QStringLiteral("Check 进行中重复调用被忽略（只发一次请求）"),
              finished && ok && !hasUpdate
                  && server.CountRequests(QStringLiteral("/version.txt?")) == 1,
              QStringLiteral("finished=") + BoolStr(finished) + QStringLiteral(" ok=")
                  + BoolStr(ok) + QStringLiteral(" hasUpdate=") + BoolStr(hasUpdate)
                  + QStringLiteral(" reqs=") + server.Requests().join(QStringLiteral(" , ")));
    }

    // RotateBase：主 base 传输层失败 -> 轮换到备用 base 并完成检查/changelog
    {
        server.versionBody_ = QByteArrayLiteral("v1.3.9\n");
        server.changelogStatus_ = 200;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QStringLiteral("/dropbase")), server.Url(QString())});
        const QString backup = server.Url(QString());
        const CheckRun r = RunCheck(checker);
        Check(QStringLiteral("RotateBase 主 base 失败后备用 base 完成检查"),
              r.finished && r.ok && r.hasUpdate && r.newVersion == QLatin1String("v1.3.9"),
              QStringLiteral("finished=") + BoolStr(r.finished) + QStringLiteral(" ok=")
                  + BoolStr(r.ok) + QStringLiteral(" hasUpdate=") + BoolStr(r.hasUpdate)
                  + QStringLiteral(" err=") + r.error);
        bool logOk = false;
        for (const QString &l : r.logs) {
            if (l.contains(QStringLiteral("update base -> ") + backup))
                logOk = true;
        }
        Check(QStringLiteral("RotateBase 轮换日志指向备用 base"), logOk,
              r.logs.join(QStringLiteral(" | ")));
        Check(QStringLiteral("RotateBase 请求顺序：主 base 一次 + 备用 base 一次"),
              server.CountRequests(QStringLiteral("/dropbase/version.txt")) == 1
                  && server.CountRequests(QStringLiteral("/version.txt?")) == 1,
              server.Requests().join(QStringLiteral(" , ")));
        Check(QStringLiteral("RotateBase 备用 base 继续完成 changelog"),
              r.changelogReady && r.changelogOk && r.changelogVersion == QLatin1String("v1.3.9"),
              r.changelogError);

        // baseIndex_ 保留：同一 checker 第二次 Check 直接从备用 base 开始
        server.ClearRequests();
        const CheckRun r2 = RunCheck(checker);
        Check(QStringLiteral("RotateBase 轮换结果保持：第二次 Check 直接打备用 base"),
              r2.finished && r2.ok && r2.hasUpdate
                  && server.CountRequests(QStringLiteral("/dropbase/version.txt")) == 0
                  && server.CountRequests(QStringLiteral("/version.txt?")) == 1,
              server.Requests().join(QStringLiteral(" , ")));
    }

    // RotateBase：两个 base 都传输失败 -> 仅轮换一次，最终失败
    {
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QStringLiteral("/dropbase")),
                          server.Url(QStringLiteral("/dropbase2"))});
        const CheckRun r = RunCheck(checker);
        int rotations = 0;
        for (const QString &l : r.logs) {
            if (l.contains(QStringLiteral("update base ->")))
                ++rotations;
        }
        Check(QStringLiteral("RotateBase 全部 base 失败：最终判定失败且错误非空"),
              r.finished && !r.ok && !r.hasUpdate && !r.error.isEmpty(), r.error);
        Check(QStringLiteral("RotateBase 两个 base 仅轮换一次并各尝试一次"),
              rotations == 1
                  && server.CountRequests(QStringLiteral("/dropbase/version.txt")) == 1
                  && server.CountRequests(QStringLiteral("/dropbase2/version.txt")) == 1,
              QStringLiteral("rotations=") + QString::number(rotations) + QStringLiteral(" reqs=")
                  + server.Requests().join(QStringLiteral(" , ")));
    }

    // RotateBase：单 base 失败不轮换
    {
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QStringLiteral("/dropbase"))});
        const CheckRun r = RunCheck(checker);
        bool rotated = false;
        for (const QString &l : r.logs) {
            if (l.contains(QStringLiteral("update base ->")))
                rotated = true;
        }
        Check(QStringLiteral("RotateBase 单 base 失败不轮换且只请求一次"),
              r.finished && !r.ok && !rotated
                  && server.CountRequests(QStringLiteral("/dropbase/version.txt")) == 1,
              QStringLiteral("ok=") + BoolStr(r.ok) + QStringLiteral(" rotated=")
                  + BoolStr(rotated) + QStringLiteral(" reqs=")
                  + QString::number(server.Requests().size()));
    }

    // FetchConfig：完整配置 -> ConfigReady ok + 字段 + ui.ini 落盘
    {
        server.configBody_ = kConfigBody;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QString())});
        const ConfigRun r = RunFetchConfig(checker);
        Check(QStringLiteral("FetchConfig 完整配置: ConfigReady ok"), r.ready && r.ok,
              r.error);
        const UpdateChecker::Config &c = r.config;
        Check(QStringLiteral("FetchConfig 字段解析"),
              c.ok && c.ver == 99 && c.webUrls.size() == 2 && c.apiUrls.size() == 3
                  && c.imageUrls.size() == 2 && c.headerVer == QLatin1String("9.9.9")
                  && c.verTime == QLatin1String("2027-1-1"),
              QStringLiteral("ver=%1 web=%2 api=%3 img=%4 header=%5")
                  .arg(c.ver)
                  .arg(c.webUrls.size())
                  .arg(c.apiUrls.size())
                  .arg(c.imageUrls.size())
                  .arg(c.headerVer));
        Check(QStringLiteral("FetchConfig LastConfig 已更新"),
              checker.LastConfig().ver == 99 && checker.LastConfig().webUrls.size() == 2);
        Check(QStringLiteral("FetchConfig 请求 /config.txt 带 version 查询串"),
              server.CountRequests(QStringLiteral("/config.txt?version=v1.3.7")) == 1,
              server.Requests().join(QStringLiteral(" , ")));

        QSettings ini(AppPaths::ConfigFile(QStringLiteral("ui.ini")), QSettings::IniFormat);
        const QString savedUrls = ini.value(QStringLiteral("update/webUrls")).toString();
        const QString checkedAt = ini.value(QStringLiteral("update/checkedAt")).toString();
        Check(QStringLiteral("FetchConfig webUrls/ver/checkedAt 写入隔离 ui.ini"),
              ini.value(QStringLiteral("update/ver")).toInt() == 99
                  && savedUrls.contains(QStringLiteral("https://web1.example"))
                  && savedUrls.contains(QStringLiteral("https://web2.example"))
                  && !checkedAt.isEmpty(),
              QStringLiteral("ver=%1 web=%2 checkedAt=%3")
                  .arg(ini.value(QStringLiteral("update/ver")).toInt())
                  .arg(savedUrls, checkedAt));

        // 错误页作为 config：ConfigReady ok=false 且保留上次成功配置
        server.configBody_ = QByteArrayLiteral("<html><body>error</body></html>");
        const ConfigRun bad = RunFetchConfig(checker);
        Check(QStringLiteral("FetchConfig 非法配置: ConfigReady ok=false 且错误含无法解析"),
              bad.ready && !bad.ok && bad.error.contains(QStringLiteral("无法解析")), bad.error);
        Check(QStringLiteral("FetchConfig 非法配置: 上次成功配置保持不变"),
              bad.config.ver == 99 && checker.LastConfig().ver == 99
                  && checker.LastConfig().webUrls.size() == 2,
              QStringLiteral("bad.config.ver=%1 last.ver=%2")
                  .arg(bad.config.ver)
                  .arg(checker.LastConfig().ver));
        server.configBody_ = kConfigBody;
    }

    // FetchConfig：主 base 失败后轮换备用 base 成功
    {
        server.configBody_ = kConfigBody;
        server.ClearRequests();
        UpdateChecker checker;
        checker.SetBases({server.Url(QStringLiteral("/dropbase")), server.Url(QString())});
        const ConfigRun r = RunFetchConfig(checker);
        Check(QStringLiteral("FetchConfig 主 base 失败后轮换备用 base 成功"),
              r.ready && r.ok && r.config.ver == 99
                  && server.CountRequests(QStringLiteral("/dropbase/config.txt")) == 1
                  && server.CountRequests(QStringLiteral("/config.txt?")) == 1,
              QStringLiteral("ready=") + BoolStr(r.ready) + QStringLiteral(" ok=")
                  + BoolStr(r.ok) + QStringLiteral(" reqs=")
                  + server.Requests().join(QStringLiteral(" , ")) + QStringLiteral(" err=")
                  + r.error);
    }

    PrintSummary();
    return g_fail == 0 ? kExitPass : kExitFail;
}