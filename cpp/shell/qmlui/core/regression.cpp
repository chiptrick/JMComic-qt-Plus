#include "regression.h"

#include <QQuickItem>
#include <functional>

#include <QCoreApplication>
#include <QDir>
#include <QNetworkProxy>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>

#include <QQmlEngine>
#include <QQmlError>

#include "app_paths.h"
#include "appcontext.h"
#include "download_manager.h"
#include "jm_api.h"

namespace {

constexpr int kWatchdogMs = 90000;
constexpr const char *kIsolatedName = "jmcomic-qml-regress";
// 本机死端口：域名指向它，任何请求都只会在本机被拒绝，不会产生真实外网流量。
constexpr const char *kDeadHost = "127.0.0.1:1";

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
}

void Regression::UseIsolatedConfig()
{
    const QString dir = IsolatedRoot();
    // 上一轮残留会让"读回"断言读到旧值：清干净再重建。
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    qputenv("JM_UI_CONFIG", QDir::toNativeSeparators(dir).toUtf8());
    // 缓存根目录有环境变量优先级（JM_CACHE_DIR）：不摘掉的话"改了能读回"
    // 会读到环境变量而不是我们写进 ui.ini 的值，断言就成了环境相关的假失败。
    qunsetenv("JM_CACHE_DIR");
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
}

void Regression::blockNetwork()
{
    if (JmApi *api = AppContext::I().api()) {
        api->SetDomains({QString::fromLatin1(kDeadHost)});
        api->SetImageDomains({QString::fromLatin1(kDeadHost)});
        api->SetNodeOverride(QString(), false);
        api->SetProxyRoute(QString(), QString());
    }
    // 兜底：QNAM 直连的请求（封面等）也一律走死端口。
    QNetworkProxy dead(QNetworkProxy::Socks5Proxy, QStringLiteral("127.0.0.1"), 1);
    QNetworkProxy::setApplicationProxy(dead);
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

bool Regression::configIsIsolated() const
{
    const QString real = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString want = QDir(IsolatedRoot()).absolutePath();
    return !real.isEmpty() && real == want;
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

    // 残留的 QML 警告也算失败：页面"没崩"不等于"起来了"。
    const QString rest = takeWarnings();
    if (!rest.isEmpty())
        check(false, QStringLiteral("收尾：无残留 QML 错误"), QStringLiteral("无"), rest);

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

    QCoreApplication::exit(fail_ > 0 ? 1 : 0);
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
            // 自己排版并裁剪的视图：整棵子树跳过
            if (cls.startsWith("QQuickListView") || cls.startsWith("QQuickGridView"))
                return;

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
