// SR 插件 / NAS WebDAV 安全测试（宿主，Qt Core+Network）。
//
// 边界说明：
//   * SrPlugin::ParseManifest / ManagedChildPath 在 sr_plugin.cpp 的匿名命名空间里，
//     产品头文件没有导出。为了不改产品代码，本测试只在测试 TU 内
//     #include "../sr_plugin.cpp"，从而能直接调用这些私有静态函数。这不是 ABI
//     测试；它验证的是同一份实现源码的输入过滤/路径约束。CMake 里因此不能再次
//     把 sr_plugin.cpp 列为单独源文件，否则会重复定义。
//   * sr_plugin.cpp 依赖 SrEngine；测试用最小桩返回空模型目录和临时插件目录，
//     使 Uninstall 走真实的 ManagedChildPath + QFile::remove 路径。
//   * NasStore::ParsePropfind 是公开函数，nas_store.cpp 按普通源文件链接。
//     认证失败与畸形 207 响应用本地 QTcpServer 驱动 ListDir 的真实状态码/解析分支。
//   * SrPlugin::Install 通过本地 QTcpServer 提供模型字节，覆盖 sha256 匹配/不匹配、
//     尺寸不符、截断传输、取消、缺 base_url 与未知包等异常路径。
//   * 配置/数据目录隔离到系统临时目录（Qt test mode + JM_UI_CONFIG/JM_DATA_DIR），
//     临时目录同样建在 QDir::tempPath()，不读写真实配置，也不在仓库树内留产物。

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <QVector>

static QString g_pluginDir;

// 匿名命名空间里的 ParseManifest 需要同一翻译单元；详见文件头边界说明。
#include "../sr_plugin.cpp"

#include "../ui/app_paths.h"
#include "../ui/nas_store.h"

// ------------------------------------------------------------------ SrEngine 最小桩
// 只实现 sr_plugin.cpp 实际引用到的符号。模型目录恒为空，因此 ResolvePackage
// 失败后会按调用方传入的纯文件名走 Uninstall 的受管目录兜底逻辑。
namespace SrEngine {

QVector<ModelInfo> Catalog()
{
    return {};
}

QVector<ModelInfo> InstalledModels()
{
    return {};
}

QString PluginsDir()
{
    return g_pluginDir;
}

QString RuntimePath()
{
    return QString();
}

QString RuntimeDir()
{
    return QDir(QDir::tempPath()).filePath(QStringLiteral("jm_sr_nas_test_runtime"));
}

void UnloadRuntime()
{
}

}  // namespace SrEngine

// ------------------------------------------------------------------ 断言
static int g_failures = 0;
static int g_passes = 0;

static void check(bool ok, const QString &name, const QString &detail = QString())
{
    QTextStream out(stdout);
    if (ok) {
        ++g_passes;
        out << "[PASS] " << name << '\n';
    } else {
        ++g_failures;
        out << "[FAIL] " << name;
        if (!detail.isEmpty())
            out << " | " << detail;
        out << '\n';
    }
    out.flush();
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static QByteArray sha256Hex(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

// 本地单发 HTTP 服务：只回一次 GET（不触网）。declareLength >= 0 时覆盖
// Content-Length，用来模拟服务器提前断开导致的截断下载。
struct LocalHttpFixture
{
    QTcpServer server;
    QByteArray body;
    int status = 200;
    QByteArray reason = QByteArrayLiteral("OK");
    int declareLength = -1;
    int requests = 0;
    QString lastRequestLine;

    bool start()
    {
        if (!server.listen(QHostAddress::LocalHost, 0))
            return false;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    if (socket->property("d08Responded").toBool())
                        return;
                    QByteArray buf = socket->property("d08Buf").toByteArray();
                    buf += socket->readAll();
                    socket->setProperty("d08Buf", buf);
                    if (buf.indexOf("\r\n\r\n") < 0)
                        return;
                    socket->setProperty("d08Responded", true);
                    ++requests;
                    lastRequestLine = QString::fromLatin1(buf.left(buf.indexOf("\r\n")));
                    const QByteArray head =
                        "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n"
                        "Content-Type: application/octet-stream\r\n"
                        "Content-Length: "
                        + QByteArray::number(declareLength >= 0 ? declareLength : body.size())
                        + "\r\nConnection: close\r\n\r\n";
                    socket->write(head);
                    socket->write(body);
                    socket->flush();
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                 &QTcpSocket::deleteLater);
            }
        });
        return true;
    }

    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1/models/").arg(server.serverPort());
    }
};

// 插件清单缓存路径 = AppPaths::DataDir()/sr_models_manifest.json（与 sr_plugin.cpp 一致）。
static QString cacheManifestPath()
{
    return QDir(AppPaths::DataDir()).filePath(QStringLiteral("sr_models_manifest.json"));
}

static bool writeCacheManifest(const QByteArray &json)
{
    return writeFile(cacheManifestPath(), json);
}

// 组装单模型最小清单；sha 为空串表示清单未声明校验值。
static QByteArray singleModelManifest(const QString &baseUrl, const QString &file,
                                      const QByteArray &sha, qint64 size)
{
    return "{\"base_url\":\"" + baseUrl.toUtf8() + "\",\"models\":[{\"file\":\""
           + file.toUtf8() + "\",\"name\":\"d08-test\",\"size\":"
           + QByteArray::number(static_cast<long long>(size)) + ",\"sha256\":\"" + sha
           + "\"}]}";
}

static QByteArray propfindXml(const QList<QByteArray> &hrefs)
{
    QByteArray xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<D:multistatus xmlns:D=\"DAV:\">";
    for (const QByteArray &href : hrefs) {
        xml += "<D:response><D:href>" + href + "</D:href><D:propstat><D:prop>"
               "<D:resourcetype/></D:prop><D:status>HTTP/1.1 200 OK</D:status>"
               "</D:propstat></D:response>";
    }
    xml += "</D:multistatus>";
    return xml;
}

// ------------------------------------------------------------------ SR 清单
static void testManifestTraversalRejected()
{
    QString err;
    QVector<SrPlugin::Package> packages;

    const QByteArray mixed = R"({
        "base_url": "https://models.example/",
        "models": [
            {"file": "../evil.onnx", "name": "evil"},
            {"file": "good.onnx", "name": "good"}
        ]
    })";
    const bool mixedOk = ParseManifest(mixed, nullptr, &packages, &err);
    bool onlyGood = mixedOk && packages.size() == 1;
    if (onlyGood)
        onlyGood = packages.at(0).file == QStringLiteral("good.onnx");
    check(mixedOk, QStringLiteral("manifest mixed document still parses"));
    check(onlyGood, QStringLiteral("manifest file=../evil.onnx rejected, safe sibling kept"),
          QStringLiteral("size=%1 err=%2").arg(packages.size()).arg(err));

    packages.clear();
    err.clear();
    const QByteArray onlyEvil = R"({
        "base_url": "https://models.example/",
        "models": [{"file": "../evil.onnx", "name": "evil"}]
    })";
    const bool evilOk = ParseManifest(onlyEvil, nullptr, &packages, &err);
    check(!evilOk, QStringLiteral("manifest containing only traversal entry is rejected"),
          QStringLiteral("parse returned true"));
    check(packages.isEmpty(), QStringLiteral("rejected traversal entry never reaches package list"),
          QStringLiteral("packages=%1").arg(packages.size()));
}

// ------------------------------------------------------------------ 清单异常语义
static void testManifestMalformedAndBounds()
{
    QString err;
    QString base;
    QVector<SrPlugin::Package> packages;

    // 合法文档：baseUrl 透传到调用方（覆盖此前两次都传 nullptr 的缺口）
    const QByteArray good = R"({
        "base_url": "https://models.example/base/",
        "models": [{"file": "good.onnx", "name": "good"}]
    })";
    const bool goodOk = ParseManifest(good, &base, &packages, &err);
    check(goodOk, QStringLiteral("manifest with real baseUrl parses"),
          QStringLiteral("err=%1").arg(err));
    check(base == QStringLiteral("https://models.example/base/"),
          QStringLiteral("ParseManifest propagates base_url to caller"),
          QStringLiteral("base=%1").arg(base));
    check(packages.size() == 1 && packages.at(0).file == QStringLiteral("good.onnx"),
          QStringLiteral("valid manifest yields exactly the declared package"),
          QStringLiteral("size=%1").arg(packages.size()));

    // 非法 JSON / 空串 / 非对象文档
    const QVector<QByteArray> badDocs = {
        QByteArray(),
        QByteArrayLiteral("   \n"),
        QByteArrayLiteral("{ not json"),
        QByteArrayLiteral("[1, 2, 3]"),
        QByteArrayLiteral("\"text\""),
    };
    for (const QByteArray &doc : badDocs) {
        packages.clear();
        base.clear();
        err.clear();
        const bool ok = ParseManifest(doc, &base, &packages, &err);
        check(!ok, QStringLiteral("ParseManifest rejects malformed/empty document"),
              QStringLiteral("json=%1").arg(QString::fromUtf8(doc)));
        check(err.contains(QStringLiteral("不是合法 JSON")),
              QStringLiteral("malformed document error explains JSON failure"),
              QStringLiteral("err=%1").arg(err));
        check(packages.isEmpty(),
              QStringLiteral("malformed document leaves package list empty"),
              QStringLiteral("packages=%1").arg(packages.size()));
    }

    // 缺 models 数组 / 空数组 / 类型不对
    const QVector<QByteArray> noModelsDocs = {
        QByteArrayLiteral(R"({"base_url":"https://models.example/base/"})"),
        QByteArrayLiteral(R"({"base_url":"https://models.example/base/","models":[]})"),
        QByteArrayLiteral(R"({"base_url":"https://models.example/base/","models":"nope"})"),
    };
    for (const QByteArray &doc : noModelsDocs) {
        packages.clear();
        base.clear();
        err.clear();
        const bool ok = ParseManifest(doc, &base, &packages, &err);
        check(!ok, QStringLiteral("ParseManifest rejects missing/empty models array"),
              QStringLiteral("json=%1").arg(QString::fromUtf8(doc)));
        check(err.contains(QStringLiteral("清单没有 models 数组")),
              QStringLiteral("missing models error text is specific"),
              QStringLiteral("err=%1").arg(err));
        check(base == QStringLiteral("https://models.example/base/") && packages.isEmpty(),
              QStringLiteral("base_url parsed but no packages on missing models"),
              QStringLiteral("base=%1 packages=%2").arg(base).arg(packages.size()));
    }

    // 缺 base_url / 空串 / 类型错误：ParseManifest 允许，交给 Install 拒绝（见 testInstallVerification）
    const QVector<QByteArray> noBaseDocs = {
        QByteArrayLiteral(R"({"models":[{"file":"nobase.onnx"}]})"),
        QByteArrayLiteral(R"({"base_url":"","models":[{"file":"nobase.onnx"}]})"),
        QByteArrayLiteral(R"({"base_url":123,"models":[{"file":"nobase.onnx"}]})"),
    };
    for (const QByteArray &doc : noBaseDocs) {
        packages.clear();
        base = QStringLiteral("stale");
        err.clear();
        const bool ok = ParseManifest(doc, &base, &packages, &err);
        check(ok && packages.size() == 1 && base.isEmpty(),
              QStringLiteral("missing/empty/wrong-type base_url parses to empty baseUrl"),
              QStringLiteral("base=%1 packages=%2 err=%3")
                  .arg(base).arg(packages.size()).arg(err));
    }

    // 路径穿越 / 绝对路径 / 盘符 / UNC / ADS / 保留名 / 空串：全部被跳过，安全兄弟保留
    const QVector<QByteArray> badFiles = {
        QByteArrayLiteral("../evil.onnx"),
        QByteArrayLiteral("..\\evil.onnx"),
        QByteArrayLiteral("sub/evil.onnx"),
        QByteArrayLiteral("sub\\evil.onnx"),
        QByteArrayLiteral("/abs/evil.onnx"),
        QByteArrayLiteral("C:/evil.onnx"),
        QByteArrayLiteral("C:evil.onnx"),
        QByteArrayLiteral("C:\\evil.onnx"),
        QByteArrayLiteral("\\\\server\\share\\evil.onnx"),
        QByteArrayLiteral("evil.onnx:ads"),
        QByteArrayLiteral("."),
        QByteArrayLiteral(".."),
        QByteArray(),
    };
    QByteArray mixed = "{\"base_url\":\"https://models.example/base/\",\"models\":[";
    for (const QByteArray &f : badFiles) {
        QByteArray escaped = f;
        escaped.replace("\\", "\\\\");
        mixed += "{\"file\":\"" + escaped + "\"},";
    }
    mixed += "{\"file\":\"safe.onnx\",\"name\":\"safe\"}]}";
    packages.clear();
    err.clear();
    const bool mixedOk = ParseManifest(mixed, &base, &packages, &err);
    check(mixedOk, QStringLiteral("manifest with unsafe file names keeps safe sibling"),
          QStringLiteral("err=%1").arg(err));
    check(packages.size() == 1 && packages.at(0).file == QStringLiteral("safe.onnx"),
          QStringLiteral("traversal/absolute/drive/UNC/ADS/reserved names are all skipped"),
          QStringLiteral("size=%1").arg(packages.size()));

    // NUL 字符混入文件名
    const QByteArray nulDoc =
        R"({"base_url":"https://models.example/base/","models":[{"file":"good\u0000.onnx"}]})";
    packages.clear();
    err.clear();
    const bool nulOk = ParseManifest(nulDoc, &base, &packages, &err);
    check(!nulOk && packages.isEmpty()
              && err.contains(QStringLiteral("没有带合法 file")),
          QStringLiteral("file name containing NUL is rejected"),
          QStringLiteral("ok=%1 err=%2").arg(int(nulOk)).arg(err));

    // 重复模型文件名（大小写不敏感）与重复显示名：整份清单按无效处理
    const QByteArray dupFile = R"({
        "base_url": "https://models.example/base/",
        "models": [{"file": "dup.onnx"}, {"file": "DUP.onnx"}]
    })";
    packages.clear();
    err.clear();
    const bool dupFileOk = ParseManifest(dupFile, &base, &packages, &err);
    check(!dupFileOk, QStringLiteral("duplicate model file entries are rejected"),
          QStringLiteral("err=%1").arg(err));
    check(err.contains(QStringLiteral("重复的模型文件名")) && packages.isEmpty(),
          QStringLiteral("duplicate file error text is specific and list cleared"),
          QStringLiteral("err=%1 packages=%2").arg(err).arg(packages.size()));

    const QByteArray dupName = R"({
        "base_url": "https://models.example/base/",
        "models": [{"file": "a.onnx", "name": "Same Name"},
                   {"file": "b.onnx", "name": "same name"}]
    })";
    packages.clear();
    err.clear();
    const bool dupNameOk = ParseManifest(dupName, &base, &packages, &err);
    check(!dupNameOk, QStringLiteral("duplicate display names are rejected"),
          QStringLiteral("err=%1").arg(err));
    check(err.contains(QStringLiteral("重复的模型名")) && packages.isEmpty(),
          QStringLiteral("duplicate name error text is specific and list cleared"),
          QStringLiteral("err=%1 packages=%2").arg(err).arg(packages.size()));
}

// ------------------------------------------------------------------ Install 校验链路
static void testInstallVerification()
{
    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-srnas-install-XXXXXX")));
    if (!tmp.isValid()) {
        check(false, QStringLiteral("create temp dir for install tests"));
        return;
    }
    g_pluginDir = QDir(tmp.path()).filePath(QStringLiteral("managed"));
    QDir().mkpath(g_pluginDir);
    const QString cachePath = cacheManifestPath();
    QFile::remove(cachePath);

    // 64KB 响应体：跨过 kProgStep，验证进度与内容逐字节一致
    QByteArray payload;
    for (int i = 0; i < 4096; ++i)
        payload += QByteArrayLiteral("0123456789abcdef");

    // 1) sha256 匹配：下载 → 校验 → 原子落盘 → 状态 installed
    {
        LocalHttpFixture http;
        http.body = payload;
        const bool started = http.start();
        check(started, QStringLiteral("start local HTTP server for install success case"));
        if (started) {
            const QString file = QStringLiteral("d08_ok.onnx");
            const QString finalPath = QDir(g_pluginDir).filePath(file);
            check(writeCacheManifest(singleModelManifest(http.baseUrl(), file,
                                                         sha256Hex(payload), payload.size())),
                  QStringLiteral("write cache manifest for install success"));
            qint64 lastDone = 0;
            qint64 lastTotal = 0;
            int progressCalls = 0;
            QString err;
            const bool ok = SrPlugin::Install(
                file,
                [&](qint64 done, qint64 total) {
                    lastDone = done;
                    lastTotal = total;
                    ++progressCalls;
                },
                [] { return false; }, &err);
            check(ok, QStringLiteral("Install succeeds when sha256 matches"),
                  QStringLiteral("err=%1").arg(err));
            check(http.requests == 1
                      && http.lastRequestLine.contains(QStringLiteral("/models/d08_ok.onnx")),
                  QStringLiteral("Install downloads from base_url + file"),
                  QStringLiteral("requests=%1 line=%2").arg(http.requests).arg(http.lastRequestLine));
            check(QFileInfo::exists(finalPath), QStringLiteral("installed file lands in managed dir"));
            check(readFile(finalPath) == payload,
                  QStringLiteral("installed bytes equal downloaded payload"));
            check(!QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("successful install leaves no .part file"));
            check(progressCalls > 0 && lastDone == payload.size() && lastTotal == payload.size(),
                  QStringLiteral("Install reports progress against declared size"),
                  QStringLiteral("calls=%1 done=%2 total=%3")
                      .arg(progressCalls).arg(lastDone).arg(lastTotal));
            check(SrPlugin::StateFor(file).value(QStringLiteral("state")).toString()
                          == QLatin1String("installed")
                      && !SrPlugin::AnyActive(),
                  QStringLiteral("Install registers installed status"));
            QFile::remove(finalPath);
        }
    }

    // 2) sha256 不匹配：拒绝安装、不覆盖已有文件、不留 .part、状态 error
    {
        LocalHttpFixture http;
        http.body = payload;
        const bool started = http.start();
        check(started, QStringLiteral("start local HTTP server for sha mismatch case"));
        if (started) {
            const QString file = QStringLiteral("d08_badsha.onnx");
            const QString finalPath = QDir(g_pluginDir).filePath(file);
            check(writeFile(finalPath, QByteArrayLiteral("OLD-CONTENT")),
                  QStringLiteral("seed old managed file for sha failure case"));
            const QByteArray wrongSha(64, '0');
            check(writeCacheManifest(singleModelManifest(http.baseUrl(), file, wrongSha,
                                                         payload.size())),
                  QStringLiteral("write cache manifest with wrong sha256"));
            QString err;
            const bool ok = SrPlugin::Install(file, {}, [] { return false; }, &err);
            check(!ok, QStringLiteral("Install rejects sha256 mismatch"));
            check(err.contains(QStringLiteral("sha256 校验失败")),
                  QStringLiteral("sha mismatch error names the sha256 check"),
                  QStringLiteral("err=%1").arg(err));
            check(readFile(finalPath) == QByteArrayLiteral("OLD-CONTENT"),
                  QStringLiteral("sha mismatch does not overwrite existing managed file"));
            check(!QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("sha mismatch removes .part file"));
            check(SrPlugin::StateFor(file).value(QStringLiteral("state")).toString()
                      == QLatin1String("error"),
                  QStringLiteral("sha mismatch marks package status error"));
            QFile::remove(finalPath);
        }
    }

    // 3) 清单声明尺寸与实际下载不符：sha 通过后仍被尺寸校验拒绝
    {
        LocalHttpFixture http;
        http.body = payload.left(4096);
        const bool started = http.start();
        check(started, QStringLiteral("start local HTTP server for size mismatch case"));
        if (started) {
            const QString file = QStringLiteral("d08_badsize.onnx");
            const QString finalPath = QDir(g_pluginDir).filePath(file);
            check(writeCacheManifest(singleModelManifest(
                      http.baseUrl(), file, sha256Hex(http.body), http.body.size() + 128)),
                  QStringLiteral("write cache manifest with wrong declared size"));
            QString err;
            const bool ok = SrPlugin::Install(file, {}, [] { return false; }, &err);
            check(!ok, QStringLiteral("Install rejects size mismatch"));
            check(err.contains(QStringLiteral("尺寸校验失败")),
                  QStringLiteral("size mismatch error names the size check"),
                  QStringLiteral("err=%1").arg(err));
            check(!QFileInfo::exists(finalPath)
                      && !QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("size mismatch leaves no installed file or .part"));
            QFile::remove(finalPath);
        }
    }

    // 4) 连接提前断开（Content-Length 大于实际字节）：下载失败且不落盘
    {
        LocalHttpFixture http;
        http.body = payload.left(8192);
        http.declareLength = payload.size();
        const bool started = http.start();
        check(started, QStringLiteral("start local HTTP server for truncated transfer case"));
        if (started) {
            const QString file = QStringLiteral("d08_trunc.onnx");
            const QString finalPath = QDir(g_pluginDir).filePath(file);
            check(writeCacheManifest(singleModelManifest(http.baseUrl(), file,
                                                         sha256Hex(payload), payload.size())),
                  QStringLiteral("write cache manifest for truncated transfer"));
            QString err;
            const bool ok = SrPlugin::Install(file, {}, [] { return false; }, &err);
            check(!ok, QStringLiteral("Install fails on truncated HTTP transfer"),
                  QStringLiteral("returned true"));
            check(err.contains(QStringLiteral("下载失败")),
                  QStringLiteral("truncated transfer reports download failure"),
                  QStringLiteral("err=%1").arg(err));
            check(!QFileInfo::exists(finalPath)
                      && !QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("truncated transfer leaves no installed file or .part"));
            QFile::remove(finalPath);
        }
    }

    // 5) 取消：download 中途 cancel() 返回 true，任务中止并回到 not_installed
    {
        LocalHttpFixture http;
        http.body = payload;
        const bool started = http.start();
        check(started, QStringLiteral("start local HTTP server for cancel case"));
        if (started) {
            const QString file = QStringLiteral("d08_cancel.onnx");
            const QString finalPath = QDir(g_pluginDir).filePath(file);
            check(writeCacheManifest(singleModelManifest(http.baseUrl(), file,
                                                         sha256Hex(payload), payload.size())),
                  QStringLiteral("write cache manifest for cancel case"));
            QString err;
            const bool ok = SrPlugin::Install(file, {}, [] { return true; }, &err);
            check(!ok, QStringLiteral("Install aborts when cancel() returns true"));
            check(err.contains(QStringLiteral("已取消")),
                  QStringLiteral("cancelled install reports cancellation"),
                  QStringLiteral("err=%1").arg(err));
            check(!QFileInfo::exists(finalPath)
                      && !QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("cancelled install leaves no file or .part"));
            check(SrPlugin::StateFor(file).value(QStringLiteral("state")).toString()
                      == QLatin1String("not_installed"),
                  QStringLiteral("cancelled install returns status to not_installed"));
            QFile::remove(finalPath);
        }
    }

    // 6) 清单缺 base_url / base_url 为空：Install 拒绝且不发起下载
    {
        const QVector<QPair<QByteArray, QString>> cases = {
            {QByteArrayLiteral(R"({"models":[{"file":"d08_nobase.onnx"}]})"),
             QStringLiteral("d08_nobase.onnx")},
            {QByteArrayLiteral(R"({"base_url":"","models":[{"file":"d08_emptybase.onnx"}]})"),
             QStringLiteral("d08_emptybase.onnx")},
        };
        for (const auto &c : cases) {
            check(writeCacheManifest(c.first),
                  QStringLiteral("write cache manifest without usable base_url"));
            const QString finalPath = QDir(g_pluginDir).filePath(c.second);
            QString err;
            const bool ok = SrPlugin::Install(c.second, {}, {}, &err);
            check(!ok, QStringLiteral("Install rejects manifest without base_url"),
                  QStringLiteral("file=%1").arg(c.second));
            check(err.contains(QStringLiteral("清单缺少 base_url")),
                  QStringLiteral("missing base_url error text is specific"),
                  QStringLiteral("err=%1").arg(err));
            check(!QFileInfo::exists(finalPath)
                      && !QFileInfo::exists(finalPath + QStringLiteral(".part")),
                  QStringLiteral("missing base_url install writes nothing"));
            check(SrPlugin::StateFor(c.second).value(QStringLiteral("state")).toString()
                      == QLatin1String("error"),
                  QStringLiteral("missing base_url marks package status error"));
        }
    }

    // 7) 未知包 / 路径穿越名：清单里找不到即拒绝，不产生任何文件
    {
        QFile::remove(cachePath);   // 无清单缓存 → Catalog 为空
        const QString file = QStringLiteral("d08_unknown.onnx");
        QString err;
        const bool ok = SrPlugin::Install(file, {}, {}, &err);
        check(!ok, QStringLiteral("Install rejects package missing from manifest"));
        check(err.contains(QStringLiteral("清单里找不到模型包")),
              QStringLiteral("unknown package error text is specific"),
              QStringLiteral("err=%1").arg(err));
        check(!QFileInfo::exists(QDir(g_pluginDir).filePath(file)),
              QStringLiteral("unknown package writes nothing"));

        QString terr;
        const bool trav = SrPlugin::Install(QStringLiteral("../escape.onnx"), {}, {}, &terr);
        check(!trav, QStringLiteral("Install refuses traversal file name"));
        check(!QFileInfo::exists(QDir(tmp.path()).filePath(QStringLiteral("escape.onnx"))),
              QStringLiteral("traversal install creates nothing outside managed dir"));
    }

    QFile::remove(cachePath);
}

// ------------------------------------------------------------------ Uninstall
static void testUninstallTraversal()
{
    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-srnas-XXXXXX")));
    if (!tmp.isValid()) {
        check(false, QStringLiteral("create temp dir for uninstall traversal"));
        return;
    }

    g_pluginDir = QDir(tmp.path()).filePath(QStringLiteral("managed"));
    QDir().mkpath(g_pluginDir);
    const QString outside = QDir(tmp.path()).filePath(QStringLiteral("x"));
    const bool made = writeFile(outside, QByteArrayLiteral("must-survive"));
    check(made, QStringLiteral("create file outside managed dir"));

    QString err;
    const bool removed = SrPlugin::Uninstall(QStringLiteral("../x"), true, &err);
    check(!removed, QStringLiteral("Uninstall(\"../x\", true) refuses traversal"),
          QStringLiteral("err=%1").arg(err));
    check(QFileInfo::exists(outside),
          QStringLiteral("Uninstall(\"../x\", true) leaves outside file intact"));
}

// B-10 / P2-06：alsoBundled 已是兼容参数，卸载只能删受管目录里的同名文件，
// 不得扫描外部目录（同级目录、JM_SR_MODEL_DIR 等）里的同名副本。
static void testUninstallDoesNotScanExternalDirs()
{
    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-srnas-XXXXXX")));
    if (!tmp.isValid()) {
        check(false, QStringLiteral("create temp dir for external-dir uninstall test"));
        return;
    }

    g_pluginDir = QDir(tmp.path()).filePath(QStringLiteral("managed"));
    QDir().mkpath(g_pluginDir);
    const QString managed = QDir(g_pluginDir).filePath(QStringLiteral("same.onnx"));
    const QString external = QDir(tmp.path()).filePath(QStringLiteral("external/same.onnx"));
    // 模拟其它模型搜索目录（JM_SR_MODEL_DIR）：卸载不得越出受管目录扫描它。
    const QString envDir = QDir(tmp.path()).filePath(QStringLiteral("sr_models_env"));
    const QString externalEnv = QDir(envDir).filePath(QStringLiteral("same.onnx"));
    const bool madeManaged = writeFile(managed, QByteArrayLiteral("managed"));
    const bool madeExternal = writeFile(external, QByteArrayLiteral("external"));
    const bool madeEnv = writeFile(externalEnv, QByteArrayLiteral("env-copy"));
    check(madeManaged && madeExternal && madeEnv,
          QStringLiteral("create managed, sibling and JM_SR_MODEL_DIR same-name files"));

    const QByteArray oldEnv = qgetenv("JM_SR_MODEL_DIR");
    qputenv("JM_SR_MODEL_DIR", envDir.toUtf8());

    QString err;
    const bool removed = SrPlugin::Uninstall(QStringLiteral("same.onnx"), true, &err);
    check(removed, QStringLiteral("Uninstall(same.onnx, true) removes managed copy"),
          QStringLiteral("err=%1").arg(err));
    check(!QFileInfo::exists(managed), QStringLiteral("managed same-name file was removed"));
    check(QFileInfo::exists(external) && readFile(external) == QByteArrayLiteral("external"),
          QStringLiteral("alsoBundled=true does not touch sibling external same-name file"));
    check(QFileInfo::exists(externalEnv) && readFile(externalEnv) == QByteArrayLiteral("env-copy"),
          QStringLiteral("alsoBundled=true does not scan JM_SR_MODEL_DIR duplicates"));

    // 受管副本已删：再调一次也必须失败，且仍不碰外部同名文件（证明没有外部目录兜底删除）
    QString err2;
    const bool again = SrPlugin::Uninstall(QStringLiteral("same.onnx"), true, &err2);
    check(!again, QStringLiteral("second Uninstall with only external copies fails"),
          QStringLiteral("err=%1").arg(err2));
    check(err2.contains(QStringLiteral("未找到可删除的模型文件")),
          QStringLiteral("missing managed copy reports not-found error"),
          QStringLiteral("err=%1").arg(err2));
    check(QFileInfo::exists(external) && QFileInfo::exists(externalEnv),
          QStringLiteral("failed Uninstall leaves external same-name files intact"));

    QString err3;
    check(!SrPlugin::Uninstall(QStringLiteral("same.onnx"), false, &err3),
          QStringLiteral("Uninstall(alsoBundled=false) also fails without managed copy"));

    if (oldEnv.isEmpty())
        qunsetenv("JM_SR_MODEL_DIR");
    else
        qputenv("JM_SR_MODEL_DIR", oldEnv);
}

// ------------------------------------------------------------------ PROPFIND 解析
static void testPropfindCrossHostFiltered()
{
    const QString base = QStringLiteral("https://nas.local/dav/");
    const QByteArray xml = propfindXml({
        "/dav/",                                                     // self
        "https://evil.example/dav/stolen.cbz",                       // absolute cross-host
        "//evil.example/dav/protocol-relative.cbz",                  // scheme-relative cross-host
        "https://nas.local/dav/absolute-ok.cbz",                     // absolute same-origin
        "sub/relative-ok.cbz"                                        // relative
    });

    QVector<NasEntry> entries;
    QString err;
    const bool ok = NasStore::ParsePropfind(xml, base, base, &entries, &err);
    check(ok, QStringLiteral("ParsePropfind accepts well-formed multistatus"),
          QStringLiteral("err=%1").arg(err));

    bool hasRelative = false;
    bool hasAbsolute = false;
    bool hasCrossHost = false;
    for (const NasEntry &e : entries) {
        if (e.name == QStringLiteral("relative-ok.cbz"))
            hasRelative = e.url == QStringLiteral("https://nas.local/dav/sub/relative-ok.cbz");
        if (e.name == QStringLiteral("absolute-ok.cbz"))
            hasAbsolute = e.url == QStringLiteral("https://nas.local/dav/absolute-ok.cbz");
        if (e.name == QStringLiteral("stolen.cbz")
            || e.name == QStringLiteral("protocol-relative.cbz"))
            hasCrossHost = true;
    }

    check(!hasCrossHost, QStringLiteral("cross-host absolute hrefs are filtered"));
    check(hasRelative, QStringLiteral("relative href is preserved and resolved against base"));
    check(hasAbsolute, QStringLiteral("same-origin absolute href is still accepted"));
    check(entries.size() == 2, QStringLiteral("only two same-origin non-self entries remain"),
          QStringLiteral("entries=%1").arg(entries.size()));
}

// ------------------------------------------------------------------ PROPFIND 畸形 XML
static void testPropfindMalformedXml()
{
    const QString base = QStringLiteral("https://nas.local/dav/");

    auto expectFail = [&](const QByteArray &xml, const QString &needle, const QString &name) {
        QVector<NasEntry> entries;
        entries.append(NasEntry{});   // 调用后必须被清空
        QString err;
        const bool ok = NasStore::ParsePropfind(xml, base, base, &entries, &err);
        check(!ok, name,
              QStringLiteral("xml=%1 err=%2").arg(QString::fromUtf8(xml.left(80)), err));
        check(err.contains(needle), name + QStringLiteral(" (error text)"),
              QStringLiteral("err=%1").arg(err));
        check(entries.isEmpty(), name + QStringLiteral(" (entries cleared)"),
              QStringLiteral("entries=%1").arg(entries.size()));
    };

    expectFail(QByteArray(), QStringLiteral("服务器没有返回目录内容"),
               QStringLiteral("ParsePropfind rejects empty response body"));
    expectFail(QByteArrayLiteral("   \n\t "), QStringLiteral("服务器没有返回目录内容"),
               QStringLiteral("ParsePropfind rejects whitespace-only body"));
    expectFail(QByteArrayLiteral("<D:multistatus xmlns:D=\"DAV:\""),
               QStringLiteral("无法解析"),
               QStringLiteral("ParsePropfind rejects truncated root tag"));
    expectFail(QByteArrayLiteral("this is not xml <<<"), QStringLiteral("无法解析"),
               QStringLiteral("ParsePropfind rejects non-XML garbage"));
    expectFail(
        QByteArrayLiteral(
            "<D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>/dav/a.cbz</D:href>"),
        QStringLiteral("无法解析"),
        QStringLiteral("ParsePropfind rejects XML truncated mid-response"));
    expectFail(QByteArrayLiteral("<D:multistatus><D:response><D:href>/dav/a.cbz</D:href>"
                                 "</D:response></D:multistatus>"),
               QStringLiteral("无法解析"),
               QStringLiteral("ParsePropfind rejects undeclared DAV prefix"));
    expectFail(QByteArrayLiteral("<html><body><response><href>/dav/evil.cbz</href>"
                                 "</response></body></html>"),
               QStringLiteral("无法解析"),
               QStringLiteral("ParsePropfind rejects non-multistatus root"));
    expectFail(
        QByteArrayLiteral("<X:multistatus xmlns:X=\"urn:not-dav\"><X:response>"
                          "<X:href>/dav/a.cbz</X:href></X:response></X:multistatus>"),
        QStringLiteral("无法解析"),
        QStringLiteral("ParsePropfind rejects wrong root namespace"));
    expectFail(QByteArrayLiteral("<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\"/>"),
               QStringLiteral("服务器没有返回目录内容"),
               QStringLiteral("ParsePropfind rejects multistatus without response elements"));

    // 缺 href 的 response：按实现语义跳过该条，返回成功且列表为空（不崩、不产生假条目）
    {
        const QByteArray noHref =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<D:multistatus xmlns:D=\"DAV:\">"
            "<D:response><D:propstat><D:prop><D:displayname>ghost.cbz</D:displayname>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            "</D:multistatus>";
        QVector<NasEntry> entries;
        QString err;
        const bool ok = NasStore::ParsePropfind(noHref, base, base, &entries, &err);
        check(ok, QStringLiteral("ParsePropfind skips response without href without crashing"),
              QStringLiteral("err=%1").arg(err));
        check(entries.isEmpty(), QStringLiteral("response without href yields no entry"),
              QStringLiteral("entries=%1").arg(entries.size()));
    }
}

// ------------------------------------------------------------------ 认证失败
static void testListDirAuthFailure()
{
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) {
        check(false, QStringLiteral("start local HTTP server for 401 test"),
              server.errorString());
        return;
    }

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server] {
        while (QTcpSocket *socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                if (socket->property("responded").toBool())
                    return;
                socket->setProperty("responded", true);
                socket->readAll();
                const QByteArray response =
                    "HTTP/1.1 401 Unauthorized\r\n"
                    "WWW-Authenticate: Basic realm=\"nas\"\r\n"
                    "Content-Length: 0\r\n"
                    "Connection: close\r\n\r\n";
                socket->write(response);
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket,
                             &QTcpSocket::deleteLater);
        }
    });

    NasNode node;
    node.type = QStringLiteral("webdav");
    node.target = QStringLiteral("http://127.0.0.1:%1/dav/").arg(server.serverPort());

    QVector<NasEntry> entries;
    QString err;
    const bool ok = NasStore::ListDir(node, node.target, &entries, &err);
    check(!ok, QStringLiteral("ListDir fails on HTTP 401"),
          QStringLiteral("returned true"));
    check(err.contains(QStringLiteral("认证失败")),
          QStringLiteral("HTTP 401 maps to authentication-failure message"),
          QStringLiteral("err=%1").arg(err));
    check(entries.isEmpty(), QStringLiteral("HTTP 401 leaves directory entries empty"));
}

// ------------------------------------------------------------------ ListDir 畸形 207 响应
static void testListDirMalformedXml()
{
    // 服务器返回 207 但响应体不是 XML：错误必须来自解析层，且不产生条目。
    {
        LocalHttpFixture http;
        http.status = 207;
        http.reason = QByteArrayLiteral("Multi-Status");
        http.body = QByteArrayLiteral("not xml <<<");
        if (!http.start()) {
            check(false, QStringLiteral("start local HTTP server for malformed 207 test"));
        } else {
            const QString target =
                QStringLiteral("http://127.0.0.1:%1/dav/").arg(http.server.serverPort());
            NasNode node;
            node.type = QStringLiteral("webdav");
            node.target = target;
            QVector<NasEntry> entries;
            QString err;
            const bool ok = NasStore::ListDir(node, target, &entries, &err);
            check(!ok, QStringLiteral("ListDir rejects HTTP 207 with malformed XML body"));
            check(err.contains(QStringLiteral("无法解析")),
                  QStringLiteral("ListDir malformed XML maps to parse error"),
                  QStringLiteral("err=%1").arg(err));
            check(entries.isEmpty(), QStringLiteral("ListDir malformed XML leaves entries empty"));
        }
    }
    // 服务器返回 207 但响应体为空
    {
        LocalHttpFixture http;
        http.status = 207;
        http.reason = QByteArrayLiteral("Multi-Status");
        if (!http.start()) {
            check(false, QStringLiteral("start local HTTP server for empty 207 test"));
        } else {
            const QString target =
                QStringLiteral("http://127.0.0.1:%1/dav/").arg(http.server.serverPort());
            NasNode node;
            node.type = QStringLiteral("webdav");
            node.target = target;
            QVector<NasEntry> entries;
            QString err;
            const bool ok = NasStore::ListDir(node, target, &entries, &err);
            check(!ok, QStringLiteral("ListDir rejects HTTP 207 with empty body"));
            check(err.contains(QStringLiteral("服务器没有返回目录内容")),
                  QStringLiteral("empty 207 body reports empty directory data"),
                  QStringLiteral("err=%1").arg(err));
            check(entries.isEmpty(), QStringLiteral("empty 207 body leaves entries empty"));
        }
    }
}

int main(int argc, char **argv)
{
    // 配置/数据隔离：test mode + JM_UI_CONFIG/JM_DATA_DIR 双保险，不读写真实配置。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_sr_nas"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    QTemporaryDir dataRoot(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-srnas-data-XXXXXX")));
    if (!dataRoot.isValid()) {
        QTextStream(stdout) << "[FAIL] create isolated data root\n";
        QTextStream(stdout) << "PASS 0 / FAIL 1 / SKIP 0\n";
        return 1;
    }
    const QString cfgDir = QDir(dataRoot.path()).filePath(QStringLiteral("config"));
    qputenv("JM_DATA_DIR", dataRoot.path().toUtf8());
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");

    // 断言配置/数据目录确实落在隔离临时目录内（不读写真实 ui.ini / session.ini）。
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    const bool isolated = !gotCfg.isEmpty() && !gotData.isEmpty()
        && gotCfg == QDir(cfgDir).absolutePath()
        && gotData == QDir(dataRoot.path()).absolutePath()
        && gotCfg.startsWith(tmpBase, Qt::CaseInsensitive)
        && gotData.startsWith(tmpBase, Qt::CaseInsensitive);
    check(isolated, QStringLiteral("config/data directories are isolated to temp dir"),
          QStringLiteral("config=%1 data=%2").arg(gotCfg, gotData));
    if (!isolated) {
        QTextStream out(stdout);
        out << "RESULT pass=" << g_passes << " fail=" << g_failures << '\n';
        out << "PASS " << g_passes << " / FAIL " << g_failures << " / SKIP 0\n";
        out.flush();
        return 1;
    }

    testManifestTraversalRejected();
    testManifestMalformedAndBounds();
    testUninstallTraversal();
    testUninstallDoesNotScanExternalDirs();
    testInstallVerification();
    testPropfindCrossHostFiltered();
    testPropfindMalformedXml();
    testListDirAuthFailure();
    testListDirMalformedXml();

    QTextStream out(stdout);
    out << "RESULT pass=" << g_passes << " fail=" << g_failures << '\n';
    out << "PASS " << g_passes << " / FAIL " << g_failures << " / SKIP 0\n";
    out.flush();
    return g_failures == 0 ? 0 : 1;
}
