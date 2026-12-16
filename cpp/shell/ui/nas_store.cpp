#include "nas_store.h"

#include "app_paths.h"
#include "node_http.h"

#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>

namespace {

QString IniPath()
{
    return AppPaths::ConfigFile(QStringLiteral("ui.ini"));
}

QString BasicAuth(const QString &user, const QString &pass)
{
    const QByteArray raw = (user + QLatin1Char(':') + pass).toUtf8();
    return QStringLiteral("Basic ") + QString::fromLatin1(raw.toBase64());
}

QString NormalizeTarget(const NasNode &n)
{
    if (n.type == QLatin1String("local") || n.type == QLatin1String("smb"))
        return QDir::fromNativeSeparators(n.target.trimmed());
    return n.target.trimmed();
}

// 目录地址统一以 '/' 结尾：WebDAV 的集合 href 少了这个斜杠会被当成文件。
QString WithSlash(const QString &url)
{
    const QString u = url.trimmed();
    if (u.isEmpty())
        return u;
    return u.endsWith(QLatin1Char('/')) ? u : u + QLatin1Char('/');
}

// 显式端口优先；缺省时按 scheme 的默认端口归一，避免 :443 / :80 被误判为跨源。
int EffectivePort(const QUrl &u)
{
    if (u.port() != -1)
        return u.port();
    const QString scheme = u.scheme().toLower();
    if (scheme == QLatin1String("https"))
        return 443;
    if (scheme == QLatin1String("http"))
        return 80;
    return -1;
}

// WebDAV 同源判断：scheme、host（大小写不敏感）、有效端口都必须一致。
bool SameOrigin(const QUrl &a, const QUrl &b)
{
    if (!a.isValid() || !b.isValid() || a.host().isEmpty() || b.host().isEmpty())
        return false;
    if (a.scheme().compare(b.scheme(), Qt::CaseInsensitive) != 0)
        return false;
    if (a.host().compare(b.host(), Qt::CaseInsensitive) != 0)
        return false;
    return EffectivePort(a) == EffectivePort(b);
}

// PROPFIND 请求体：只问浏览要用到的四个属性（displayname / resourcetype /
// getcontentlength / getlastmodified），别的不问——有些服务器会对没声明的属性回 404 propstat。
const char *kPropfindBody =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<d:propfind xmlns:d=\"DAV:\"><d:prop>"
    "<d:displayname/><d:resourcetype/><d:getcontentlength/><d:getlastmodified/>"
    "</d:prop></d:propfind>";

constexpr int kListTimeoutMs = 20000;
constexpr qint64 kListMaxBytes = 8 * 1024 * 1024;
constexpr int kStallMs = 60000;
constexpr int kOverallCapMs = 30 * 60 * 1000;
constexpr int kCancelPollMs = 200;
constexpr qint64 kProgressStep = 64 * 1024;

QString DescribeNetError(QNetworkReply::NetworkError e)
{
    switch (e) {
    case QNetworkReply::NoError:
        return QString();
    case QNetworkReply::ConnectionRefusedError:
        return QStringLiteral("无法连接到服务器（对方拒绝了连接）");
    case QNetworkReply::RemoteHostClosedError:
        return QStringLiteral("服务器提前断开了连接");
    case QNetworkReply::HostNotFoundError:
        return QStringLiteral("找不到服务器地址，请检查节点地址是否写对");
    case QNetworkReply::TimeoutError:
        return QStringLiteral("连接超时，请检查网络后重试");
    case QNetworkReply::SslHandshakeFailedError:
        return QStringLiteral("安全连接（TLS）握手失败，证书可能不受信任");
    case QNetworkReply::AuthenticationRequiredError:
        return QStringLiteral("认证失败：用户名或密码不正确");
    case QNetworkReply::ProxyAuthenticationRequiredError:
        return QStringLiteral("代理要求认证，请先在代理设置里填写账号");
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyNotFoundError:
        return QStringLiteral("代理不可用，请检查代理设置");
    case QNetworkReply::ContentAccessDenied:
        return QStringLiteral("认证失败：账号没有访问该路径的权限");
    case QNetworkReply::ContentOperationNotPermittedError:
        return QStringLiteral("服务器不支持该操作");
    case QNetworkReply::ContentNotFoundError:
        return QStringLiteral("路径不存在");
    case QNetworkReply::ContentReSendError:
        return QStringLiteral("请求被服务器中断，请重试");
    case QNetworkReply::TemporaryNetworkFailureError:
    case QNetworkReply::NetworkSessionFailedError:
        return QStringLiteral("网络暂时不可用，请稍后重试");
    case QNetworkReply::ProtocolFailure:
        return QStringLiteral("服务器返回的响应无法解析");
    default:
        return QStringLiteral("网络错误，请检查网络后重试");
    }
}

}  // namespace

namespace NasStore {

QStringList Types()
{
    return {QStringLiteral("local"), QStringLiteral("webdav"), QStringLiteral("smb")};
}

QString TypeLabel(const QString &type)
{
    if (type == QLatin1String("local"))
        return QStringLiteral("本地目录");
    if (type == QLatin1String("webdav"))
        return QStringLiteral("WebDAV");
    if (type == QLatin1String("smb"))
        return QStringLiteral("SMB 共享");
    return type;
}

QString TypeGlyphHint(const QString &type)
{
    if (type == QLatin1String("local"))
        return QStringLiteral("DIR");
    if (type == QLatin1String("webdav"))
        return QStringLiteral("DAV");
    if (type == QLatin1String("smb"))
        return QStringLiteral("SMB");
    return QStringLiteral("?");
}

QVector<NasNode> Load()
{
    QVector<NasNode> out;
    const QString ini = IniPath();
    if (ini.isEmpty())
        return out;
    QSettings s(ini, QSettings::IniFormat);
    const QString raw = s.value(QStringLiteral("nas/nodes")).toString();
    if (raw.trimmed().isEmpty())
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isArray())
        return out;
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject o = v.toObject();
        NasNode n;
        n.id = o.value(QLatin1String("id")).toString();
        n.name = o.value(QLatin1String("name")).toString();
        n.type = o.value(QLatin1String("type")).toString();
        n.target = o.value(QLatin1String("target")).toString();
        n.user = o.value(QLatin1String("user")).toString();
        n.pass = o.value(QLatin1String("pass")).toString();
        if (n.id.isEmpty() || n.type.isEmpty() || n.target.isEmpty())
            continue;
        n.status = QStringLiteral("未校验");
        out.append(n);
    }
    return out;
}

bool Save(const QVector<NasNode> &nodes, QString *error)
{
    const QString ini = IniPath();
    if (ini.isEmpty()) {
        if (error)
            *error = QStringLiteral("配置目录不可写");
        return false;
    }
    QJsonArray arr;
    for (const NasNode &n : nodes) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), n.id);
        o.insert(QStringLiteral("name"), n.name);
        o.insert(QStringLiteral("type"), n.type);
        o.insert(QStringLiteral("target"), n.target);
        o.insert(QStringLiteral("user"), n.user);
        o.insert(QStringLiteral("pass"), n.pass);
        arr.append(o);
    }
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue(QStringLiteral("nas/nodes"),
                   QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
    }
    if (!QFileInfo::exists(ini)) {
        if (error)
            *error = QStringLiteral("写入 ui.ini 失败");
        return false;
    }
    if (error)
        error->clear();
    return true;
}

bool Validate(NasNode *node, QString *error)
{
    if (!node)
        return false;
    node->name = node->name.trimmed();
    node->target = node->target.trimmed();
    if (node->name.isEmpty()) {
        if (error)
            *error = QStringLiteral("请填写名称");
        return false;
    }
    if (node->target.isEmpty()) {
        if (error)
            *error = QStringLiteral("请填写地址");
        return false;
    }
    if (!Types().contains(node->type)) {
        if (error)
            *error = QStringLiteral("未知类型：%1").arg(node->type);
        return false;
    }
    if (node->type == QLatin1String("webdav")) {
        const QUrl u(node->target);
        if (!u.isValid() || u.host().isEmpty()
            || (u.scheme() != QLatin1String("https") && u.scheme() != QLatin1String("http"))) {
            if (error)
                *error = QStringLiteral("WebDAV 地址需形如 https://host/dav/");
            return false;
        }
    } else if (node->type == QLatin1String("smb")) {
        // Windows 的 UNC 形态：\\host\share（也接受 //host/share）
        const QString t = QDir::fromNativeSeparators(node->target);
        if (!t.startsWith(QLatin1String("//")) || t.count(QLatin1Char('/')) < 3) {
            if (error)
                *error = QStringLiteral("SMB 地址需形如 \\\\host\\share");
            return false;
        }
    }
    if (node->id.isEmpty())
        node->id = QStringLiteral("nas-%1").arg(QDateTime::currentMSecsSinceEpoch());
    node->status = QStringLiteral("未校验");
    if (error)
        error->clear();
    return true;
}

QString DescribeProbe(const NasNode &node)
{
    if (node.type == QLatin1String("webdav")) {
        QString url = NormalizeTarget(node);
        if (!url.endsWith(QLatin1Char('/')))
            url += QLatin1Char('/');
        return QStringLiteral("PROPFIND %1 depth=0 auth=%2")
            .arg(url, node.user.isEmpty() ? QStringLiteral("none") : QStringLiteral("basic"));
    }
    return QStringLiteral("STAT %1").arg(NormalizeTarget(node));
}

void Probe(const NasNode &node, const std::function<void(const NasNode &)> &done)
{
    NasNode result = node;
    result.checkedMs = QDateTime::currentMSecsSinceEpoch();

    if (node.type != QLatin1String("webdav")) {
        // local / smb：交给系统判断（SMB 需先由用户在系统里映射，见头注释）
        const QString path = NormalizeTarget(node);
        const QFileInfo fi(path);
        result.ok = fi.exists() && fi.isDir();
        if (result.ok) {
            result.status = QStringLiteral("可用");
        } else if (node.type == QLatin1String("smb")) {
            result.status = QStringLiteral("失败：路径不可见（需先在系统映射该共享）");
        } else {
            result.status = QStringLiteral("失败：目录不存在");
        }
        done(result);
        return;
    }

    QString url = NormalizeTarget(node);
    if (!url.endsWith(QLatin1Char('/')))
        url += QLatin1Char('/');

    auto *http = new NodeHttp();
    NodeHttpRequest req;
    req.method = QByteArrayLiteral("PROPFIND");
    req.url = QUrl(url);
    req.timeoutMs = 8000;
    req.maxBytes = 64 * 1024;
    req.allowQuic = false;
    req.headers.insert(QStringLiteral("Depth"), QStringLiteral("0"));
    req.headers.insert(QStringLiteral("Content-Type"), QStringLiteral("application/xml; charset=utf-8"));
    if (!node.user.isEmpty())
        req.headers.insert(QStringLiteral("Authorization"), BasicAuth(node.user, node.pass));
    req.body = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<d:propfind xmlns:d=\"DAV:\"><d:prop><d:resourcetype/></d:prop></d:propfind>");

    QObject::connect(http, &NodeHttp::Log, http, [](const QString &) {});
    http->Send(req, [http, result, done](const NodeHttpResponse &r) mutable {
        if (!r.ok) {
            result.ok = false;
            result.status = QStringLiteral("失败：%1").arg(r.error.isEmpty()
                                                               ? QStringLiteral("网络错误")
                                                               : r.error);
        } else if (r.status == 207 || r.status == 200) {
            result.ok = true;
            result.status = QStringLiteral("可用");
        } else {
            result.ok = false;
            result.status = QStringLiteral("失败：%1").arg(DescribeStatus(r.status));
        }
        done(result);
        http->deleteLater();
    });
}

// ------------------------------------------------------------------ 浏览 / 下载

bool SupportsBrowse(const QString &type)
{
    return type == QLatin1String("webdav");
}

QString BrowseHint(const QString &type)
{
    if (type == QLatin1String("webdav"))
        return QString();
    if (type == QLatin1String("smb"))
        return QStringLiteral("SMB 未实现协议栈：请先在系统里映射网络驱动器，本应用只做可用性校验。");
    if (type == QLatin1String("local"))
        return QStringLiteral("本地目录只做可用性校验，网络存储页不提供浏览。");
    return QStringLiteral("该类型不支持浏览。");
}

QString RootUrl(const NasNode &node)
{
    if (!SupportsBrowse(node.type))
        return QString();
    return WithSlash(NormalizeTarget(node));
}

QString ParentUrl(const QString &url)
{
    QUrl u(url.trimmed());
    if (!u.isValid() || u.host().isEmpty())
        return QString();
    QString p = u.path();
    while (p.endsWith(QLatin1Char('/')))
        p.chop(1);
    const int slash = p.lastIndexOf(QLatin1Char('/'));
    if (slash < 0)
        return QString();
    p = p.left(slash + 1);
    if (p.isEmpty() || p == QLatin1String("/"))
        return QString();
    u.setPath(p);
    return u.toString();
}

QString DescribeStatus(int status)
{
    switch (status) {
    case 0:
        return QStringLiteral("没有收到服务器响应");
    case 200:
    case 207:
        return QStringLiteral("成功");
    case 401:
        return QStringLiteral("认证失败：用户名或密码不正确");
    case 403:
        return QStringLiteral("认证失败：账号没有访问该路径的权限");
    case 404:
        return QStringLiteral("路径不存在");
    case 405:
        return QStringLiteral("服务器不支持 WebDAV 目录读取");
    case 407:
        return QStringLiteral("代理要求认证");
    case 409:
        return QStringLiteral("路径冲突（上级目录可能不存在）");
    case 423:
        return QStringLiteral("该路径已被锁定");
    case 500:
        return QStringLiteral("服务器内部错误");
    case 501:
        return QStringLiteral("服务器不支持该操作");
    case 502:
        return QStringLiteral("网关错误");
    case 503:
        return QStringLiteral("服务暂时不可用，请稍后重试");
    case 504:
        return QStringLiteral("服务器响应超时");
    case 507:
        return QStringLiteral("服务器存储空间不足");
    default:
        if (status >= 500)
            return QStringLiteral("服务器出错了，请稍后重试");
        if (status >= 400)
            return QStringLiteral("请求被服务器拒绝");
        return QStringLiteral("服务器返回了未预期的响应");
    }
}

bool ParsePropfind(const QByteArray &xml, const QString &baseUrl, const QString &selfUrl,
                   QVector<NasEntry> *entries, QString *error)
{
    if (entries)
        entries->clear();
    auto fail = [&](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    if (xml.trimmed().isEmpty())
        return fail(QStringLiteral("服务器没有返回目录内容"));

    // 一组 <prop>：只在它的 propstat 是 200（或没写 status）时才采纳，
    // 否则 404 propstat 里的空属性会把 200 那组覆盖掉。
    struct PropSet
    {
        QString displayName;
        QString lastModified;
        qint64 size = -1;
        bool isDir = false;
    };

    const QUrl base(baseUrl);
    const QString selfPath = QUrl(selfUrl).path();

    QXmlStreamReader xr(xml);
    bool inResponse = false;
    bool inPropstat = false;
    bool inProp = false;
    bool inResType = false;
    bool committed = false;
    bool sawResponse = false;
    bool sawStart = false;
    QString rootName;   // 文档根元素的本地名（小写）
    QString rootNs;     // 文档根元素的命名空间 URI
    QString href;
    QString statusText;
    QString capture;
    QString text;
    PropSet resp;
    PropSet cur;
    QVector<NasEntry> out;

    auto adopt = [&] {
        if (committed)
            return;
        if (!statusText.isEmpty() && !statusText.contains(QLatin1String(" 200")))
            return;
        resp = cur;
        committed = true;
    };

    while (!xr.atEnd()) {
        xr.readNext();
        if (xr.isStartElement()) {
            if (!sawStart) {
                sawStart = true;
                rootName = xr.name().toString().toLower();
                rootNs = xr.namespaceUri().toString();
            }
            const QString n = xr.name().toString().toLower();
            if (n == QLatin1String("response")) {
                inResponse = true;
                committed = false;
                href.clear();
                resp = PropSet();
                sawResponse = true;
            } else if (!inResponse) {
                continue;
            } else if (n == QLatin1String("propstat")) {
                inPropstat = true;
                statusText.clear();
                cur = PropSet();
            } else if (n == QLatin1String("prop")) {
                inProp = true;
            } else if (inProp && n == QLatin1String("resourcetype")) {
                inResType = true;
            } else if (inResType) {
                if (n == QLatin1String("collection"))
                    cur.isDir = true;
            } else if (inProp
                       && (n == QLatin1String("displayname")
                           || n == QLatin1String("getcontentlength")
                           || n == QLatin1String("getlastmodified"))) {
                capture = n;
                text.clear();
            } else if (!inPropstat && !inProp && href.isEmpty()
                       && n == QLatin1String("href")) {
                capture = n;
                text.clear();
            } else if (inPropstat && !inProp && n == QLatin1String("status")) {
                capture = n;
                text.clear();
            }
        } else if (xr.isCharacters()) {
            if (!capture.isEmpty())
                text += xr.text();
        } else if (xr.isEndElement()) {
            const QString n = xr.name().toString().toLower();
            if (!capture.isEmpty() && n == capture) {
                const QString v = text.trimmed();
                if (capture == QLatin1String("href"))
                    href = v;
                else if (capture == QLatin1String("status"))
                    statusText = v;
                else if (capture == QLatin1String("displayname"))
                    cur.displayName = v;
                else if (capture == QLatin1String("getlastmodified"))
                    cur.lastModified = v;
                else if (capture == QLatin1String("getcontentlength")) {
                    bool ok = false;
                    const qint64 s = v.toLongLong(&ok);
                    cur.size = ok ? s : -1;
                }
                capture.clear();
                text.clear();
            }
            if (n == QLatin1String("resourcetype")) {
                inResType = false;
            } else if (n == QLatin1String("prop")) {
                inProp = false;
            } else if (n == QLatin1String("propstat")) {
                adopt();
                inPropstat = false;
            } else if (n == QLatin1String("response")) {
                inResponse = false;
                if (href.isEmpty())
                    continue;
                QUrl u = base.resolved(QUrl::fromEncoded(href.toUtf8()));
                if (!u.isValid() || u.host().isEmpty())
                    continue;
                // PROPFIND 的 href 可以指向任意主机；Authorization 只应发给当前 NAS，
                // 跨主机条目必须丢弃，否则 Basic 凭据会被带往第三方。
                if (!SameOrigin(base, u)) {
                    // 只记录 host:port，避免把 href 里可能夹带的 userinfo 写进日志。
                    qWarning("NAS PROPFIND: 跳过非同源条目 host=%s:%d（基址 host=%s:%d）",
                             qPrintable(u.host()), EffectivePort(u),
                             qPrintable(base.host()), EffectivePort(base));
                    continue;
                }
                QString path = u.path();
                if (resp.isDir && !path.endsWith(QLatin1Char('/'))) {
                    path += QLatin1Char('/');
                    u.setPath(path);
                }
                if (path.isEmpty())
                    continue;
                // 自身（被列的那个目录）与越界的 href 一律跳过
                if (!selfPath.isEmpty()) {
                    if (path.compare(selfPath, Qt::CaseInsensitive) == 0)
                        continue;
                    if (!path.startsWith(selfPath, Qt::CaseInsensitive))
                        continue;
                }
                NasEntry e;
                e.isDir = resp.isDir;
                e.size = resp.isDir ? -1 : resp.size;
                e.modified = resp.lastModified;
                e.url = u.toString();
                e.name = resp.displayName.trimmed();
                if (e.name.isEmpty()) {
                    QString p = path;
                    while (p.endsWith(QLatin1Char('/')))
                        p.chop(1);
                    e.name = p.section(QLatin1Char('/'), -1);
                    if (e.name.isEmpty())
                        e.name = QStringLiteral("/");
                }
                out.append(e);
            }
        }
    }

    // 畸形/截断 XML（包括读到一半的 <response>）一律拒绝：半截目录不能当完整结果返回。
    if (xr.hasError())
        return fail(QStringLiteral("服务器返回的目录数据无法解析"));
    if (!sawStart)
        return fail(QStringLiteral("服务器没有返回目录内容"));
    // 根元素必须是 DAV 的 <multistatus>（兼容未声明命名空间的简化响应），
    // 避免把其它 XML 文档里恰好同名的 response/href 当成目录项。
    if (rootName != QLatin1String("multistatus")
        || (!rootNs.isEmpty()
            && rootNs.compare(QLatin1String("DAV:"), Qt::CaseInsensitive) != 0))
        return fail(QStringLiteral("服务器返回的目录数据无法解析"));
    if (!sawResponse)
        return fail(QStringLiteral("服务器没有返回目录内容"));

    std::sort(out.begin(), out.end(), [](const NasEntry &a, const NasEntry &b) {
        if (a.isDir != b.isDir)
            return a.isDir;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });

    if (entries)
        *entries = out;
    if (error)
        error->clear();
    return true;
}

bool ListDir(const NasNode &node, const QString &url, QVector<NasEntry> *entries,
             QString *error)
{
    if (entries)
        entries->clear();
    auto fail = [&](const QString &m) {
        if (error)
            *error = m;
        return false;
    };

    if (!SupportsBrowse(node.type))
        return fail(BrowseHint(node.type));
    const QString root = RootUrl(node);
    const QString target = WithSlash(url);
    if (root.isEmpty() || target.isEmpty())
        return fail(QStringLiteral("节点地址无效"));
    // 只允许列节点根之下的目录：href 解析出来的绝对地址不能跳出节点范围
    if (!target.startsWith(root, Qt::CaseInsensitive))
        return fail(QStringLiteral("只能浏览该节点地址下的内容"));

    QNetworkAccessManager nam;
    QNetworkRequest req{QUrl(target)};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JMComic-qt/webdav"));
    req.setRawHeader(QByteArrayLiteral("Depth"), QByteArrayLiteral("1"));
    req.setRawHeader(QByteArrayLiteral("Content-Type"),
                     QByteArrayLiteral("application/xml; charset=utf-8"));
    if (!node.user.isEmpty())
        req.setRawHeader(QByteArrayLiteral("Authorization"),
                         BasicAuth(node.user, node.pass).toLatin1());

    QNetworkReply *reply =
        nam.sendCustomRequest(req, QByteArrayLiteral("PROPFIND"), QByteArray(kPropfindBody));

    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    bool timedOut = false;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        reply->abort();
    });
    timeout.start(kListTimeoutMs);
    loop.exec();
    timeout.stop();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto netErr = reply->error();
    const QByteArray data = reply->readAll();
    reply->deleteLater();

    if (timedOut)
        return fail(QStringLiteral("读取目录超时，请检查网络后重试"));
    if (status >= 400)
        return fail(DescribeStatus(status));
    if (netErr != QNetworkReply::NoError) {
        const QString m = DescribeNetError(netErr);
        return fail(m.isEmpty() ? QStringLiteral("网络错误，请检查网络后重试") : m);
    }
    if (data.size() > kListMaxBytes)
        return fail(QStringLiteral("目录内容过多，无法在应用内显示"));

    return ParsePropfind(data, target, target, entries, error);
}

bool Download(const NasNode &node, const QString &url, const QString &destPath,
              qint64 expectedSize, const std::function<void(qint64, qint64)> &progress,
              const std::function<bool()> &cancel, QString *error)
{
    auto fail = [&](const QString &m) {
        if (error)
            *error = m;
        return false;
    };

    if (!SupportsBrowse(node.type))
        return fail(BrowseHint(node.type));
    if (destPath.isEmpty())
        return fail(QStringLiteral("没有可用的下载目录"));
    const QUrl target(url);
    if (!target.isValid() || target.host().isEmpty())
        return fail(QStringLiteral("文件地址无效"));

    const QString dir = QFileInfo(destPath).absolutePath();
    if (!QDir().mkpath(dir))
        return fail(QStringLiteral("无法创建下载目录，请检查存储权限"));

    // QSaveFile：先写同目录临时文件，commit() 时原子改名覆盖目标；失败/取消时丢弃临时文件，
    // 目标路径上永远只有"完整的旧文件"或"完整的新文件"。
    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly))
        return fail(QStringLiteral("无法在下载目录里创建文件，请检查存储空间与权限"));

    QNetworkAccessManager nam;
    QNetworkRequest req{target};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JMComic-qt/webdav"));
    if (!node.user.isEmpty())
        req.setRawHeader(QByteArrayLiteral("Authorization"),
                         BasicAuth(node.user, node.pass).toLatin1());

    QNetworkReply *reply = nam.get(req);

    QEventLoop loop;
    qint64 total = expectedSize > 0 ? expectedSize : 0;
    qint64 received = 0;
    qint64 lastEmit = 0;
    bool aborted = false;
    QString abortReason;

    QTimer stall;
    stall.setSingleShot(true);
    QObject::connect(&stall, &QTimer::timeout, &loop, [&] {
        if (aborted)
            return;
        aborted = true;
        abortReason = QStringLiteral("下载停滞：长时间没有收到数据");
        reply->abort();
    });
    stall.start(kStallMs);

    QTimer cap;
    cap.setSingleShot(true);
    QObject::connect(&cap, &QTimer::timeout, &loop, [&] {
        if (aborted)
            return;
        aborted = true;
        abortReason = QStringLiteral("下载超时");
        reply->abort();
    });
    cap.start(kOverallCapMs);

    // 取消不只在有数据时检查：网络卡住时也要能立刻收手
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (aborted || !cancel || !cancel())
            return;
        aborted = true;
        abortReason = QStringLiteral("已取消");
        reply->abort();
    });
    poll.start(kCancelPollMs);

    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop,
                     [&](qint64, qint64 t) {
                         if (t > 0)
                             total = t;
                     });

    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (aborted)
            return;
        if (cancel && cancel()) {
            aborted = true;
            abortReason = QStringLiteral("已取消");
            reply->abort();
            return;
        }
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        stall.start(kStallMs);
        if (out.write(chunk) != chunk.size()) {
            aborted = true;
            abortReason = QStringLiteral("写入磁盘失败（空间不足或目录不可写）");
            reply->abort();
            return;
        }
        received += chunk.size();
        if (progress && (received - lastEmit >= kProgressStep
                         || (total > 0 && received >= total))) {
            lastEmit = received;
            progress(received, total > 0 ? total : received);
        }
    });

    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto netErr = reply->error();
    if (!aborted) {
        const QByteArray tail = reply->readAll();
        if (!tail.isEmpty()) {
            if (out.write(tail) != tail.size()) {
                aborted = true;
                abortReason = QStringLiteral("写入磁盘失败（空间不足或目录不可写）");
            } else {
                received += tail.size();
            }
        }
    }
    reply->deleteLater();

    if (aborted) {
        out.cancelWriting();
        return fail(abortReason.isEmpty() ? QStringLiteral("下载中止") : abortReason);
    }
    if (status >= 400) {
        out.cancelWriting();
        return fail(DescribeStatus(status));
    }
    if (netErr != QNetworkReply::NoError) {
        out.cancelWriting();
        const QString m = DescribeNetError(netErr);
        return fail(m.isEmpty() ? QStringLiteral("网络错误，请检查网络后重试") : m);
    }
    if (expectedSize > 0 && received != expectedSize) {
        out.cancelWriting();
        return fail(QStringLiteral("下载不完整：收到的数据与服务器上的文件大小不一致"));
    }
    if (progress)
        progress(received, total > 0 ? total : received);
    if (!out.commit())
        return fail(QStringLiteral("保存失败：无法写入下载目录，请检查存储空间与权限"));
    if (error)
        error->clear();
    return true;
}

QString DownloadDir()
{
    const QString base = AppPaths::DataDir();
    if (base.isEmpty())
        return QString();
    const QString dir = QDir(base).filePath(QStringLiteral("nas"));
    if (!QDir().mkpath(dir))
        return QString();
    return dir;
}

QString SafeFileName(const QString &name)
{
    QString s = name.trimmed();
    // 远端 displayname 可能带路径：只取最后一段
    s = s.section(QLatin1Char('/'), -1);
    s = s.section(QLatin1Char('\\'), -1);

    static const QString bad = QStringLiteral("<>:\"|?*");
    QString out;
    out.reserve(s.size());
    for (const QChar c : s) {
        if (c.unicode() < 0x20 || bad.contains(c))
            out += QLatin1Char('_');
        else
            out += c;
    }
    out = out.trimmed();
    while (out.startsWith(QLatin1Char('.')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' ')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("download.bin");

    static const QStringList reserved = {
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9")};
    const QString stem = out.section(QLatin1Char('.'), 0, 0).toUpper();
    if (reserved.contains(stem))
        out = QLatin1Char('_') + out;
    if (out.size() > 120)
        out = out.left(120);
    return out;
}

QString SelfTest()
{
    QStringList out;
    const QVector<NasNode> backup = Load();
    out << QStringLiteral("nas-store: backup=%1").arg(backup.size());

    // 临时目录 = 一个"真实存在的本地节点"。
    // JM_NAS_TEST_DIR 可覆盖：CI/沙箱里 %TEMP% 可能被策略禁写，测试需要指到可写目录。
    const QString base = qEnvironmentVariable("JM_NAS_TEST_DIR").trimmed().isEmpty()
                             ? QDir::tempPath()
                             : qEnvironmentVariable("JM_NAS_TEST_DIR");
    const QString tmp = QDir(base).filePath(QStringLiteral("jm-nas-store-%1")
                                               .arg(QDateTime::currentMSecsSinceEpoch()));
    const bool made = QDir().mkpath(tmp);
    out << QStringLiteral("nas-store: tmp=%1 made=%2").arg(tmp).arg(made ? 1 : 0);

    NasNode local;
    local.name = QStringLiteral("自检目录");
    local.type = QStringLiteral("local");
    local.target = tmp;
    QString err;
    const bool validLocal = Validate(&local, &err);
    out << QStringLiteral("nas-store: validate-local=%1 err=%2").arg(validLocal ? 1 : 0).arg(err);
    bool probeOk = false;
    if (validLocal) {
        Probe(local, [&probeOk](const NasNode &r) { probeOk = r.ok; });
        out << QStringLiteral("nas-store: probe-local=%1 (expect 1) tmp-exists=%2 isdir=%3 target=%4")
                   .arg(probeOk ? 1 : 0)
                   .arg(QFileInfo::exists(tmp) ? 1 : 0)
                   .arg(QFileInfo(tmp).isDir() ? 1 : 0)
                   .arg(QDir::fromNativeSeparators(local.target));
    }

    QVector<NasNode> list = backup;
    list.append(local);
    const bool saved = Save(list, &err);
    const QVector<NasNode> reloaded = Load();
    out << QStringLiteral("nas-store: save=%1 roundtrip=%2 (expect %3)")
               .arg(saved ? 1 : 0)
               .arg(reloaded.size())
               .arg(backup.size() + 1);

    // 负面：不存在的目录必须判失败；WebDAV 缺 scheme 必须拒绝
    NasNode missing;
    missing.name = QStringLiteral("不存在");
    missing.type = QStringLiteral("local");
    missing.target = tmp + QStringLiteral("/nope");
    const bool validMissing = Validate(&missing, &err);
    bool missingProbe = true;
    if (validMissing)
        Probe(missing, [&missingProbe](const NasNode &r) { missingProbe = r.ok; });
    out << QStringLiteral("nas-store: probe-missing=%1 (expect 0)").arg(missingProbe ? 1 : 0);

    NasNode badDav;
    badDav.name = QStringLiteral("坏地址");
    badDav.type = QStringLiteral("webdav");
    badDav.target = QStringLiteral("nas.local/dav");
    const bool validDav = Validate(&badDav, &err);
    out << QStringLiteral("nas-store: validate-bad-dav=%1 (expect 0) err=%2")
               .arg(validDav ? 1 : 0)
               .arg(err);

    // 离线回归：PROPFIND 207 解析（不触网）。自身条目必须被跳过、目录排在文件前。
    {
        const QByteArray xml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<D:multistatus xmlns:D=\"DAV:\">"
            "<D:response><D:href>/dav/</D:href><D:propstat><D:prop>"
            "<D:displayname>dav</D:displayname>"
            "<D:resourcetype><D:collection/></D:resourcetype>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            "<D:response><D:href>/dav/b.cbz</D:href><D:propstat><D:prop>"
            "<D:displayname>b.cbz</D:displayname>"
            "<D:getcontentlength>2048</D:getcontentlength>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>"
            "<D:propstat><D:prop><D:getcontentlength/></D:prop>"
            "<D:status>HTTP/1.1 404 Not Found</D:status></D:propstat></D:response>"
            "<D:response><D:href>/dav/a%20dir/</D:href><D:propstat><D:prop>"
            "<D:resourcetype><D:collection/></D:resourcetype>"
            "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
            "</D:multistatus>";
        QVector<NasEntry> ents;
        QString perr;
        const bool pok = ParsePropfind(xml, QStringLiteral("https://h/dav/"),
                                       QStringLiteral("https://h/dav/"), &ents, &perr);
        const bool shape = ents.size() == 2 && ents.at(0).isDir
                           && ents.at(0).name == QLatin1String("a dir")
                           && !ents.at(1).isDir && ents.at(1).size == 2048;
        out << QStringLiteral("nas-store: parse-propfind=%1 entries=%2 (expect 1 / 2) shape=%3 "
                              "err=%4")
                   .arg(pok ? 1 : 0)
                   .arg(ents.size())
                   .arg(shape ? 1 : 0)
                   .arg(perr);
    }

    // 地址工具与本地文件名（纯函数，不触网）
    {
        NasNode dav;
        dav.type = QStringLiteral("webdav");
        dav.target = QStringLiteral("https://h/dav");
        const QString root = RootUrl(dav);
        const QString parent = ParentUrl(QStringLiteral("https://h/dav/sub/"));
        const QString top = ParentUrl(root);
        out << QStringLiteral("nas-store: root=%1 parent=%2 top=%3 (expect trailing-slash / "
                              "/dav/ / empty)")
                   .arg(root, parent, top);
        out << QStringLiteral("nas-store: safe-name=%1 / %2 (expect b.cbz / a_b_c_.cbz)")
                   .arg(SafeFileName(QStringLiteral("../a/b.cbz")),
                        SafeFileName(QStringLiteral("a:b*c?.cbz")));
        out << QStringLiteral("nas-store: status-401=%1").arg(DescribeStatus(401));
        out << QStringLiteral("nas-store: browse-smb=%1 webdav=%2 (expect 0 / 1)")
                   .arg(SupportsBrowse(QStringLiteral("smb")) ? 1 : 0)
                   .arg(SupportsBrowse(QStringLiteral("webdav")) ? 1 : 0);
    }

    // 还原：把这次追加的节点删掉再写回
    QVector<NasNode> restore = backup;
    Save(restore, &err);
    out << QStringLiteral("nas-store: restored=%1 final-count=%2")
               .arg(restore.size())
               .arg(Load().size());
    QDir(tmp).removeRecursively();
    return out.join(QLatin1Char('\n'));
}

}  // namespace NasStore
