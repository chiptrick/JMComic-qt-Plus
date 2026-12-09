// 新页面层入口（桌面与 Android 共用）。
//
// 启动顺序与旧 ui/main_desktop.cpp 保持一致，因为内核的初始化依赖是既定的：
//   DataMigrator::Run  →  AppFont::Init  →  SessionStore::Load  →  Theme::Init
// 任何读写 ui.ini / session.ini 的分支都必须在 DataMigrator 之后。
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include "app_font.h"
#include "cover_provider.h"
#include "core/appcontext.h"
#include "core/regression.h"
#include "core/theme.h"
#include "core/vm_about.h"
#include "core/vm_app.h"
#include "core/vm_batchsr.h"
#include "core/vm_category.h"
#include "core/vm_comments.h"
#include "core/vm_comicactions.h"
#include "core/vm_detail.h"
#include "core/vm_downloads.h"
#include "core/vm_library.h"
#include "core/vm_nas.h"
#include "core/vm_proxy.h"
#include "core/vm_home.h"
#include "core/vm_reader.h"
#include "core/vm_search.h"
#include "core/vm_sr.h"
#include "core/vm_settings.h"
#include "core/vm_update.h"
#include "data_migrator.h"
#include "proxy_config.h"
#include "session.h"
#include "ui_log.h"
#include "ui_prefs.h"

namespace {

void RegisterSingletons()
{
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Theme", &Theme::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "App", &AppVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Home", &HomeVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Search", &SearchVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "ComicActions", &ComicActions::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Detail", &DetailVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Reader", &ReaderVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Downloads", &DownloadsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Library", &LibraryVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Settings", &SettingsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Proxy", &ProxyVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Sr", &SrVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "BatchSr", &BatchSrVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Category", &CategoryVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Comments", &CommentsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Nas", &NasVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "About", &AboutVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Update", &UpdateVm::I());
}

}  // namespace

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("JMComic"));
    QGuiApplication::setOrganizationName(QStringLiteral("JMComic"));
    QGuiApplication::setApplicationVersion(QStringLiteral("1.01"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("JMComic (QML page layer)"));
    parser.addHelpOption();
    const QCommandLineOption pageOpt(QStringLiteral("page"),
                                     QStringLiteral("启动后直接打开指定页面"),
                                     QStringLiteral("id"));
    const QCommandLineOption smokeOpt(QStringLiteral("smoke"),
                                      QStringLiteral("逐页导航一遍后退出（回归冒烟）"));
    const QCommandLineOption shotOpt(QStringLiteral("shot"),
                                     QStringLiteral("配合 --smoke：把每页截图存到目录"),
                                     QStringLiteral("dir"));
    const QCommandLineOption sizeOpt(QStringLiteral("size"),
                                     QStringLiteral("窗口尺寸，如 400x800（用于窄屏布局验证）"),
                                     QStringLiteral("WxH"));
    const QCommandLineOption regressOpt(QStringLiteral("regress"),
                                        QStringLiteral("离线回归门禁：跑完打印 PASS/FAIL/SKIP，有 FAIL 时非 0 退出"));
    parser.addOption(pageOpt);
    parser.addOption(smokeOpt);
    parser.addOption(shotOpt);
    parser.addOption(regressOpt);
    parser.addOption(sizeOpt);

    // Android 没有命令行：回归/取证参数通过 intent extra "jm.args" 传进来，
    // 语义与桌面 CLI 完全一致（旧的 widget 入口也这么做）。
    QStringList args = QCoreApplication::arguments();
#ifdef Q_OS_ANDROID
    {
        QJniObject activity = QJniObject::callStaticObjectMethod(
            "org/qtproject/qt/android/QtNative", "activity", "()Landroid/app/Activity;");
        if (activity.isValid()) {
            const QJniObject intent = activity.callObjectMethod("getIntent", "()Landroid/content/Intent;");
            if (intent.isValid()) {
                const QJniObject extra = intent.callObjectMethod(
                    "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;",
                    QJniObject::fromString(QStringLiteral("jm.args")).object<jstring>());
                const QString raw = extra.toString();
                if (!raw.isEmpty())
                    args += QProcess::splitCommand(raw);
            }
        }
    }
#endif
    parser.process(args);

    // 回归门禁跑在隔离的配置目录里：不读写真实 ui.ini / session.ini，
    // 初始状态（未登录 / 直连）也因此是确定的。必须早于 DataMigrator / SessionStore。
    if (parser.isSet(regressOpt))
        Regression::UseIsolatedConfig();

    // 样式必须在加载任何 QML 之前定死：Controls 的默认样式会因平台不同而变，
    // 统一用 Basic 才是"桌面与移动同一套前端"的前提（外观完全由 Theme 决定）。
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // 升级迁移 + 损坏隔离：必须先于任何读写 ui.ini / session.ini 的分支。
    DataMigrator::Run();
    JmLog::Init();

    AppFont::I().Init();
    app.setFont(AppFont::I().Build());
    SessionStore::Load();

    // 旧层在 MainWindow 里才 Load；新层没有 MainWindow，入口统一做一次，
    // 保证代理/节点配置在任何网络请求之前就位。
    ProxyConfig::Load();

    Theme::I().Init();
    CoverProvider::I().SetPlaceholderColor(Theme::I().surface());

    // 内核对象必须先于 ViewModel：ViewModel 在构造时就连接 JmApi 的信号。
    AppContext::I().Init();

    // 回归门禁：QML 一加载首页就会发首屏请求，所以阻断必须早于引擎加载；
    // 计数单例也在这里注册（单例名 Regress，避开同名 QML 文件 Regression.qml）。
    if (parser.isSet(regressOpt)) {
        Regression::I().blockNetwork();
        qmlRegisterSingletonInstance("JmUi", 1, 0, "Regress", &Regression::I());
    }

    RegisterSingletons();

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("covers"), CoverProvider::I().MakeShell());

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    // 回归门禁：Main 加载期间的 QML 错误也要记进断言，所以先接管 warnings。
    if (parser.isSet(regressOpt))
        Regression::I().Attach(&engine);

    engine.loadFromModule("JmUi", "Main");
    if (engine.rootObjects().isEmpty())
        return -1;

    QObject *root = engine.rootObjects().first();

    if (parser.isSet(sizeOpt)) {
        const QStringList wh = parser.value(sizeOpt).split(QLatin1Char('x'));
        if (wh.size() == 2) {
            root->setProperty("width", wh.at(0).toInt());
            root->setProperty("height", wh.at(1).toInt());
        }
    }
    if (parser.isSet(smokeOpt)) {
        const QString dir = parser.value(shotOpt);
        QMetaObject::invokeMethod(root, "runSmoke", Q_ARG(QVariant, dir));
    } else if (parser.isSet(pageOpt)) {
        QMetaObject::invokeMethod(root, "openPage", Q_ARG(QVariant, parser.value(pageOpt)));
    } else if (parser.isSet(regressOpt)) {
        // 断言驱动在 QML（Regression.qml）：只有那里能同时拿到 Nav / 页面注册表 /
        // Theme 令牌 / 确认框焦点；计数、打印、退出码与看门狗在 C++。
        // 组件故意不销毁：驱动对象要活到进程退出。
        static QQmlComponent *runner = new QQmlComponent(&engine);
        runner->loadFromModule(QStringLiteral("JmUi"), QStringLiteral("Regression"));
        if (runner->isError()) {
            for (const QQmlError &e : runner->errors())
                qWarning("regress: %s", qPrintable(e.toString()));
            return 2;
        }
        QObject *driver = runner->create();
        if (!driver) {
            qWarning("regress: 无法创建 Regression.qml");
            return 2;
        }
        driver->setProperty("host", QVariant::fromValue(root));
        // 挂进窗口：确认框（Popup/Overlay）必须在窗口里才能打开并拿到焦点。
        if (auto *item = qobject_cast<QQuickItem *>(driver)) {
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                item->setParentItem(win->contentItem());
        }
        QMetaObject::invokeMethod(driver, "start");
    }

    return app.exec();
}
