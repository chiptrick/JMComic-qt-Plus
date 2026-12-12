// 下载器 E2E（宿主）：链接真实的 download_manager.cpp / jm_api.cpp。
//
// 覆盖：
//   入队 -> /chapter 页表 -> 2 页落盘 -> Done；页文件字节与同参数重编码一致
//   暂停（页 2 在途）-> 继续：页 1 不重下、页 2 重新请求、最终 Done
//   重复入队（同一 key 两次/两次调用）不产生重复任务、不重复下载页
//   meta 损坏 / 缺 chapterId 的 LoadPersisted 被跳过；运行中的旧任务标 Interrupted
//   <1024B 的半截图在 LoadPersisted/续传里不算完成页，会被重新下载覆盖
//
// 边界（为什么 /chapter 不是由 JmApi 自己发 HTTPS 请求）：
//   JmApi::FetchChapter 硬编码 https://<domain>/chapter，且响应体是
//   AES-token 封装，必须用 token secret + 当次 ts 解密；本地明文 QTcpServer
//   无法提供该 TLS/AES 链路（除非改产品代码，而本任务禁止）。
//   所以：/chapter JSON 仍由本地 QTcpServer 真实提供，测试用产品自己的
//   JmApi::ParseChapterPayload 解析它，再通过真实的 ChapterReady 信号投递；
//   下载器本身（队列、限并发取页、写盘、暂停/续传、meta 持久化）全部走
//   真实实现，图片经真实 TCP + QNetworkAccessManager 下载。API 域名指向
//   一个只接受连接、不回包的本地 sink，确保 FetchChapter 不会打出外网。
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QImage>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <functional>

#include "download_manager.h"
#include "jm_api.h"

namespace {

int g_pass = 0;
int g_fail = 0;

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

void PumpFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool WaitUntil(const std::function<bool()> &pred, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (!pred()) {
        if (t.elapsed() > timeoutMs)
            return false;
        PumpFor(20);
    }
    return true;
}

bool ReadFileBytes(const QString &path, QByteArray *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    *out = f.readAll();
    return true;
}

bool WriteFileBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

bool JpegPreferred()
{
    static const bool jpeg = [] {
        const QList<QByteArray> fmts = QImageWriter::supportedImageFormats();
        return fmts.contains("jpg") || fmts.contains("jpeg");
    }();
    return jpeg;
}

QString PageSuffix()
{
    return JpegPreferred() ? QStringLiteral("jpg") : QStringLiteral("png");
}

// 与 DownloadManager 完全相同的编码参数：JPG q=92，否则 PNG。
QByteArray EncodeLikeDownloader(const QImage &img)
{
    QByteArray out;
    QBuffer buf(&out);
    if (!buf.open(QIODevice::WriteOnly))
        return QByteArray();
    const bool ok = JpegPreferred() ? img.save(&buf, "JPG", 92) : img.save(&buf, "PNG");
    return ok ? out : QByteArray();
}

QByteArray EncodePng(const QImage &img)
{
    QByteArray out;
    QBuffer buf(&out);
    if (!buf.open(QIODevice::WriteOnly))
        return QByteArray();
    return img.save(&buf, "PNG") ? out : QByteArray();
}

struct PageImage
{
    QByteArray png;       // 服务端下发
    QByteArray expected;  // 下载器按自己的格式/质量重编码后应有的字节
};

PageImage MakePage(int seed)
{
    QImage img(160, 120, QImage::Format_RGB32);
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const int r = (x * 255 / (img.width() - 1) + seed * 37) % 256;
            const int g = (y * 255 / (img.height() - 1) + seed * 73) % 256;
            const int b = ((x / 16 + y / 16) % 2) * 120 + seed * 11 % 256;
            img.setPixel(x, y, qRgb(r, g, b));
        }
    }
    PageImage p;
    p.png = EncodePng(img);
    QImage decoded = QImage::fromData(p.png, "PNG");
    p.expected = EncodeLikeDownloader(decoded);
    return p;
}

QString StateOf(const DownloadTask &t)
{
    return t.StateName() + QStringLiteral("(state=%1)").arg(int(t.state));
}

// 本地确定性 HTTP 服务：/chapter 按请求 id 回显最小合法 JSON，页图按路径取字节。
class HttpFixture : public QObject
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

    QString Base() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
    }

    QString HostPort() const
    {
        return QStringLiteral("127.0.0.1:%1").arg(server_.serverPort());
    }

    void SetPage(int chapterId, int page, const QByteArray &body, int delayMs = 0)
    {
        Page p;
        p.body = body;
        p.delayMs = delayMs;
        pages_.insert(PagePath(chapterId, page), p);
    }

    static QString PagePath(int chapterId, int page)
    {
        return QStringLiteral("/media/photos/%1/%2.png")
            .arg(chapterId)
            .arg(page, 5, 10, QLatin1Char('0'));
    }

    int Count(const QString &path) const { return counts_.value(path); }

    QByteArray ChapterJson(const QString &id) const
    {
        QJsonObject o;
        o.insert(QStringLiteral("id"), id);
        o.insert(QStringLiteral("name"), QStringLiteral("Chapter ") + id);
        o.insert(QStringLiteral("images"),
                 QJsonArray{QStringLiteral("00001.png"), QStringLiteral("00002.png")});
        o.insert(QStringLiteral("series"), QJsonArray());
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }

private:
    struct Page
    {
        QByteArray body;
        int delayMs = 0;
    };

    void OnReadyRead(QTcpSocket *sock)
    {
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();
        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;
        const QByteArray head = buf.left(headEnd);
        buf.remove(0, headEnd + 4);
        const QByteArray firstLine = head.left(head.indexOf("\r\n"));
        const QList<QByteArray> parts = firstLine.split(' ');
        if (parts.size() < 2) {
            sock->abort();
            return;
        }
        Handle(sock, QString::fromLatin1(parts.at(1)));
    }

    void Handle(QTcpSocket *sock, const QString &target)
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const int q = target.indexOf(QLatin1Char('?'));
        const QString path = q >= 0 ? target.left(q) : target;
        const QString query = q >= 0 ? target.mid(q + 1) : QString();
        counts_[path] += 1;

        if (path == QLatin1String("/chapter")) {
            QString id = QStringLiteral("0");
            for (const QString &kv : query.split(QLatin1Char('&'), Qt::SkipEmptyParts)) {
                if (kv.startsWith(QLatin1String("id=")))
                    id = kv.mid(3);
            }
            Send(sock, 200, QByteArrayLiteral("application/json"), ChapterJson(id), 0);
            return;
        }
        const auto it = pages_.constFind(path);
        if (it == pages_.constEnd()) {
            Send(sock, 404, QByteArrayLiteral("text/plain"),
                 QByteArrayLiteral("not found"), 0);
            return;
        }
        Send(sock, 200, QByteArrayLiteral("image/png"), it->body, it->delayMs);
    }

    void Send(QTcpSocket *sock, int status, const QByteArray &type, const QByteArray &body,
              int delayMs)
    {
        QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " X\r\n";
        resp += "Content-Type: " + type + "\r\n";
        resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        resp += "Connection: close\r\n\r\n";
        resp += body;
        if (delayMs <= 0) {
            sock->write(resp);
            sock->disconnectFromHost();
            return;
        }
        // 延迟整包响应：用于"页 2 在途时暂停"的确定性窗口。
        QTimer::singleShot(delayMs, sock, [sock, resp] {
            if (sock->state() == QAbstractSocket::ConnectedState) {
                sock->write(resp);
                sock->disconnectFromHost();
            }
        });
    }

    QTcpServer server_;
    QHash<QTcpSocket *, QByteArray> buffers_;
    QHash<QString, Page> pages_;
    QHash<QString, int> counts_;
};

// 只接受 TCP 连接、永不回包：给 JmApi::FetchChapter 一个本地黑洞，
// 既不产生真实外网请求，也不会在测试窗口内快速失败。
class SilentSink : public QObject
{
public:
    bool Start()
    {
        connect(&server_, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *sock = server_.nextPendingConnection()) {
                sock->setParent(this);
                sockets_.append(sock);
            }
        });
        return server_.listen(QHostAddress::LocalHost, 0);
    }

    QString HostPort() const
    {
        return QStringLiteral("127.0.0.1:%1").arg(server_.serverPort());
    }

private:
    QTcpServer server_;
    QList<QTcpSocket *> sockets_;
};

struct HttpGetResult
{
    int status = 0;
    QByteArray body;
    QString err;
};

HttpGetResult GetSync(QNetworkAccessManager &nam, const QString &url)
{
    HttpGetResult r;
    QNetworkRequest req{QUrl(url)};
    req.setTransferTimeout(5000);
    QNetworkReply *reply = nam.get(req);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    if (!reply->isFinished())
        loop.exec();
    r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    r.err = reply->errorString();
    if (reply->error() == QNetworkReply::NoError)
        r.body = reply->readAll();
    reply->deleteLater();
    return r;
}

}  // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_download"));
    // 宿主可能配置了系统代理；本测试必须直连 127.0.0.1。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    QTemporaryDir tmp(QDir(QCoreApplication::applicationDirPath())
                          .filePath(QStringLiteral("tmp-download-XXXXXX")));
    if (!tmp.isValid()) {
        Check(QStringLiteral("temp dir"), false, QStringLiteral("QTemporaryDir failed"));
        std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
        return 1;
    }
    // 与产品数据目录隔离：配置（ui.ini 的 downloadDir）与数据都落在临时目录。
    qputenv("JM_UI_CONFIG", tmp.filePath(QStringLiteral("config")).toUtf8());
    qputenv("JM_DATA_DIR", tmp.filePath(QStringLiteral("data")).toUtf8());

    HttpFixture server;
    SilentSink sink;
    const PageImage pg1 = MakePage(1);
    const PageImage pg2 = MakePage(2);
    Check(QStringLiteral("本地 HTTP 服务启动"), server.Start(),
          QStringLiteral("QTcpServer::listen failed"));
    Check(QStringLiteral("API 黑洞启动"), sink.Start(),
          QStringLiteral("QTcpServer::listen failed"));
    Check(QStringLiteral("测试图片编码可用"), !pg1.expected.isEmpty() && !pg2.expected.isEmpty()
              && pg1.expected != pg2.expected,
          QStringLiteral("suffix=%1").arg(PageSuffix()));

    server.SetPage(1234, 1, pg1.png);
    server.SetPage(1234, 2, pg2.png);
    server.SetPage(1235, 1, pg1.png);
    server.SetPage(1235, 2, pg2.png, 1200);   // 页 2 慢：留出暂停窗口
    server.SetPage(1236, 1, pg1.png);
    server.SetPage(1236, 2, pg2.png);
    server.SetPage(3001, 1, pg1.png);
    server.SetPage(3001, 2, pg2.png);

    const QString root = tmp.filePath(QStringLiteral("dlroot"));
    const bool rootOk = DownloadManager::SetRoot(root);
    Check(QStringLiteral("SetRoot 生效"), rootOk
              && QFileInfo(DownloadManager::Root()).absoluteFilePath()
                     == QFileInfo(root).absoluteFilePath(),
          QStringLiteral("want=%1 got=%2").arg(QFileInfo(root).absoluteFilePath(),
                                               DownloadManager::Root()));

    NetClient net;
    JmApi api(&net);
    api.SetDomains({sink.HostPort()});   // 禁止打真网
    QNetworkAccessManager nam;

    // ---- 本地 /chapter 契约：服务端真实下发，产品解析器真实解析 ----
    {
        const HttpGetResult r = GetSync(nam, server.Base() + QStringLiteral("/chapter?id=1234"));
        Check(QStringLiteral("/chapter 返回 200"), r.status == 200, r.err);
        const JmChapterDetail parsed =
            JmApi::ParseChapterPayload(r.body, QStringLiteral("1234"), server.HostPort());
        Check(QStringLiteral("ParseChapterPayload: id/页数"), parsed.id == QLatin1String("1234")
                  && parsed.images.size() == 2,
              QStringLiteral("id=%1 images=%2").arg(parsed.id).arg(parsed.images.size()));
        Check(QStringLiteral("ParseChapterPayload: 页名保真"),
              parsed.images.value(0).endsWith(QLatin1String("/media/photos/1234/00001.png"))
                  && parsed.images.value(1).endsWith(
                      QLatin1String("/media/photos/1234/00002.png")),
              parsed.images.join(QLatin1Char(',')));
    }

    auto InjectChapter = [&](const QString &chapterId) {
        const QByteArray payload = server.ChapterJson(chapterId);
        JmChapterDetail ch = JmApi::ParseChapterPayload(payload, chapterId, server.HostPort());
        // 产品里页图固定是 https；本地 fixture 是明文 http，只在这里换 scheme。
        for (QString &u : ch.images) {
            if (u.startsWith(QLatin1String("https://")))
                u.replace(0, 8, QStringLiteral("http://"));
        }
        emit api.ChapterReady(true, ch, QString());
    };

    DownloadManager dm(&api);
    QString lastKey;
    bool lastOk = false;
    QString lastMsg;
    QObject::connect(&dm, &DownloadManager::TaskFinished, &dm,
                     [&](const QString &key, bool ok, const QString &msg) {
                         lastKey = key;
                         lastOk = ok;
                         lastMsg = msg;
                     });

    const QString suffix = PageSuffix();

    // ================================================== 1) 入队 -> 完成
    {
        const QString key = QStringLiteral("1000/1234");
        const QString dir = QDir(root).filePath(QStringLiteral("E2EAlbum/Ch1"));
        dm.EnqueueChapters(QStringLiteral("1000"), QStringLiteral("E2EAlbum"),
                           {QStringLiteral("1234")}, {QStringLiteral("Ch1")}, QString());
        DownloadTask t = dm.Task(key);
        Check(QStringLiteral("入队后任务存在并进入 Fetching"),
              !t.key.isEmpty() && t.state == DownloadTask::Fetching, StateOf(t));

        InjectChapter(QStringLiteral("1234"));
        t = dm.Task(key);
        Check(QStringLiteral("页表到达: total=2 / Running"),
              t.total == 2 && t.state == DownloadTask::Running, StateOf(t));

        const bool idle = dm.WaitIdle(15000);
        t = dm.Task(key);
        Check(QStringLiteral("入队 -> 完成 (Done 2/2)"),
              idle && t.state == DownloadTask::Done && t.done == 2 && t.failed == 0,
              QStringLiteral("%1 done=%2 failed=%3").arg(StateOf(t)).arg(t.done).arg(t.failed));
        Check(QStringLiteral("TaskFinished ok=true"), lastKey == key && lastOk, lastMsg);

        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);
        QByteArray b1;
        QByteArray b2;
        const bool r1 = ReadFileBytes(f1, &b1);
        const bool r2 = ReadFileBytes(f2, &b2);
        Check(QStringLiteral("页文件 00001/00002 已落盘 (>1024B)"),
              r1 && r2 && b1.size() > 1024 && b2.size() > 1024,
              QStringLiteral("sizes=%1/%2").arg(b1.size()).arg(b2.size()));
        Check(QStringLiteral("页 1 字节与产品重编码一致"), r1 && b1 == pg1.expected,
              QStringLiteral("got=%1 want=%2").arg(b1.size()).arg(pg1.expected.size()));
        Check(QStringLiteral("页 2 字节与产品重编码一致"), r2 && b2 == pg2.expected,
              QStringLiteral("got=%1 want=%2").arg(b2.size()).arg(pg2.expected.size()));
        Check(QStringLiteral("页 1 只请求一次"),
              server.Count(HttpFixture::PagePath(1234, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1234, 1))));
        Check(QStringLiteral("页 2 只请求一次"),
              server.Count(HttpFixture::PagePath(1234, 2)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1234, 2))));
        Check(QStringLiteral("不留下 .part"),
              !QFileInfo::exists(f1 + QStringLiteral(".part"))
                  && !QFileInfo::exists(f2 + QStringLiteral(".part")));
    }

    // ================================================== 2) 暂停 -> 继续
    {
        const QString key = QStringLiteral("1001/1235");
        const QString dir = QDir(root).filePath(QStringLiteral("PauseAlbum/Ch1"));
        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);

        dm.EnqueueChapters(QStringLiteral("1001"), QStringLiteral("PauseAlbum"),
                           {QStringLiteral("1235")}, {QStringLiteral("Ch1")}, QString());
        InjectChapter(QStringLiteral("1235"));
        DownloadTask t = dm.Task(key);
        Check(QStringLiteral("暂停前处于 Running"),
              t.state == DownloadTask::Running && t.total == 2, StateOf(t));

        const bool firstLanded = WaitUntil([&] {
            return QFileInfo::exists(f1) && QFileInfo(f1).size() > 1024;
        }, 8000);
        Check(QStringLiteral("暂停前页 1 已落盘（续传依据）"), firstLanded);

        dm.Pause(key);
        t = dm.Task(key);
        Check(QStringLiteral("暂停后 state=Paused"),
              t.state == DownloadTask::Paused, StateOf(t));
        Check(QStringLiteral("暂停点 done=1/total=2"), t.done == 1 && t.total == 2,
              QStringLiteral("done=%1 total=%2").arg(t.done).arg(t.total));

        PumpFor(300);   // 页 2 仍在服务端延迟窗口内
        t = dm.Task(key);
        Check(QStringLiteral("暂停期间不判完成、不落页 2"),
              t.state == DownloadTask::Paused && !QFileInfo::exists(f2), StateOf(t));
        Check(QStringLiteral("暂停期间页 1 未被重复请求"),
              server.Count(HttpFixture::PagePath(1235, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1235, 1))));

        dm.Resume(key);
        t = dm.Task(key);
        Check(QStringLiteral("继续后重新进入 Fetching"),
              t.state == DownloadTask::Fetching, StateOf(t));
        InjectChapter(QStringLiteral("1235"));

        const bool idle = dm.WaitIdle(15000);
        t = dm.Task(key);
        Check(QStringLiteral("暂停 -> 继续后完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        Check(QStringLiteral("续传未重下页 1"),
              server.Count(HttpFixture::PagePath(1235, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1235, 1))));
        Check(QStringLiteral("暂停中断的页 2 在继续后被重新请求"),
              server.Count(HttpFixture::PagePath(1235, 2)) == 2,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1235, 2))));
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("续传页文件字节一致"),
              ReadFileBytes(f1, &b1) && ReadFileBytes(f2, &b2) && b1 == pg1.expected
                  && b2 == pg2.expected);
    }

    // ================================================== 3) 重复入队
    {
        const QString key = QStringLiteral("1002/1236");
        const QStringList ids{QStringLiteral("1236"), QStringLiteral("1236")};
        const QStringList names{QStringLiteral("Ch1"), QStringLiteral("Ch1")};
        const int tasksBefore = dm.Tasks().size();
        dm.EnqueueChapters(QStringLiteral("1002"), QStringLiteral("DupAlbum"), ids, names,
                           QString());
        dm.EnqueueChapters(QStringLiteral("1002"), QStringLiteral("DupAlbum"), ids, names,
                           QString());

        int sameKey = 0;
        for (const DownloadTask &t : dm.Tasks()) {
            if (t.key == key)
                ++sameKey;
        }
        Check(QStringLiteral("重复入队只保留 1 条任务"),
              sameKey == 1 && dm.Tasks().size() == tasksBefore + 1,
              QStringLiteral("keyCount=%1 tasks=%2 before=%3")
                  .arg(sameKey).arg(dm.Tasks().size()).arg(tasksBefore));

        InjectChapter(QStringLiteral("1236"));
        const bool idle = dm.WaitIdle(15000);
        const DownloadTask t = dm.Task(key);
        Check(QStringLiteral("重复入队后正常完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        Check(QStringLiteral("重复入队不重复下载页 1"),
              server.Count(HttpFixture::PagePath(1236, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1236, 1))));
        Check(QStringLiteral("重复入队不重复下载页 2"),
              server.Count(HttpFixture::PagePath(1236, 2)) == 1,
              QStringLiteral("count=%1").arg(server.Count(HttpFixture::PagePath(1236, 2))));
    }

    // ================================================== 4) LoadPersisted：损坏 meta
    {
        const QString dirBroken = QDir(root).filePath(QStringLiteral("LoadA/ChX"));
        const QString dirNoId = QDir(root).filePath(QStringLiteral("LoadB/ChY"));
        const QString dirRun = QDir(root).filePath(QStringLiteral("LoadC/ChZ"));
        QDir().mkpath(dirBroken);
        QDir().mkpath(dirNoId);
        QDir().mkpath(dirRun);
        Check(QStringLiteral("构造损坏 meta 文件"),
              WriteFileBytes(QDir(dirBroken).filePath(QStringLiteral(".jm-download.json")),
                             QByteArrayLiteral("{ this is not json "))
                  && WriteFileBytes(QDir(dirNoId).filePath(QStringLiteral(".jm-download.json")),
                                    QByteArrayLiteral("{\"albumId\":\"9\",\"total\":2,"
                                                      "\"state\":\"running\"}")));

        QJsonObject run;
        run.insert(QStringLiteral("albumId"), QStringLiteral("8"));
        run.insert(QStringLiteral("chapterId"), QStringLiteral("2001"));
        run.insert(QStringLiteral("albumTitle"), QStringLiteral("LoadC"));
        run.insert(QStringLiteral("chapterName"), QStringLiteral("ChZ"));
        run.insert(QStringLiteral("total"), 2);
        run.insert(QStringLiteral("done"), 1);
        run.insert(QStringLiteral("state"), QStringLiteral("running"));
        const bool wroteRun = WriteFileBytes(
            QDir(dirRun).filePath(QStringLiteral(".jm-download.json")),
            QJsonDocument(run).toJson(QJsonDocument::Compact));
        const bool wrotePage = WriteFileBytes(
            QDir(dirRun).filePath(QStringLiteral("00001.") + suffix), pg1.expected);
        Check(QStringLiteral("构造运行中任务（meta+完整页）"), wroteRun && wrotePage);

        DownloadManager dmLoad(&api);
        dmLoad.LoadPersisted();

        bool polluted = false;
        for (const DownloadTask &t : dmLoad.Tasks()) {
            if (QFileInfo(t.dir).absoluteFilePath() == QFileInfo(dirBroken).absoluteFilePath()
                || QFileInfo(t.dir).absoluteFilePath() == QFileInfo(dirNoId).absoluteFilePath())
                polluted = true;
        }
        Check(QStringLiteral("损坏/缺 chapterId 的 meta 被跳过"), !polluted);

        const DownloadTask t = dmLoad.Task(QStringLiteral("8/2001"));
        Check(QStringLiteral("运行中的旧任务恢复为 Interrupted"),
              !t.key.isEmpty() && t.state == DownloadTask::Interrupted, StateOf(t));
        Check(QStringLiteral("恢复时按磁盘页数计入 done=1"),
              t.done == 1 && t.total == 2, QStringLiteral("done=%1 total=%2")
                  .arg(t.done).arg(t.total));
        Check(QStringLiteral("恢复不把未完成任务误判 Done"),
              t.state != DownloadTask::Done && !t.error.isEmpty(), t.error);
        Check(QStringLiteral("已完成的旧任务保持 Done"),
              dmLoad.Task(QStringLiteral("1000/1234")).state == DownloadTask::Done);
    }

    // ================================================== 5) <1024B 半截图不算完成
    {
        const QString key = QStringLiteral("7/3001");
        const QString dir = QDir(root).filePath(QStringLiteral("HalfShot/Ch1"));
        QDir().mkpath(dir);
        QJsonObject meta;
        meta.insert(QStringLiteral("albumId"), QStringLiteral("7"));
        meta.insert(QStringLiteral("chapterId"), QStringLiteral("3001"));
        meta.insert(QStringLiteral("albumTitle"), QStringLiteral("HalfShot"));
        meta.insert(QStringLiteral("chapterName"), QStringLiteral("Ch1"));
        meta.insert(QStringLiteral("total"), 2);
        meta.insert(QStringLiteral("done"), 0);
        meta.insert(QStringLiteral("state"), QStringLiteral("running"));
        const QString page1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const bool seeded = WriteFileBytes(
                                QDir(dir).filePath(QStringLiteral(".jm-download.json")),
                                QJsonDocument(meta).toJson(QJsonDocument::Compact))
                            && WriteFileBytes(page1, QByteArray(400, 'x'));
        Check(QStringLiteral("构造 400B 半截图 + meta"), seeded);
        const int reqBefore = server.Count(HttpFixture::PagePath(3001, 1));

        DownloadManager dmHalf(&api);
        dmHalf.LoadPersisted();
        DownloadTask t = dmHalf.Task(key);
        Check(QStringLiteral("半截图不进入 done 计数"), !t.key.isEmpty() && t.done == 0,
              StateOf(t));
        Check(QStringLiteral("半截图不会被恢复成 Done"),
              t.state == DownloadTask::Interrupted, StateOf(t));

        dmHalf.Resume(key);
        InjectChapter(QStringLiteral("3001"));
        const bool idle = dmHalf.WaitIdle(15000);
        t = dmHalf.Task(key);
        Check(QStringLiteral("续传重下截断页并完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        QByteArray b1;
        QByteArray b2;
        const bool ok1 = ReadFileBytes(page1, &b1);
        const bool ok2 = ReadFileBytes(
            QDir(dir).filePath(QStringLiteral("00002.") + suffix), &b2);
        Check(QStringLiteral("半截图被完整页覆盖（>1024B 且字节一致）"),
              ok1 && b1.size() > 1024 && b1 == pg1.expected,
              QStringLiteral("size=%1").arg(b1.size()));
        Check(QStringLiteral("第二页字节一致"), ok2 && b2 == pg2.expected,
              QStringLiteral("size=%1").arg(b2.size()));
        Check(QStringLiteral("半截图对应的页被重新请求"),
              server.Count(HttpFixture::PagePath(3001, 1)) == reqBefore + 1,
              QStringLiteral("count=%1 before=%2")
                  .arg(server.Count(HttpFixture::PagePath(3001, 1))).arg(reqBefore));
    }

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}