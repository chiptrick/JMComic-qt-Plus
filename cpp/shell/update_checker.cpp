#include "update_checker.h"

#include "app_paths.h"
#include "node_http.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <memory>

namespace {

// 上游发布线（本移植对齐的 Python 版本）。移植线自己发版时改这一行即可；
// 也可以由 ui.ini [update] version 或环境变量 JM_APP_VERSION 覆盖（回归用）。
constexpr const char *kReleaseLine = "v1.3.7";

// 「前往下载页」：与旧页面层 AboutPage::downloadUrl_ 及 Python config.UpdateUrlBack 一致。
constexpr const char *kDownloadPage = "https://github.com/tonquer/JMComic-qt/";

// 进度回调步长（字节）：太小会让主线程被 queued 调用淹没。
constexpr qint64 kProgressStep = 64 * 1024;
// 无数据静默多久判超时（每收到一块就重置，所以大文件不会被误杀）。
constexpr int kIdleTimeoutMs = 180000;
// 更新包下载硬上限：2 GiB。便携包远小于此；防止配置错误或恶意服务端把磁盘写满。
constexpr qint64 kMaxPackageBytes = qint64(2) * 1024 * 1024 * 1024;

// 下载限制默认值，回归/测试可用环境变量收紧（非法值/越界回退默认，不影响正式行为）：
//   JM_UPDATE_IDLE_TIMEOUT_MS    无数据静默超时（毫秒，>= 100）
//   JM_UPDATE_MAX_PACKAGE_BYTES  更新包大小上限（字节，> 0）
int DownloadIdleTimeoutMs()
{
    bool ok = false;
    const int v = qEnvironmentVariable("JM_UPDATE_IDLE_TIMEOUT_MS").trimmed().toInt(&ok);
    return ok && v >= 100 ? v : kIdleTimeoutMs;
}

qint64 DownloadMaxPackageBytes()
{
    bool ok = false;
    const qint64 v = qEnvironmentVariable("JM_UPDATE_MAX_PACKAGE_BYTES").trimmed().toLongLong(&ok);
    return ok && v > 0 ? v : kMaxPackageBytes;
}

// Python config.AppUrl / AppUrl2 / AppUrl3
const char *kDefaultBases[] = {
    "https://app.jpacg.cc/JMComic",
    "https://app2.jpacg.cc/JMComic",
    "https://app3.jpacg.cc/JMComic",
};

QString PlatformTag()
{
    // Python 侧是 platform.platform()，服务端只当查询参数用；这里给一个稳定可读的值。
    const QString os = QSysInfo::productType();       // windows / android / osx
    const QString ver = QSysInfo::productVersion();   // 11 / 15 ...
    return ver.isEmpty() ? os : os + QLatin1Char('-') + ver;
}

QString ConfigIniPath()
{
    const QString f = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    return f;
}

// 环境变量优先，其次 ui.ini [update]；两者都没有时返回空串（调用方按"未配置"处理）。
QString EnvOrIni(const char *env, const char *key)
{
    const QString e = qEnvironmentVariable(env).trimmed();
    if (!e.isEmpty())
        return e;
    const QString ini = ConfigIniPath();
    if (ini.isEmpty())
        return QString();
    QSettings s(ini, QSettings::IniFormat);
    return s.value(QString::fromLatin1(key)).toString().trimmed();
}

}  // namespace

UpdateChecker::UpdateChecker(QObject *parent) : QObject(parent), http_(new NodeHttp(this))
{
    bases_ = DefaultBases();
    connect(http_, &NodeHttp::Log, this, [this](const QString &l) { emit Log(l); });
}

QString UpdateChecker::ApplicationVersion()
{
    const QString v = QCoreApplication::applicationVersion();
    return v.isEmpty() ? QStringLiteral("0.0") : v;
}

QString UpdateChecker::ReleaseLine()
{
    const QString env = qEnvironmentVariable("JM_APP_VERSION").trimmed();
    if (!env.isEmpty())
        return env;
    // ui.ini 里允许覆盖：不同分支（例如跟 Python 主干或自建发行线）不必改代码。
    const QString ini = ConfigIniPath();
    if (!ini.isEmpty()) {
        QSettings s(ini, QSettings::IniFormat);
        const QString v = s.value(QStringLiteral("update/version")).toString().trimmed();
        if (!v.isEmpty())
            return v;
    }
    return QString::fromLatin1(kReleaseLine);
}

QStringList UpdateChecker::DefaultBases()
{
    const QString env = qEnvironmentVariable("JM_UPDATE_BASE").trimmed();
    if (!env.isEmpty()) {
        QStringList out;
        for (const QString &s : env.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const QString t = s.trimmed();
            if (!t.isEmpty())
                out << t;
        }
        if (!out.isEmpty())
            return out;
    }
    QStringList out;
    for (const char *b : kDefaultBases)
        out << QString::fromLatin1(b);
    return out;
}

void UpdateChecker::SetBases(const QStringList &bases)
{
    if (bases.isEmpty())
        return;
    bases_ = bases;
    baseIndex_ = 0;
}

void UpdateChecker::SetPreRelease(bool on)
{
    preRelease_ = on;
}

int UpdateChecker::VersionWeight(const QString &version, bool preRelease)
{
    static const QRegularExpression re(QStringLiteral("(\\d+)"));
    auto it = re.globalMatch(version);
    QVector<int> parts;
    while (it.hasNext() && parts.size() < 4)
        parts.append(it.next().captured(1).toInt());
    if (parts.isEmpty())
        return -1;
    while (parts.size() < 3)
        parts.append(0);
    int weight = parts.at(0) * 1000 + parts.at(1) * 100 + parts.at(2) * 10;
    if (parts.size() >= 4)
        weight += parts.at(3);
    // 非预发布：忽略第四段（Python: version //= 10）
    if (!preRelease)
        weight /= 10;
    return weight;
}

bool UpdateChecker::IsNewer(const QString &remote, const QString &local, bool preRelease)
{
    const int r = VersionWeight(remote, preRelease);
    const int l = VersionWeight(local, preRelease);
    if (r < 0 || l < 0)
        return false;
    return r > l;
}

QString UpdateChecker::ParseVersionText(const QByteArray &text)
{
    const QString t = QString::fromUtf8(text).trimmed();
    if (t.isEmpty() || t.size() > 32)
        return QString();
    static const QRegularExpression re(QStringLiteral("^v?(\\d{1,3}(\\.\\d{1,3}){1,3})$"));
    return re.match(t).hasMatch() ? t : QString();
}

UpdateChecker::Config UpdateChecker::ParseConfig(const QByteArray &text, bool *ok)
{
    Config c;
    const QString all = QString::fromUtf8(text);
    int lines = 0;
    for (const QString &raw : all.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString val = line.mid(eq + 1).trimmed();
        ++lines;
        if (key == QLatin1String("Ver")) {
            c.ver = val.toInt();
        } else if (key == QLatin1String("VerTime")) {
            c.verTime = val;
        } else if (key == QLatin1String("HeaderVer")) {
            c.headerVer = val;
        } else if (key == QLatin1String("UrlList")) {
            c.webUrls = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QLatin1String("Url2List")) {
            c.apiUrls = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QLatin1String("PicUrlList")) {
            c.imageUrls = val.split(QLatin1Char(','), Qt::SkipEmptyParts);
        } else if (key == QLatin1String("ProxyApiUrl")) {
            c.proxyApi = val;
        } else if (key == QLatin1String("CdnApiUrl")) {
            c.cdnApi = val;
        }
    }
    for (QStringList *list : {&c.webUrls, &c.apiUrls, &c.imageUrls}) {
        for (QString &u : *list)
            u = u.trimmed();
        list->removeAll(QString());
    }
    // 只有 Ver 或域名表至少有一项才算"解析到了东西"：错误页/空响应不能冒充配置。
    c.ok = lines > 0 && (c.ver > 0 || !c.webUrls.isEmpty() || !c.apiUrls.isEmpty());
    if (ok)
        *ok = c.ok;
    return c;
}

void UpdateChecker::RotateBase(const QString &why)
{
    if (bases_.size() <= 1)
        return;
    baseIndex_ = (baseIndex_ + 1) % bases_.size();
    emit Log(QStringLiteral("update base -> %1（%2）").arg(bases_.value(baseIndex_), why));
}

void UpdateChecker::GetText(const QString &path, int timeoutMs,
                            const std::function<void(bool, int, const QByteArray &, const QString &)> &cb)
{
    // base 轮换：网络层失败才换（与 JmApi 同口径）；HTTP 4xx/5xx 说明已经连上了。
    // 递归 lambda 只能弱引用自身：shared_ptr -> std::function -> shared_ptr 会形成
    // 引用环，每次调用都永久泄漏。在途强引用由网络回调里的 fn 持有，回调结束即释放。
    auto attempt = std::make_shared<std::function<void(int)>>();
    const std::weak_ptr<std::function<void(int)>> weakAttempt = attempt;
    auto self = this;
    *attempt = [self, path, timeoutMs, cb, weakAttempt](int tried) {
        // 首次调用时 GetText 还持有 attempt；重试时由上一个网络回调里的 fn 持有。
        const auto fn = weakAttempt.lock();
        if (!fn)
            return;
        const QString base = self->bases_.value(self->baseIndex_);
        NodeHttpRequest req;
        req.method = QByteArrayLiteral("GET");
        QUrl url(base + path);
        if (!url.isValid()) {
            cb(false, 0, QByteArray(), QStringLiteral("更新地址非法：%1").arg(base + path));
            return;
        }
        req.url = url;
        req.timeoutMs = timeoutMs;
        req.maxBytes = 256 * 1024;
        // 固定走 TLS/HTTP1.1：这条路径要的是"稳定拿到文本"，不需要 H3 的额外延迟。
        req.allowQuic = false;
        req.headers.insert(QStringLiteral("Accept"), QStringLiteral("text/plain,*/*"));
        self->http_->Send(req, [self, tried, cb, fn, weakAttempt](const NodeHttpResponse &r) {
            if (r.ok && r.status >= 200 && r.status < 300) {
                cb(true, r.status, r.body, QString());
                return;
            }
            if (!r.ok && tried + 1 < self->bases_.size()) {
                self->RotateBase(r.error.isEmpty() ? QStringLiteral("transport") : r.error);
                if (auto next = weakAttempt.lock())
                    (*next)(tried + 1);
                return;
            }
            cb(false, r.status, r.body,
               r.ok ? QStringLiteral("HTTP %1").arg(r.status)
                    : (r.error.isEmpty() ? QStringLiteral("网络失败") : r.error));
        });
    };
    (*attempt)(0);
}

void UpdateChecker::Check()
{
    if (checking_)
        return;
    checking_ = true;
    const QString local = ReleaseLine();
    const bool pre = preRelease_
                     || qEnvironmentVariable("JM_UPDATE_PRERELEASE") == QLatin1String("1");
    const QString file = pre ? QStringLiteral("/version_pre.txt") : QStringLiteral("/version.txt");

    QUrlQuery q;
    q.addQueryItem(QStringLiteral("version"), local);
    q.addQueryItem(QStringLiteral("platform"), PlatformTag());
    const QString path = file + QLatin1Char('?') + q.toString(QUrl::FullyEncoded);

    emit Log(QStringLiteral("update check: local=%1 pre=%2 base=%3")
                 .arg(local, pre ? QStringLiteral("1") : QStringLiteral("0"),
                      bases_.value(baseIndex_)));

    GetText(path, 12000, [this, local, pre](bool ok, int status, const QByteArray &body,
                                            const QString &error) {
        if (!ok) {
            checking_ = false;
            emit Log(QStringLiteral("update check failed: status=%1 err=%2").arg(status).arg(error));
            emit CheckFinished(false, false, QString(), error);
            return;
        }
        const QString remote = ParseVersionText(body);
        if (remote.isEmpty()) {
            checking_ = false;
            emit Log(QStringLiteral("update check: 非法版本正文 len=%1").arg(body.size()));
            emit CheckFinished(false, false, QString(),
                               QStringLiteral("版本文件格式不符（返回的不是版本号）"));
            return;
        }
        if (!IsNewer(remote, local, pre)) {
            checking_ = false;
            emit Log(QStringLiteral("update check: already latest (remote=%1 local=%2)")
                         .arg(remote, local));
            emit CheckFinished(true, false, remote, QString());
            return;
        }
        emit Log(QStringLiteral("update check: new version %1 (local=%2)").arg(remote, local));
        emit CheckFinished(true, true, remote, QString());

        // 拉更新日志：与 Python 一致，路径是 <base>/<新版本>.txt
        QUrlQuery q2;
        q2.addQueryItem(QStringLiteral("version"), local);
        q2.addQueryItem(QStringLiteral("platform"), PlatformTag());
        const QString version = remote.startsWith(QLatin1Char('v')) ? remote
                                                                    : QLatin1Char('v') + remote;
        const QString logPath = QStringLiteral("/%1.txt?%2")
                                    .arg(version, q2.toString(QUrl::FullyEncoded));
        GetText(logPath, 12000, [this, remote](bool ok2, int status2, const QByteArray &body2,
                                               const QString &error2) {
            checking_ = false;
            const QString text = QString::fromUtf8(body2).trimmed();
            if (!ok2 || text.isEmpty()) {
                emit Log(QStringLiteral("update log failed: status=%1 err=%2")
                             .arg(status2)
                             .arg(error2));
                emit ChangelogReady(false, remote, QString(),
                                    error2.isEmpty() ? QStringLiteral("更新日志为空") : error2);
                return;
            }
            emit ChangelogReady(true, remote, text, QString());
        });
    });
}

void UpdateChecker::FetchConfig()
{
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("version"), ReleaseLine());
    q.addQueryItem(QStringLiteral("platform"), PlatformTag());
    const QString path = QStringLiteral("/config.txt?") + q.toString(QUrl::FullyEncoded);

    GetText(path, 12000, [this](bool ok, int status, const QByteArray &body, const QString &error) {
        if (!ok) {
            emit Log(QStringLiteral("update config failed: status=%1 err=%2").arg(status).arg(error));
            emit ConfigReady(false, config_, error);
            return;
        }
        bool parsed = false;
        const Config c = ParseConfig(body, &parsed);
        if (!parsed) {
            emit Log(QStringLiteral("update config: 解析失败 len=%1").arg(body.size()));
            emit ConfigReady(false, config_, QStringLiteral("配置内容无法解析"));
            return;
        }
        config_ = c;
        emit Log(QStringLiteral("update config: Ver=%1 VerTime=%2 web=%3 api=%4 img=%5 header=%6")
                     .arg(c.ver)
                     .arg(c.verTime)
                     .arg(c.webUrls.size())
                     .arg(c.apiUrls.size())
                     .arg(c.imageUrls.size())
                     .arg(c.headerVer));
        // 只落"账号网页流程需要"的字段：域名表缓存下来，下次启动即使更新服务不可达，
        // 注册/找回密码仍有可用的 Web 域名。API/图床域名不落盘、也不应用
        // （它们由 ProxyConfig 负责，擅自覆盖会改变已验收的线路行为）。
        const QString ini = ConfigIniPath();
        if (!ini.isEmpty() && !c.webUrls.isEmpty()) {
            {
                QSettings s(ini, QSettings::IniFormat);
                s.setValue(QStringLiteral("update/ver"), c.ver);
                s.setValue(QStringLiteral("update/verTime"), c.verTime);
                s.setValue(QStringLiteral("update/webUrls"), c.webUrls.join(QLatin1Char(',')));
                s.setValue(QStringLiteral("update/checkedAt"),
                           QDateTime::currentDateTime().toString(Qt::ISODate));
            }
        }
        emit ConfigReady(true, c, QString());
    });
}

// ---------------------------------------------------------------------------
// 更新包：只负责"下载到本地"，不做任何安装/覆盖当前版本的动作。
// ---------------------------------------------------------------------------

QString UpdateChecker::DownloadPageUrl()
{
    const QString v = EnvOrIni("JM_UPDATE_PAGE_URL", "update/pageUrl");
    return v.isEmpty() ? QString::fromLatin1(kDownloadPage) : v;
}

QString UpdateChecker::PackageUrl()
{
    // 更新服务不下发安装包地址：只有显式配置过才允许在应用内下载。
    return EnvOrIni("JM_UPDATE_PACKAGE_URL", "update/packageUrl");
}

QString UpdateChecker::PackageSha256()
{
    return EnvOrIni("JM_UPDATE_PACKAGE_SHA256", "update/packageSha256");
}

QString UpdateChecker::UpdateDir()
{
    const QString data = AppPaths::DataDir();
    if (!data.isEmpty())
        return QDir(data).filePath(QStringLiteral("updates"));
    // 数据目录不可用（极少见）时退到临时目录：宁可落在临时目录，也不要写进
    // 每次安装都会变的 appdir。
    return QDir(QDir::tempPath()).filePath(QStringLiteral("jmcomic-updates"));
}

QString UpdateChecker::FileNameFromUrl(const QString &url)
{
    QString name = QUrl(url).path();
    const int slash = name.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0)
        name = name.mid(slash + 1);
    name = QFileInfo(name).fileName();
    // 只保留安全字符：URL 里的 ../、空格、盘符都不能进文件名。
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]"));
    name.remove(unsafe);
    while (name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    if (name.size() > 120)
        name = name.right(120);
    return name.isEmpty() ? QStringLiteral("update-package.bin") : name;
}

UpdateChecker::PackageInfo UpdateChecker::Package()
{
    PackageInfo p;
    p.url = PackageUrl();
    p.sha256 = PackageSha256();
    p.dir = UpdateDir();
    p.fileName = FileNameFromUrl(p.url);
    p.path = p.dir.isEmpty() ? QString() : QDir(p.dir).filePath(p.fileName);
    p.exists = !p.path.isEmpty() && QFileInfo::exists(p.path);
    return p;
}

bool UpdateChecker::DownloadPackage(const QString &url, const QString &destPath,
                                    const QString &sha256,
                                    const std::function<void(qint64, qint64)> &progress,
                                    const std::function<bool()> &cancel, QString *err,
                                    bool *cancelled)
{
    auto setErr = [err](const QString &m) {
        if (err)
            *err = m;
    };
    if (cancelled)
        *cancelled = false;

    const QUrl u(url);
    if (url.isEmpty() || !u.isValid() || u.scheme().isEmpty()) {
        setErr(QStringLiteral("更新包地址非法：%1").arg(url));
        return false;
    }
    // 仅允许 http/https：file:// 等本地协议不能被当作"更新包"下载，
    // 也避免 Windows 盘符路径被 QUrl 当作 scheme 后继续走网络层。
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        setErr(QStringLiteral("更新包地址非法（仅支持 http/https）：%1").arg(url));
        return false;
    }
    if (destPath.isEmpty()) {
        setErr(QStringLiteral("落盘路径为空"));
        return false;
    }

    // 服务端必须下发 sha256：没有摘要就无法验证安装包完整性，不能静默放行。
    const QString expectedSha = sha256.trimmed();
    if (expectedSha.isEmpty()) {
        setErr(QStringLiteral("服务端未下发更新包 sha256，无法验证，已拒绝下载"));
        return false;
    }
    const QRegularExpression shaRe(QStringLiteral("^[0-9a-fA-F]{64}$"));
    if (!shaRe.match(expectedSha).hasMatch()) {
        setErr(QStringLiteral("服务端下发的 sha256 格式非法"));
        return false;
    }

    const QString dirPath = QFileInfo(destPath).absolutePath();
    if (!QDir().mkpath(dirPath)) {
        setErr(QStringLiteral("无法创建目录：%1").arg(dirPath));
        return false;
    }
    const QString partPath = destPath + QStringLiteral(".part");
    const int idleTimeoutMs = DownloadIdleTimeoutMs();
    const qint64 maxPackageBytes = DownloadMaxPackageBytes();

    QNetworkAccessManager nam;
    QNetworkRequest req{u};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("JMComic-qt/update"));
    QNetworkReply *reply = nam.get(req);

    QFile part(partPath);
    if (!part.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        reply->abort();
        reply->deleteLater();
        setErr(QStringLiteral("无法写入临时文件：%1").arg(partPath));
        return false;
    }

    QCryptographicHash sha(QCryptographicHash::Sha256);
    qint64 total = 0;
    qint64 received = 0;
    qint64 lastEmit = 0;
    bool aborted = false;
    QString errStr;
    QEventLoop loop;

    auto fail = [&](const QString &m) {
        if (aborted)
            return;
        aborted = true;
        errStr = m;
        reply->abort();
    };

    // 静默超时：每收到一块就重置，避免大文件被固定超时误杀。
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] {
        fail(QStringLiteral("下载超时（%1 秒无数据）").arg(idleTimeoutMs / 1000.0));
        loop.quit();
    });
    guard.start(idleTimeoutMs);

    QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64, qint64 t) {
        if (t <= 0)
            return;
        total = t;
        if (total > maxPackageBytes) {
            fail(QStringLiteral("更新包大小 %1 MiB 超过上限 %2 MiB，已中止")
                     .arg(total / (1024 * 1024))
                     .arg(maxPackageBytes / (1024 * 1024)));
            loop.quit();
        }
    });
    // 连接卡住时 readyRead 不会来，光靠它取消不了：单独轮询取消标记。
    QTimer cancelPoll;
    cancelPoll.setInterval(200);
    QObject::connect(&cancelPoll, &QTimer::timeout, &loop, [&] {
        if (aborted || !cancel || !cancel())
            return;
        aborted = true;
        errStr = QStringLiteral("已取消");
        reply->abort();
        loop.quit();
    });
    cancelPoll.start();
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (aborted)
            return;
        if (cancel && cancel()) {
            aborted = true;
            errStr = QStringLiteral("已取消");
            reply->abort();
            return;
        }
        const QByteArray chunk = reply->readAll();
        if (chunk.isEmpty())
            return;
        guard.start(idleTimeoutMs);
        const qint64 chunkSize = chunk.size();
        if (chunkSize > maxPackageBytes - received) {
            fail(QStringLiteral("更新包超过大小上限（%1 MiB），已中止")
                     .arg(maxPackageBytes / (1024 * 1024)));
            loop.quit();
            return;
        }
        sha.addData(chunk);
        if (part.write(chunk) != chunkSize) {
            fail(QStringLiteral("写入磁盘失败（空间不足？）"));
            return;
        }
        received += chunkSize;
        if (progress && received - lastEmit >= kProgressStep) {
            lastEmit = received;
            progress(received, total);
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    loop.exec();
    guard.stop();
    cancelPoll.stop();

    if (!aborted) {
        // finished 之后 reply 里还可能残留最后一块，只靠 readyRead 会少算 sha。
        const QByteArray tail = reply->readAll();
        if (!tail.isEmpty()) {
            const qint64 tailSize = tail.size();
            if (tailSize > maxPackageBytes - received) {
                fail(QStringLiteral("更新包超过大小上限（%1 MiB），已中止")
                         .arg(maxPackageBytes / (1024 * 1024)));
            } else if (part.write(tail) != tailSize) {
                fail(QStringLiteral("写入磁盘失败（空间不足？）"));
            } else {
                sha.addData(tail);
                received += tailSize;
            }
        }
    }
    part.close();

    const QNetworkReply::NetworkError netErr = reply->error();
    const QString netErrStr = reply->errorString();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString contentType =
        reply->header(QNetworkRequest::ContentTypeHeader).toString().trimmed();
    const qint64 contentLength =
        reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    reply->deleteLater();

    if (aborted) {
        QFile::remove(partPath);
        const bool isCancel = (errStr == QStringLiteral("已取消"));
        if (cancelled)
            *cancelled = isCancel;
        setErr(errStr.isEmpty() ? QStringLiteral("下载中止") : errStr);
        return false;
    }
    if (netErr != QNetworkReply::NoError) {
        QFile::remove(partPath);
        setErr(QStringLiteral("下载失败：%1").arg(netErrStr));
        return false;
    }
    // 必须拿到明确的 2xx：status==0 表示没有有效的 HTTP 状态，不能当作成功放行。
    if (status < 200 || status >= 300) {
        QFile::remove(partPath);
        setErr(status == 0 ? QStringLiteral("服务器没有返回有效的 HTTP 状态，已拒绝下载")
                           : QStringLiteral("服务器返回 HTTP %1").arg(status));
        return false;
    }
    // Content-Length 也是服务端下发的大小；超限或与落盘不一致都不能放行。
    if (contentLength > maxPackageBytes) {
        QFile::remove(partPath);
        setErr(QStringLiteral("更新包大小 %1 MiB 超过上限 %2 MiB，已拒绝")
                   .arg(contentLength / (1024 * 1024))
                   .arg(maxPackageBytes / (1024 * 1024)));
        return false;
    }
    // 服务端把错误页当 200 返回时，别把它当安装包存下来。
    if (contentType.startsWith(QLatin1String("text/html"), Qt::CaseInsensitive)) {
        QFile::remove(partPath);
        setErr(QStringLiteral("服务器返回的不是安装包（Content-Type: %1）").arg(contentType));
        return false;
    }
    if (received <= 0) {
        QFile::remove(partPath);
        setErr(QStringLiteral("下载内容为空"));
        return false;
    }

    // 实际落盘大小必须与收到的字节数一致；服务端给了 Content-Length 时还要与它一致。
    const qint64 onDisk = QFileInfo(partPath).size();
    if (onDisk != received) {
        QFile::remove(partPath);
        setErr(QStringLiteral("落盘大小校验失败（收到 %1 字节，文件 %2 字节）")
                   .arg(received).arg(onDisk));
        return false;
    }
    // progress 的 total 优先（已随数据流上报）；否则回退到 Content-Length。
    const qint64 announcedSize = total > 0 ? total : contentLength;
    if (announcedSize > 0 && onDisk != announcedSize) {
        QFile::remove(partPath);
        setErr(QStringLiteral("下载大小与服务端下发不一致（期望 %1 字节，实际 %2 字节）")
                   .arg(announcedSize).arg(onDisk));
        return false;
    }

    // 上面的早期检查已保证 expectedSha 是合法的 64 位十六进制摘要。
    const QString got = QString::fromLatin1(sha.result().toHex());
    if (got.compare(expectedSha, Qt::CaseInsensitive) != 0) {
        QFile::remove(partPath);
        setErr(QStringLiteral("sha256 校验失败（期望 %1，实际 %2）").arg(expectedSha, got));
        return false;
    }

    // 原子改名：已存在先删（实现"重新下载覆盖旧包"）。
    if (QFileInfo::exists(destPath) && !QFile::remove(destPath)) {
        QFile::remove(partPath);
        setErr(QStringLiteral("无法覆盖已有文件：%1").arg(destPath));
        return false;
    }
    if (!QFile::rename(partPath, destPath)) {
        QFile::remove(partPath);
        setErr(QStringLiteral("落盘失败：%1").arg(destPath));
        return false;
    }
    if (progress)
        progress(received, total > 0 ? total : received);
    return true;
}
