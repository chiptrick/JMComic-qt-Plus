#include "single_instance.h"

#include <QCryptographicHash>
#include <QLocalServer>
#include <QLocalSocket>

#include "app_paths.h"

namespace {

QLocalServer *g_server = nullptr;

}  // namespace

QString SingleInstance::ServerName()
{
    const QString dir = AppPaths::ConfigDir();
    const QByteArray h = QCryptographicHash::hash(dir.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QStringLiteral("jmcomic-") + QString::fromLatin1(h.left(12));
}

bool SingleInstance::TryActivateExisting(int timeoutMs, QString *err)
{
    const QString name = ServerName();
    QLocalSocket sock;
    sock.connectToServer(name);
    if (!sock.waitForConnected(timeoutMs)) {
        // 连不上 = 没有活着的实例。残留的 socket 文件（Linux/macOS 上进程被
        // kill -9 会留下）必须清掉，否则下一次 listen 必然失败。
        QLocalServer::removeServer(name);
        if (err)
            *err = sock.errorString();
        return false;
    }
    sock.write(QByteArrayLiteral("show\n"));
    sock.flush();
    sock.waitForBytesWritten(timeoutMs);
    sock.disconnectFromServer();
    return true;
}

bool SingleInstance::StartServer(const std::function<void()> &onShow, QString *err)
{
    if (g_server)
        return true;
    const QString name = ServerName();
    auto *server = new QLocalServer();
    server->setSocketOptions(QLocalServer::UserAccessOption);
    QObject::connect(server, &QLocalServer::newConnection, server, [server, onShow] {
        while (QLocalSocket *conn = server->nextPendingConnection()) {
            QObject::connect(conn, &QLocalSocket::readyRead, conn, [conn] { conn->readAll(); });
            QObject::connect(conn, &QLocalSocket::disconnected, conn, &QLocalSocket::deleteLater);
            if (onShow)
                onShow();
        }
    });
    if (!server->listen(name)) {
        // 可能是上次崩溃留下的死 socket：清掉再试一次，仍失败才算真失败。
        QLocalServer::removeServer(name);
        if (!server->listen(name)) {
            if (err)
                *err = server->errorString();
            delete server;
            return false;
        }
    }
    g_server = server;
    return true;
}

void SingleInstance::Stop()
{
    if (!g_server)
        return;
    g_server->close();
    delete g_server;
    g_server = nullptr;
}

bool SingleInstance::Running()
{
    return g_server != nullptr;
}
