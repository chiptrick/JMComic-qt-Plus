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
//     认证失败用本地 QTcpServer 返回 401，验证 ListDir 的真实状态码分支。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>
#include <QVector>

static QString g_pluginDir;

// 匿名命名空间里的 ParseManifest 需要同一翻译单元；详见文件头边界说明。
#include "../sr_plugin.cpp"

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

// ------------------------------------------------------------------ Uninstall
static void testUninstallTraversal()
{
    QTemporaryDir tmp(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tmp-srnas-XXXXXX")));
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

static void testAlsoBundledDoesNotDeleteExternalSameName()
{
    QTemporaryDir tmp(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tmp-srnas-XXXXXX")));
    if (!tmp.isValid()) {
        check(false, QStringLiteral("create temp dir for alsoBundled test"));
        return;
    }

    g_pluginDir = QDir(tmp.path()).filePath(QStringLiteral("managed"));
    QDir().mkpath(g_pluginDir);
    const QString managed = QDir(g_pluginDir).filePath(QStringLiteral("same.onnx"));
    const QString external = QDir(tmp.path()).filePath(QStringLiteral("external/same.onnx"));
    const bool madeManaged = writeFile(managed, QByteArrayLiteral("managed"));
    const bool madeExternal = writeFile(external, QByteArrayLiteral("external"));
    check(madeManaged && madeExternal, QStringLiteral("create managed and external same-name files"));

    QString err;
    const bool removed = SrPlugin::Uninstall(QStringLiteral("same.onnx"), true, &err);
    check(removed, QStringLiteral("Uninstall(same.onnx, true) removes managed copy"),
          QStringLiteral("err=%1").arg(err));
    check(!QFileInfo::exists(managed), QStringLiteral("managed same-name file was removed"));
    check(QFileInfo::exists(external),
          QStringLiteral("alsoBundled=true does not delete external same-name file"));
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

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QNetworkProxyFactory::setUseSystemConfiguration(false);
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    QTemporaryDir dataRoot(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tmp-srnas-data-XXXXXX")));
    if (!dataRoot.isValid()) {
        QTextStream(stdout) << "[FAIL] create isolated data root\n";
        return 1;
    }
    qputenv("JM_DATA_DIR", dataRoot.path().toUtf8());
    qputenv("JM_UI_CONFIG", QDir(dataRoot.path()).filePath(QStringLiteral("config")).toUtf8());

    testManifestTraversalRejected();
    testUninstallTraversal();
    testAlsoBundledDoesNotDeleteExternalSameName();
    testPropfindCrossHostFiltered();
    testListDirAuthFailure();

    QTextStream out(stdout);
    out << "RESULT pass=" << g_passes << " fail=" << g_failures << '\n';
    out.flush();
    return g_failures == 0 ? 0 : 1;
}
