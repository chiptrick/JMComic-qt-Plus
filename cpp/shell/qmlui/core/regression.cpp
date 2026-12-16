#include "regression.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <functional>

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNetworkProxy>
#include <QPainter>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <QWheelEvent>

#include <QQmlEngine>
#include <QQmlError>

#include "app_paths.h"
#include "appcontext.h"
#include "download_manager.h"
#include "jm_api.h"
#include "models.h"
#include "proxy_config.h"
#include "session.h"
#include "theme.h"
#include "vm_accountops.h"
#include "vm_comicactions.h"
#include "vm_detail.h"
#include "vm_downloads.h"
#include "vm_library.h"
#include "vm_proxy.h"

namespace {

// 看门狗：套件越加越多（详情页 / 下拉弹层 / 登录请求 / 超分 / 下载 / 批量任务），
// 离线请求每次要等 4s 左右才失败，整轮门禁已远超 90s。这里放宽到 600s（10 分钟），
// 仍能抓住"卡在某一步"的真死锁；外部 runner（regress_matrix.ps1）另设 900s 超时兜底。
constexpr int kWatchdogMs = 600000;
constexpr const char *kIsolatedName = "jmcomic-qml-regress";
// 本机死端口：域名指向它，任何请求都只会在本机被拒绝，不会产生真实外网流量。
constexpr const char *kDeadHost = "127.0.0.1:1";

}  // namespace

// C-01：出站计数埋点分布在 doh_client.cpp 与 proxy_config.cpp。共享头文件
// （doh_client.h / proxy_config.h）不在本次整改可改范围内，这里按同一命名空间 +
// 签名做前向声明，链接期由 qmlui 目标已编入的两个实现单元提供：
//   DohHttpOutbound    实际发起的 DoH/ECH HTTP 请求次数
//   DohDnsOutbound     实际发起的 QHostInfo 系统 DNS 兜底次数
//   DohEchTriggered    FetchEchConfig 真正进入拉取流程的次数（诊断）
//   DohBlockedCalls    离线模式下被短路的 DoH/ECH 入口调用次数（诊断）
//   ProxyOfflineRewrites  离线模式下被强制改写到死端口的代理查询次数（诊断）
//   ProxyOutboundReturns  离线模式下代理工厂对外返回非死端口代理的次数（必须为 0）
namespace JmRegressNet {
int DohHttpOutbound();
int DohDnsOutbound();
int DohEchTriggered();
int DohBlockedCalls();
int ProxyOfflineRewrites();
int ProxyOutboundReturns();
}  // namespace JmRegressNet

namespace {

// 隔离根目录。不能直接用 QDir::tempPath()：本机实测该进程写不了 %TEMP%
// （Qt 的 AppData 落在 LocalLow，进程完整性级别低于 Temp 目录），
// 写不进去会让 AppPaths::ConfigDir() 悄悄退回真实配置目录——回归就会污染用户的
// ui.ini / session.ini。应用自己的数据目录一定可写，隔离目录挂在它下面。
QString IsolatedRoot()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty())
        base = QDir::tempPath();
    return QDir(base).filePath(QString::fromLatin1(kIsolatedName));
}

void AppendU16(QByteArray &out, int value)
{
    out.append(char(value & 0xFF));
    out.append(char((value >> 8) & 0xFF));
}

// 门禁窗口：事件注入与 GIF 夹具都只针对当前可见的 QQuickWindow。
QQuickWindow *GateWindow()
{
    const QList<QWindow *> wins = QGuiApplication::topLevelWindows();
    for (QWindow *w : wins) {
        if (auto *qw = qobject_cast<QQuickWindow *>(w); qw && qw->isVisible())
            return qw;
    }
    return nullptr;
}

}  // namespace

Regression &Regression::I()
{
    static Regression r;
    return r;
}

void Regression::Out(const QString &line)
{
    QTextStream out(stdout);
    out << line << Qt::endl;
#ifdef Q_OS_ANDROID
    // Android 上 stdout 不进 logcat；同时写外部文件，避免 SETQ 调整日志等级后
    // qInfo 被过滤导致 WSA/设备门禁看不到汇总。
    qWarning("regress: %s", qPrintable(line));
    QDir().mkpath(QStringLiteral("/sdcard/Android/data/org.jmcomic.ui/files"));
    QFile f(QStringLiteral("/sdcard/Android/data/org.jmcomic.ui/files/regress-result.log"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        f.write(line.toUtf8());
        f.write("\n");
    }
#endif
}

void Regression::UseIsolatedConfig()
{
    const QString dir = IsolatedRoot();
    // 上一轮残留会让"读回"断言读到旧值：清干净再重建。
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    // C-01：进程内离线硬开关。必须早于 ProxyConfig::Load / AppContext::Init：
    // proxy_config.cpp 据此跳过 DoH 预热、固定返回死端口 Socks5 代理，
    // doh_client.cpp 据此短路全部 DoH/ECH/系统 DNS 出站。
    qputenv("JM_REGRESS_OFFLINE", "1");
    qputenv("JM_UI_CONFIG", QDir::toNativeSeparators(dir).toUtf8());
    // 数据目录也必须隔离：DataDir 不读 JM_UI_CONFIG，默认会落到真实
    // AppLocalDataLocation，历史记录/下载队列/页缓存会污染用户数据。
    const QString dataDir = QDir(dir).filePath(QStringLiteral("data"));
    QDir().mkpath(dataDir);
    qputenv("JM_DATA_DIR", QDir::toNativeSeparators(dataDir).toUtf8());
    // 缓存根目录有环境变量优先级（JM_CACHE_DIR）：不摘掉的话"改了能读回"
    // 会读到环境变量而不是我们写进 ui.ini 的值，断言就成了环境相关的假失败。
    qunsetenv("JM_CACHE_DIR");
    // C-01 双保险之一：隔离 ui.ini 显式关闭 ECH / HTTP3。ProxyConfig::Load 读的是
    // 新键 proxy/enableEch 与 proxy/http3On（缺省 true，见 proxy_config.cpp），
    // 所以必须写新键而不是旧键。
    // 说明：proxy/dohOn 不在这里预置 false —— 回归套件 PXT-01 断言产品默认
    // 「DoH 默认开启」（Proxy.dohEnabled === true），而 qml 不在本次可改范围；
    // DoH 改由 JM_REGRESS_OFFLINE 在 Load / SyncDohClient / ResolveRoute / DohClient
    // 四层硬拦截，效果等价（不预热、不解析、不发任何 DoH 请求）。
    {
        QSettings ini(QDir(dir).filePath(QStringLiteral("ui.ini")), QSettings::IniFormat);
        ini.setValue(QStringLiteral("proxy/enableEch"), false);
        ini.setValue(QStringLiteral("proxy/http3On"), false);
        ini.sync();
    }
}

void Regression::Attach(QQmlEngine *engine)
{
    engine_ = engine;
    if (engine_) {
        connect(engine_, &QQmlEngine::warnings, this, [this](const QList<QQmlError> &list) {
            for (const QQmlError &e : list)
                warnings_ << e.toString();
        });
    }
    if (JmApi *api = AppContext::I().api()) {
        connect(api, &JmApi::Log, this, [this](const QString &line) { apiLogs_ << line; });
    }
    // ProxyVm::toast 的真实发射计数（节点测速取消/完成用例）。不依赖 QML Connections：
    // 名为 Proxy 的 C++ 单例在 QML 表达式里会被 JS 全局 Proxy 构造函数遮蔽。
    connect(&ProxyVm::I(), &ProxyVm::toast, this,
            [this](const QString &text, const QString &tone) {
                ++proxyToasts_;
                toastLog_ << QStringLiteral("proxy|%1|%2").arg(tone, text);
            });
    // D-09：产品 ViewModel 的真实 toast 信号记录（文案 + tone），供页面级用例断言
    // 「失败/回滚/操作被拒/批量移除」等提示是否真的发出来。只读观测，不改变行为。
    auto recordToast = [this](const QString &source) {
        return [this, source](const QString &text, const QString &tone) {
            toastLog_ << QStringLiteral("%1|%2|%3").arg(source, tone, text);
        };
    };
    connect(&ComicActions::I(), &ComicActions::toast, this, recordToast(QStringLiteral("comicActions")));
    connect(&DownloadsVm::I(), &DownloadsVm::toast, this, recordToast(QStringLiteral("downloads")));
    connect(&LibraryVm::I(), &LibraryVm::toast, this, recordToast(QStringLiteral("library")));
    connect(&DetailVm::I(), &DetailVm::toast, this, recordToast(QStringLiteral("detail")));
    connect(&AccountOpsVm::I(), &AccountOpsVm::toast, this, recordToast(QStringLiteral("accountOps")));

    watchdog_.setSingleShot(true);
    watchdog_.setInterval(kWatchdogMs);
    connect(&watchdog_, &QTimer::timeout, this, [this] {
        check(false, QStringLiteral("回归看门狗"),
              QStringLiteral("%1s 内跑完").arg(kWatchdogMs / 1000),
              QStringLiteral("超时未跑完（卡在某个步骤）"));
        finish();
    });
    watchdog_.start();

    note(QStringLiteral("QML 页面层离线回归（--regress）：断言在进程内完成，不发起真实网络请求"));
    note(QStringLiteral("隔离配置目录：%1").arg(AppPaths::ConfigDir()));
    note(QStringLiteral("隔离数据目录：%1").arg(AppPaths::DataDir()));
#ifdef Q_OS_ANDROID
    QFile::remove(QStringLiteral("/sdcard/Android/data/org.jmcomic.ui/files/regress-result.log"));
#endif
}

void Regression::blockNetwork()
{
    if (JmApi *api = AppContext::I().api()) {
        api->SetDomains({QString::fromLatin1(kDeadHost)});
        api->SetImageDomains({QString::fromLatin1(kDeadHost)});
        api->SetNodeOverride(QString(), false);
        api->SetProxyRoute(QString(), QString());
    }
    // 门禁要的是"立刻失败"：H3 探测在死端口上要等 UDP 超时（单次约 4s），会把后续
    // 请求堵在队列里，请求侧断言的时序变得不可预测。回归模式直接关掉 HTTP/3
    // （离线模式下 SetHttp3Enabled 恒为 false），走 QNAM → 死端口 Socks5 代理，被拒是瞬时的。
    ProxyConfig::SetHttp3Enabled(false);
    // 兜底：QNAM 直连的请求（封面等）也一律走死端口。
    // 注意：AppContext::Init 安装的进程级 JmProxyFactory 会覆盖这里的应用级代理；
    // 离线回归模式下工厂本身固定返回 127.0.0.1:1 的 Socks5（见 proxy_config.cpp），
    // 两者结论一致，mode=None 的 NoProxy 分支也不会再把它绕过。
    QNetworkProxy dead(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), 1);
    QNetworkProxy::setApplicationProxy(dead);
}

int Regression::outboundAttempts() const
{
    // C-01：真实外网/DNS 触达 = DoH/ECH HTTP + 系统 DNS 兜底 + 对外代理返回。
    // 本机死端口 Socks5（127.0.0.1:1）的 QNAM 连接不计入。
    return JmRegressNet::DohHttpOutbound() + JmRegressNet::DohDnsOutbound()
           + JmRegressNet::ProxyOutboundReturns();
}

bool Regression::regressOffline() const
{
    return qEnvironmentVariableIntValue("JM_REGRESS_OFFLINE") > 0;
}

QString Regression::apiDomain() const
{
    JmApi *api = AppContext::I().api();
    return api ? api->Domain() : QString();
}

QString Regression::configDir() const
{
    return AppPaths::ConfigDir();
}

bool Regression::motionDisabledByCli() const
{
    return Theme::I().motionForcedOff();
}

bool Regression::configIsIsolated() const
{
    const QString real = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString want = QDir(IsolatedRoot()).absolutePath();
    return !real.isEmpty() && real == want;
}

QString Regression::dataDir() const
{
    return AppPaths::DataDir();
}

bool Regression::dataIsIsolated() const
{
    const QString real = QDir(AppPaths::DataDir()).absolutePath();
    const QString want = QDir(QDir(IsolatedRoot()).filePath(QStringLiteral("data"))).absolutePath();
    return !real.isEmpty() && real == want;
}

void Regression::fakeSession(const QString &avs, const QString &name)
{
    if (JmApi *api = AppContext::I().api()) {
        api->RestoreSession(avs.toLatin1(), name);
        api->SetUid(12345);
    }
    UserSession::Ref().loggedIn = true;
    UserSession::Ref().name = name;
}

bool Regression::prepareExpiredSessionForTest(const QString &avs, const QString &name)
{
    // 保留本地偏好（屏蔽词 / 分流展示名），其余账号字段清空，模拟磁盘上的
    // 「上次被 401 标记失效但凭证仍保留」的冷启动前状态。
    UserState keep;
    {
        const UserState cur = UserSession::Ref();
        keep.proxy = cur.proxy;
        keep.proxyImg = cur.proxyImg;
        keep.hideWordList = cur.hideWordList;
    }
    UserSession::Ref() = keep;
    if (JmApi *api = AppContext::I().api())
        api->ClearSession();

    // 走真实落盘：先写一份已登录 session.ini，再 MarkExpired（等价服务端 401
    // 收口：loggedIn=false + expiredReason/expiredAt，AVS/uid 保留）。
    UserState &u = UserSession::Ref();
    u.loggedIn = true;
    u.name = name;
    u.avs = avs;
    u.uid = 12345;
    u.title = QStringLiteral("已登录");
    SessionStore::Save();
    SessionStore::MarkExpired(QStringLiteral("测试：上次会话已失效"));

    // 模拟重启：清空内存后从 session.ini 读回，再按 AppContext::RestoreSession
    // 的规则恢复 JmApi 的 Cookie / uid（探测请求由用例自己投递真实响应驱动）。
    UserSession::Ref() = keep;
    SessionStore::Load();
    const UserState loaded = UserSession::User();
    if (JmApi *api = AppContext::I().api()) {
        if (!loaded.avs.isEmpty())
            api->RestoreSession(loaded.avs.toLatin1(), loaded.name);
        api->SetUid(loaded.uid);
    }
    return loaded.avs == avs && !loaded.loggedIn && !loaded.expiredReason.isEmpty();
}

void Regression::deliverFavoriteResponseForTest(int httpStatus, const QString &body,
                                                const QString &ts)
{
    if (JmApi *api = AppContext::I().api())
        api->DeliverFavoriteResponseForTest(httpStatus, body.toUtf8(), ts);
}

bool Regression::deliverAlbumPayloadForTest(bool ok, const QString &albumId,
                                            const QString &plainJson, const QString &err)
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return false;
    // 走真实解析（ParseAlbumPayload）→ 真实信号（JmApi::AlbumReady）→ DetailVm::Wire
    // 的 lambda → HandleAlbumReady；不是测试专用 setter。
    JmAlbum album = JmApi::ParseAlbumPayload(plainJson.toUtf8(), albumId, api->ImageDomain());
    if (!ok)
        album.id = albumId;
    // 标记为测试注入窗口：DetailVm 在 suppressNetwork_ 模式下仍放行这次同步信号。
    DetailVm::I().BeginTestAlbumReady();
    api->AlbumReady(ok, album, err);
    DetailVm::I().EndTestAlbumReady();
    return true;
}

QString Regression::sessionValue(const QString &key) const
{
    const QString path = SessionStore::Path();
    if (path.isEmpty() || !QFileInfo::exists(path))
        return QString();
    QSettings s(path, QSettings::IniFormat);
    return s.value(key).toString();
}

bool Regression::sessionHasKey(const QString &key) const
{
    const QString path = SessionStore::Path();
    if (path.isEmpty() || !QFileInfo::exists(path))
        return false;
    QSettings s(path, QSettings::IniFormat);
    return s.contains(key);
}

QString Regression::apiAvs() const
{
    JmApi *api = AppContext::I().api();
    return api ? QString::fromLatin1(api->Avs()) : QString();
}

bool Regression::apiLoggedIn() const
{
    JmApi *api = AppContext::I().api();
    return api && api->LoggedIn();
}

bool Regression::writeFile(const QString &path, const QString &text) const
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(text.toUtf8()) == text.toUtf8().size();
}

bool Regression::fileExists(const QString &path) const
{
    return !path.isEmpty() && QFileInfo::exists(path);
}

void Regression::expireSession(const QString &message)
{
    if (JmApi *api = AppContext::I().api())
        api->SessionExpired(message);
}

void Regression::deliverFavoriteAddResultForTest(bool ok, const QString &albumId,
                                                 const QString &err)
{
    // 走真实 JmApi::FavoriteAddReady 信号：ComicActions 的 Wire 照常处理
    // 「成功刷新列表 / 失败弹 danger toast」，不是测试自建回调。
    if (JmApi *api = AppContext::I().api())
        api->FavoriteAddReady(ok, albumId, err);
}

void Regression::deliverSearchReadyForTest(bool ok, int total, int page, int token,
                                           int itemCount, const QString &err)
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;
    QVector<JmComicItem> items;
    if (ok) {
        const int n = qMax(0, itemCount);
        for (int i = 0; i < n; ++i) {
            JmComicItem it;
            it.id = QStringLiteral("srch-%1").arg(i + 1);
            it.name = QStringLiteral("搜索结果 %1").arg(i + 1);
            it.author = QStringLiteral("搜索作者");
            it.category = QStringLiteral("漫画");
            items.append(it);
        }
    }
    api->SearchReady(ok, items, total, page, err, token);
}

QStringList Regression::takeToastLog()
{
    const QStringList out = toastLog_;
    toastLog_.clear();
    return out;
}

void Regression::deliverBuyResultForTest(bool ok, const QString &message, const QString &err)
{
    if (JmApi *api = AppContext::I().api())
        api->BuyReady(ok, message, err);
}

void Regression::deliverFavoriteFolderOpResultForTest(bool ok, const QString &message,
                                                      const QString &err)
{
    if (JmApi *api = AppContext::I().api())
        api->FavoriteFolderOpReady(ok, message, err);
}

void Regression::deliverChapterFailedForTest(const QString &chapterId, const QString &err)
{
    JmApi *api = AppContext::I().api();
    DownloadManager *dm = AppContext::I().downloads();
    if (!api)
        return;
    JmChapterDetail failed;
    failed.id = chapterId;
    if (dm)
        dm->BeginTestChapterReady();
    api->ChapterReady(false, failed, err);
    if (dm)
        dm->EndTestChapterReady();
}

void Regression::suppressNetworkChapterForTest(bool on)
{
    if (DownloadManager *dm = AppContext::I().downloads())
        dm->SetSuppressNetworkChapterForTest(on);
}

int Regression::seedReaderImages(const QString &dir, int count)
{
    // E-04：夹具完全自生成（不读 docs/testdata，也不依赖仓库文件张数）。
    // 每张图尺寸一致、颜色与内部色块按序号确定性变化，足以被阅读器解码显示。
    if (dir.isEmpty() || count < 0)
        return -1;
    if (!QDir().mkpath(dir))
        return -1;
    int written = 0;
    const int w = 400;
    const int h = 532;
    for (int i = 0; i < count; ++i) {
        QImage img(w, h, QImage::Format_RGB32);
        const QColor base = QColor::fromHsv((i * 73 + 20) % 360, 170, 205);
        img.fill(base);
        QPainter p(&img);
        p.fillRect(w / 6, h / 6, w * 2 / 3, h * 2 / 3, base.darker(135));
        p.fillRect(w / 3, h / 3, w / 3, h / 3, base.lighter(125));
        p.end();
        const QString path = QDir(dir).filePath(
            QStringLiteral("%1.jpg").arg(i + 1, 3, 10, QLatin1Char('0')));
        QFile::remove(path);
        if (img.save(path, "JPG", 92))
            ++written;
    }
    return written;
}

// ---------------------------------------------------------------------------
// GIF 夹具：Qt 的图像插件只读 GIF、不能写，所以自己拼一个最小但合规的 GIF89a。
//
// LZW 用「每个像素前先发一个 clear 码」的写法：clear 之后码表不会增长，码长始终
// 停在 minCodeSize+1，编码端与解码端的码表演化完全一致（解码器在 clear 后只读到
// 一个码就再次被 clear，永远不会新增词条）。体积是每像素 6 bit，对测试夹具足够小。
bool Regression::writeGif(const QString &path, int frames, int w, int h, int delayCs,
                          int truncateTo) const
{
    if (path.isEmpty() || w <= 0 || h <= 0 || frames < 0)
        return false;
    w = qMin(w, 64);
    h = qMin(h, 64);

    QByteArray out;
    out.append("GIF89a", 6);
    AppendU16(out, w);
    AppendU16(out, h);
    out.append(char(0xF0));   // 全局调色板，2 项
    out.append(char(0));      // 背景色索引
    out.append(char(0));      // 像素宽高比
    out.append(char(255));    // 0 = 红
    out.append(char(0));
    out.append(char(0));
    out.append(char(0));      // 1 = 蓝
    out.append(char(0));
    out.append(char(255));
    // NETSCAPE2.0 无限循环
    out.append(char(0x21));
    out.append(char(0xFF));
    out.append(char(11));
    out.append("NETSCAPE2.0", 11);
    out.append(char(3));
    out.append(char(1));
    AppendU16(out, 0);
    out.append(char(0));

    const int minCodeSize = 2;
    const int clearCode = 1 << minCodeSize;
    const int endCode = clearCode + 1;
    const int codeSize = minCodeSize + 1;

    for (int f = 0; f < frames; ++f) {
        // 图形控制扩展：帧间隔 + 处置方式 0（不叠加）
        out.append(char(0x21));
        out.append(char(0xF9));
        out.append(char(4));
        out.append(char(0x00));
        AppendU16(out, delayCs);
        out.append(char(0));
        out.append(char(0));
        // 图像描述符：整幅、无局部调色板、非隔行
        out.append(char(0x2C));
        AppendU16(out, 0);
        AppendU16(out, 0);
        AppendU16(out, w);
        AppendU16(out, h);
        out.append(char(0x00));

        out.append(char(minCodeSize));
        QByteArray data;
        quint32 acc = 0;
        int bits = 0;
        const auto put = [&](int code) {
            acc |= quint32(code) << bits;
            bits += codeSize;
            while (bits >= 8) {
                data.append(char(acc & 0xFF));
                acc >>= 8;
                bits -= 8;
            }
        };
        const int pixel = f % 2;   // 逐帧换色
        const int count = w * h;
        for (int i = 0; i < count; ++i) {
            put(clearCode);
            put(pixel);
        }
        put(endCode);
        if (bits > 0)
            data.append(char(acc & 0xFF));

        int pos = 0;
        while (pos < data.size()) {
            const int n = qMin(255, data.size() - pos);
            out.append(char(n));
            out.append(data.constData() + pos, n);
            pos += n;
        }
        out.append(char(0));   // 块结束符
    }
    out.append(char(0x3B));    // 文件结束符

    if (truncateTo > 0 && truncateTo < out.size())
        out.truncate(truncateTo);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return file.write(out) == out.size();
}

bool Regression::sendKey(int key, const QString &text) const
{
    QQuickWindow *win = GateWindow();
    if (!win)
        return false;
    const auto k = Qt::Key(key);
    QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier, text);
    QCoreApplication::sendEvent(win, &press);
    QKeyEvent release(QEvent::KeyRelease, k, Qt::NoModifier, text);
    QCoreApplication::sendEvent(win, &release);
    return true;
}

bool Regression::sendWheel(QQuickItem *item, int angleDeltaY) const
{
    if (!item || !item->window())
        return false;
    QQuickWindow *win = item->window();
    const QPointF pos =
        item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0));
    QWheelEvent ev(pos, win->mapToGlobal(pos), QPoint(0, 0), QPoint(0, angleDeltaY),
                   Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(win, &ev);
    return true;
}

bool Regression::sendTap(QQuickItem *item, qreal fx, qreal fy) const
{
    if (!item || !item->window())
        return false;
    QQuickWindow *win = item->window();
    const QPointF pos = item->mapToScene(QPointF(item->width() * fx, item->height() * fy));
    const QPointF global = win->mapToGlobal(pos);
    QMouseEvent press(QEvent::MouseButtonPress, pos, global, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, pos, global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    // 合成事件默认时间戳是 0，TapHandler 的双击判定靠时间差：一直为 0 会让点击计数
    // 永远不归零（实测：第二次双击再也判定不出来）。按真实时钟补上。
    const auto now = quint64(QDateTime::currentMSecsSinceEpoch());
    press.setTimestamp(now);
    release.setTimestamp(now);
    QCoreApplication::sendEvent(win, &press);
    QCoreApplication::sendEvent(win, &release);
    return true;
}

bool Regression::emitScaleSignal(QObject *target, qreal value) const
{
    if (!target)
        return false;
    // 直接触发信号（而不是构造触摸事件）：QML 侧的 onScaleChanged 绑定会照常执行，
    // 用它验证「handler 的处理函数确实接到了页面逻辑」，这条链路与真实手势无关。
    return QMetaObject::invokeMethod(target, "scaleChanged", Qt::DirectConnection,
                                     Q_ARG(qreal, value));
}

QString Regression::tempDir(const QString &name) const
{
    const QString dir = name.isEmpty() ? IsolatedRoot()
                                       : QDir(IsolatedRoot()).filePath(name);
    QDir().mkpath(dir);
    return QDir(dir).absolutePath();
}

void Regression::check(bool ok, const QString &name, const QString &expected,
                       const QString &actual)
{
    if (ok) {
        ++pass_;
        Out(QStringLiteral("  ok   %1").arg(name));
        return;
    }
    ++fail_;
    failed_ << name;
    Out(QStringLiteral("  FAIL %1").arg(name));
    Out(QStringLiteral("         期望: %1").arg(expected));
    Out(QStringLiteral("         实际: %1").arg(actual));
}

void Regression::skip(const QString &name, const QString &reason)
{
    ++skip_;
    Out(QStringLiteral("  SKIP %1  <%2>").arg(name, reason));
}

void Regression::note(const QString &text)
{
    Out(QStringLiteral("[i] %1").arg(text));
}

QString Regression::takeWarnings()
{
    if (warnings_.isEmpty())
        return QString();
    const QString joined = warnings_.join(QStringLiteral(" | "));
    warnings_.clear();
    return joined;
}

QString Regression::takeApiLogs()
{
    if (apiLogs_.isEmpty())
        return QString();
    const QString joined = apiLogs_.join(QStringLiteral(" | "));
    apiLogs_.clear();
    return joined;
}

bool Regression::apiIdle() const
{
    const JmApi *api = AppContext::I().api();
    return api && api->Idle();
}

QVariantList Regression::takeRequestQueueTrace()
{
    QVariantList out;
    if (JmApi *api = AppContext::I().api()) {
        const QStringList paths = api->TakeRequestQueueTrace();
        for (const QString &p : paths)
            out.append(p);
    }
    return out;
}

int Regression::takeProxyToastCount()
{
    const int n = proxyToasts_;
    proxyToasts_ = 0;
    return n;
}

void Regression::enqueueDownload(const QString &albumId, const QString &albumTitle,
                                 const QString &chapterId, const QString &chapterName)
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm)
        return;
    dm->EnqueueChapters(albumId, albumTitle, {chapterId}, {chapterName}, QString());
}

int Regression::downloadState(const QString &key) const
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm || dm->IndexOf(key) < 0)
        return -1;
    return int(dm->Task(key).state);
}

QString Regression::downloadDir(const QString &key) const
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm || dm->IndexOf(key) < 0)
        return QString();
    return dm->Task(key).dir;
}

QString Regression::iniValue(const QString &key) const
{
    const QString path = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (path.isEmpty())
        return QString();
    QSettings s(path, QSettings::IniFormat);
    return s.value(key).toString();
}

void Regression::finish()
{
    if (finished_)
        return;
    finished_ = true;
    watchdog_.stop();

    // A-04：SKIP 不能冒充通过。有效断言数为 0（全 SKIP / 一条断言都没跑）时必须
    // 记一条 FAIL「0 断言」并以非 0 退出。必须在下面追加收尾断言（残留 QML 警告、
    // 出站计数）之前判定，否则收尾自己产生的断言会掩盖"用例一条都没执行"的情况。
    if (pass_ + fail_ == 0) {
        check(false, QStringLiteral("0 断言（全 SKIP 不冒充通过）"),
              QStringLiteral("至少 1 条有效断言（SKIP 不计为通过）"),
              QStringLiteral("0 条（PASS 0 / FAIL 0 / SKIP %1）").arg(skip_));
    }

    // 残留的 QML 警告也算失败：页面"没崩"不等于"起来了"。
    const QString rest = takeWarnings();
    if (!rest.isEmpty())
        check(false, QStringLiteral("收尾：无残留 QML 错误"), QStringLiteral("无"), rest);

    // C-01：全程不触网的硬保证验收：DoH/ECH HTTP 请求、系统 DNS 兜底、离线模式下
    // 代理工厂对外返回非死端口代理的次数都必须为 0（0 次才通过；计数 > 0 记 FAIL）。
    const int dohHttp = JmRegressNet::DohHttpOutbound();
    const int dohDns = JmRegressNet::DohDnsOutbound();
    const int proxyOut = JmRegressNet::ProxyOutboundReturns();
    const int outbound = dohHttp + dohDns + proxyOut;
    note(QStringLiteral("回归网络拦截：outbound=%1（DoH/ECH HTTP=%2 · 系统DNS=%3 · 代理对外返回=%4；"
                        "死端口代理改写=%5 次 · 拦截 DoH/ECH 调用=%6 次 · ECH 拉取触发=%7 次）")
             .arg(outbound)
             .arg(dohHttp)
             .arg(dohDns)
             .arg(proxyOut)
             .arg(JmRegressNet::ProxyOfflineRewrites())
             .arg(JmRegressNet::DohBlockedCalls())
             .arg(JmRegressNet::DohEchTriggered()));
    check(outbound == 0, QStringLiteral("全程不触网：真实外网/DNS 触达为 0"),
          QStringLiteral("outbound=0"),
          QStringLiteral("outbound=%1（DoH/ECH HTTP=%2 · 系统DNS=%3 · 代理对外返回=%4）")
              .arg(outbound)
              .arg(dohHttp)
              .arg(dohDns)
              .arg(proxyOut));
    check(regressOffline(), QStringLiteral("离线硬开关已生效（JM_REGRESS_OFFLINE=1）"),
          QStringLiteral("regressOffline=true"),
          regressOffline() ? QStringLiteral("true") : QStringLiteral("false"));

    Out(QString());
    if (!failed_.isEmpty()) {
        Out(QStringLiteral("失败项（%1）：").arg(failed_.size()));
        for (const QString &f : failed_)
            Out(QStringLiteral("  - %1").arg(f));
    }
    if (skip_ > 0)
        Out(QStringLiteral("SKIP 是「未验证」，不是通过。"));

    Out(QStringLiteral("PASS %1 / FAIL %2 / SKIP %3").arg(pass_).arg(fail_).arg(skip_));
    {
        QTextStream out(stdout);
        out.flush();
    }

    // A-04：pass_ == 0（无论是否已补 FAIL）或 fail_ > 0 一律非 0 退出。
    QCoreApplication::exit((fail_ > 0 || pass_ == 0) ? 1 : 0);
}

// ---------------------------------------------------------------------------
// 越界检查：遍历页面项树，检查左 / 右 / 下三条边界。
//
// 对应的真实缺陷：在 Column/Row 上写 padding 的同时让子项用
// width: parent.width，子项会从左 padding 起排却仍占满全宽，整块卡片
// 冲出屏幕右侧（人工看截图才发现的，门禁当时没覆盖）。
//
// 跳过规则：
//   * ListView / GridView：自己排版并裁剪，整棵子树跳过；
//   * 横向 Flickable（含可双轴滚动）：横向滚动是本职，整棵子树跳过；
//   * 纵向滚动容器内：只跳过**下边界**检查——内容比页面高是正常的，
//     但左右越界仍然是缺陷。
QVariantMap Regression::boundsViolations(QQuickItem *root, int maxDepth) const
{
    QStringList leftOver, rightOver, bottomOver;
    if (!root)
        return {};

    std::function<void(QQuickItem *, int, bool)> walk =
        [&](QQuickItem *it, int depth, bool insideVerticalScroller) {
            if (!it || depth > maxDepth || !it->isVisible())
                return;

            const QByteArray cls = it->metaObject()->className();
            // 自己排版并裁剪的视图：位置检查整棵子树跳过，但委托宽度必须单独查。
            // 否则 fixed-width 卡片在窄屏下溢出永远抓不到（D6）。
            if (cls.startsWith("QQuickListView") || cls.startsWith("QQuickGridView")) {
                QObject *co = it->property("contentItem").value<QObject *>();
                if (auto *content = qobject_cast<QQuickItem *>(co)) {
                    for (QQuickItem *d : content->childItems()) {
                        if (!d || !d->isVisible() || d->width() <= 0)
                            continue;
                        if (d->width() > it->width() + 1.0) {
                            rightOver << QStringLiteral("%1[%2] delegate width=%3 > view=%4")
                                             .arg(QString::fromLatin1(d->metaObject()->className()),
                                                  d->objectName().isEmpty() ? QStringLiteral("-")
                                                                            : d->objectName())
                                             .arg(d->width(), 0, 'f', 1)
                                             .arg(it->width(), 0, 'f', 1);
                        }
                    }
                }
                return;
            }

            // 显式豁免（例如 Skeleton 的微光条会故意从左侧移入）
            if (it->property("regressIgnore").toBool())
                return;

            const bool isFlick = cls.startsWith("QQuickFlickable");
            // Flickable.AutoFlickDirection=0, Horizontal=1, Vertical=2, Both=3
            const int dir = isFlick ? it->property("flickableDirection").toInt() : 0;
            if (isFlick && (dir == 1 || dir == 3))
                return;   // 能横向滚动：内容越界是设计
            // Auto（0）在我们的页面里都是纵向滚动（contentWidth == width），
            // 内容比页面高是正常的；左右检查不受影响，仍然会查。
            const bool verticalScroll =
                insideVerticalScroller || (isFlick && (dir == 0 || dir == 2));

            const QPointF topLeft = it->mapToItem(root, QPointF(0, 0));
            const QPointF bottomRight =
                it->mapToItem(root, QPointF(it->width(), it->height()));

            const QString who = QStringLiteral("%1[%2]")
                                    .arg(QString::fromLatin1(cls),
                                         it->objectName().isEmpty() ? QStringLiteral("-")
                                                                    : it->objectName());

            if (it->width() > 0) {
                if (topLeft.x() < -1.0)
                    leftOver << QStringLiteral("%1 left=%2 < 0")
                                    .arg(who)
                                    .arg(topLeft.x(), 0, 'f', 1);
                if (bottomRight.x() > root->width() + 1.0)
                    rightOver << QStringLiteral("%1 right=%2 > page=%3")
                                     .arg(who)
                                     .arg(bottomRight.x(), 0, 'f', 1)
                                     .arg(root->width(), 0, 'f', 1);
            }
            if (it->height() > 0 && !verticalScroll
                && bottomRight.y() > root->height() + 1.0)
                bottomOver << QStringLiteral("%1 bottom=%2 > page=%3")
                                  .arg(who)
                                  .arg(bottomRight.y(), 0, 'f', 1)
                                  .arg(root->height(), 0, 'f', 1);

            const auto kids = it->childItems();
            for (QQuickItem *k : kids)
                walk(k, depth + 1, verticalScroll);
        };

    walk(root, 0, false);

    QVariantMap out;
    out.insert(QStringLiteral("left"), leftOver);
    out.insert(QStringLiteral("right"), rightOver);
    out.insert(QStringLiteral("bottom"), bottomOver);
    return out;
}
