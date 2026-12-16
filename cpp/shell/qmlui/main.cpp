// 新页面层入口（桌面与 Android 共用）。
//
// 启动顺序与旧 ui/main_desktop.cpp 保持一致，因为内核的初始化依赖是既定的：
//   DataMigrator::Run  →  AppFont::Init  →  SessionStore::Load  →  Theme::Init
// 任何读写 ui.ini / session.ini 的分支都必须在 DataMigrator 之后。
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QLocale>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTranslator>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include "app_font.h"
#include "cover_provider.h"
#include "core/appcontext.h"
#include "core/regression.h"
#include "core/theme.h"
#include "core/vm_about.h"
#include "core/vm_accountops.h"
#include "core/vm_app.h"
#include "core/vm_batchadd.h"
#include "core/vm_batchsr.h"
#include "core/vm_category.h"
#include "core/vm_comments.h"
#include "core/vm_comicactions.h"
#include "core/vm_detail.h"
#include "core/vm_downloads.h"
#include "core/vm_library.h"
#include "core/vm_mycomments.h"
#include "core/vm_nas.h"
#include "core/vm_proxy.h"
#include "core/vm_home.h"
#include "core/vm_reader.h"
#include "core/vm_search.h"
#include "core/vm_sr.h"
#include "core/vm_settings.h"
#include "core/vm_update.h"
#include "data_migrator.h"
#include "jm_api.h"
#include "proxy_config.h"
#include "session.h"
#include "single_instance.h"
#ifndef Q_OS_ANDROID
#include "tray_icon.h"
#endif
#include "ui_log.h"
#include "ui_prefs.h"

namespace {

void RegisterSingletons()
{
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Theme", &Theme::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "App", &AppVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "AccountOps", &AccountOpsVm::I());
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
    qmlRegisterSingletonInstance("JmUi", 1, 0, "BatchAdd", &BatchAddVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Category", &CategoryVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Comments", &CommentsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "MyComments", &MyCommentsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Nas", &NasVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "About", &AboutVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Update", &UpdateVm::I());
}

QString i18nCatalogPath(const QString &language)
{
    return QStringLiteral(":/i18n/jmcomic_%1.qm").arg(language);
}

Qt::LayoutDirection layoutDirectionForLanguage(const QString &language)
{
    // 目前只有 zh_CN / en_US（均为 LTR），但统一由 QLocale 推导方向，
    // 后续增加 RTL 语言时无需再改窗口层。
    return QLocale(language).textDirection() == Qt::RightToLeft
        ? Qt::RightToLeft
        : Qt::LeftToRight;
}

// 中文是源语言，不需要 catalog；英文加载 :/i18n/jmcomic_en_US.qm。
// 加载失败时回退 zh_CN（effectiveLanguage 会被改写）。
bool installTranslatorForLanguage(QTranslator &translator, const QString &language,
                                  QString *effectiveLanguage)
{
    if (effectiveLanguage)
        *effectiveLanguage = language;
    QCoreApplication::removeTranslator(&translator);
    if (language == QStringLiteral("zh_CN"))
        return true;
    if (translator.load(i18nCatalogPath(language))) {
        QCoreApplication::installTranslator(&translator);
        return true;
    }
    qWarning("i18n: 无法加载翻译 %s，回退 zh_CN",
             qPrintable(i18nCatalogPath(language)));
    if (effectiveLanguage)
        *effectiveLanguage = QStringLiteral("zh_CN");
    return false;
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
    const QCommandLineOption gridCheckOpt(QStringLiteral("gridcheck"),
                                          QStringLiteral("只跑作品网格计算列数/实际排布一致性检查，打印 PASS/FAIL 后退出"));
    const QCommandLineOption noAnimOpt(QStringLiteral("no-anim"),
                                       QStringLiteral("本次运行关闭全部动效（不写设置）"));
    const QCommandLineOption lowPerfOpt(QStringLiteral("low-perf"),
                                        QStringLiteral("强制低性能动效档（关闭 shimmer/自旋，时长减半）"));
    const QCommandLineOption motionScaleOpt(QStringLiteral("motion-scale"),
                                            QStringLiteral("动效时长倍率 0.5..2.0"),
                                            QStringLiteral("factor"));
    const QCommandLineOption suiteOpt(QStringLiteral("regress-suite"),
                                      QStringLiteral("只跑指定的回归套件（reader-autoscroll / "
                                                     "reader-zoom / reader-fullscreen / reader-gif / "
                                                     "reader-sr / detail-chapters / popup-wheel / "
                                                     "login-request / reader-help / proxy-type / "
                                                     "hide-words / settings-new / downloads-actions / "
                                                     "detail-extras / back-key / startup-home / "
                                                     "api-parity-ui），其余用例不加载"),
                                      QStringLiteral("id"));
    parser.addOption(pageOpt);
    parser.addOption(smokeOpt);
    parser.addOption(shotOpt);
    parser.addOption(regressOpt);
    parser.addOption(gridCheckOpt);
    parser.addOption(sizeOpt);
    parser.addOption(noAnimOpt);
    parser.addOption(lowPerfOpt);
    parser.addOption(motionScaleOpt);
    parser.addOption(suiteOpt);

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

    // --gridcheck 复用 --regress 的隔离/阻断/断言/退出码基础设施，只加载网格用例。
    // --regress-suite 同理：只加载一个套件，方便定位单个功能点。
    const bool regressMode = parser.isSet(regressOpt) || parser.isSet(gridCheckOpt)
        || parser.isSet(suiteOpt);

    // C-01（P0）：回归门禁的进程内离线硬开关，必须在任何可能触网的调用之前置位
    // （早于 UseIsolatedConfig / ProxyConfig::Load / AppContext::Init，parser.process
    // 之后立刻设置）。置位后：ProxyConfig::Load 不再预热 DoH/ECH、代理工厂固定返回
    // 本机死端口 Socks5（覆盖 mode=None 的 NoProxy）、DohClient 短路全部 DoH/ECH/
    // 系统 DNS 出站。UseIsolatedConfig 内会再置一次（幂等）并写入隔离 ini 的
    // ECH/H3 关闭键，互为双保险。
    if (regressMode)
        qputenv("JM_REGRESS_OFFLINE", "1");

    // 门禁 / 冒烟跑在没有人看着的窗口环境里：默认的 D3D11 + 线程渲染循环在这样的
    // 环境只出 1 帧就停摆（present 拿不到完成信号），场景图不再出帧，Qt 6.12 的
    // QML Timer 与动画驱动跟着停摆——步骤机永远等不到下一步，表现为 PASS 9 之后
    // 一直卡到看门狗超时（--smoke 同样卡死，因为它的逐页导航也靠 QML Timer）。
    // 软件渲染后端不依赖 GPU present，能稳定出帧，所以在引擎加载（第一个
    // QQuickWindow）之前把它定死。用户显式给了 QT_QUICK_BACKEND / QSG_RENDER_LOOP
    // 时不覆盖：那是他们自己选的渲染配置。
    if ((regressMode || parser.isSet(smokeOpt))
        && qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")
        && qEnvironmentVariableIsEmpty("QSG_RENDER_LOOP")) {
        qputenv("QT_QUICK_BACKEND", "software");
        qInfo("gate: 渲染后端强制为 software（QT_QUICK_BACKEND=software）；"
              "默认 D3D11 线程渲染循环在无人值守窗口下不出帧，会让 QML 定时器停摆");
    }

    // 回归门禁跑在隔离的配置目录里：不读写真实 ui.ini / session.ini，
    // 初始状态（未登录 / 直连）也因此是确定的。必须早于 DataMigrator / SessionStore。
    if (regressMode)
        Regression::UseIsolatedConfig();

    // 样式必须在加载任何 QML 之前定死：Controls 的默认样式会因平台不同而变，
    // 统一用 Basic 才是"桌面与移动同一套前端"的前提（外观完全由 Theme 决定）。
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // 单实例：第二个进程把「显示主窗口」发给已有实例后直接退出。
    // 回归门禁 / 冒烟必须每次都能跑（它们用隔离配置目录），所以不做判定。
    if (!regressMode && !parser.isSet(smokeOpt)) {
        QString siErr;
        if (SingleInstance::TryActivateExisting(800, &siErr)) {
            qInfo("single-instance: 已有实例在运行，已请求显示主窗口");
            return 0;
        }
    }

    // 升级迁移 + 损坏隔离：必须先于任何读写 ui.ini / session.ini 的分支。
    DataMigrator::Run();
    JmLog::Init();
    // 日志等级要在第一条日志之前生效：SettingsVm 构造时会再设一次，
    // 但那之前启动期的日志（迁移、i18n）也要按用户选的等级过滤。
    JmLog::SetLevelByName(UiPrefs::GetString(QStringLiteral("logLevel")).trimmed().toLower());
    // 回归门禁的 PASS/FAIL 行走 qInfo：按用户等级过滤会把结论吞掉，门禁必须全量。
    if (regressMode)
        JmLog::SetLevel(2);

    AppFont::I().Init();
    app.setFont(AppFont::I().Build());
    SessionStore::Load();

    // 旧层在 MainWindow 里才 Load；新层没有 MainWindow，入口统一做一次，
    // 保证代理/节点配置在任何网络请求之前就位。
    // 回归模式下 JM_REGRESS_OFFLINE 已置位：这里的 Load 不预热 DoH/ECH（C-01）。
    ProxyConfig::Load();

    // 低性能档：软件渲染或显式 JM_LOW_PERF=1。关闭 shimmer/自旋并把动效时长减半，
    // 保留必要的位移动画，避免低端机上动画预算挤压布局与滚动。
    const bool lowPerf = parser.isSet(lowPerfOpt)
        || qEnvironmentVariableIntValue("JM_LOW_PERF") > 0
        || qEnvironmentVariable("QSG_RHI_BACKEND").compare("software", Qt::CaseInsensitive) == 0
        || qEnvironmentVariable("QT_QUICK_BACKEND").compare("software", Qt::CaseInsensitive) == 0;
    Theme::I().SetLowPerformance(lowPerf);
    // 自动降级只在非回归门禁启用：覆盖 --regress / --gridcheck / --regress-suite；
    // 用户显式覆盖 QT_QUICK_BACKEND / QSG_RENDER_LOOP 时也不自动降级。
    Theme::I().SetAutoDegradeEnabled(!regressMode);
    // 可选全局时长倍率：DPR/刷新率差异或用户偏好可在启动时微调。
    bool scaleOk = false;
    double motionScale = qEnvironmentVariable("JM_MOTION_SCALE", "1.0").toDouble(&scaleOk);
    if (parser.isSet(motionScaleOpt)) {
        motionScale = parser.value(motionScaleOpt).toDouble(&scaleOk);
    }
    if (scaleOk)
        Theme::I().SetMotionScale(motionScale);

    // --no-anim 必须早于 Theme::Init：那条路径会读取 ui.ini 的用户偏好，
    // 命令行只覆盖本次进程，不落盘。
    Theme::I().SetCommandLineMotionDisabled(parser.isSet(noAnimOpt));
    Theme::I().Init();
    CoverProvider::I().SetPlaceholderColor(Theme::I().surface());

    // 内核对象必须先于 ViewModel：ViewModel 在构造时就连接 JmApi 的信号。
    AppContext::I().Init();

    // 回归门禁：QML 一加载首页就会发首屏请求，所以阻断必须早于引擎加载；
    // 计数单例也在这里注册（单例名 Regress，避开同名 QML 文件 Regression.qml）。
    // DoH/ECH/H3 与死端口代理在更早的入口（JM_REGRESS_OFFLINE + UseIsolatedConfig）
    // 就已生效；这里再把接口/图床域名钉死到 127.0.0.1:1（C-01）。
    if (regressMode) {
        Regression::I().blockNetwork();
        qmlRegisterSingletonInstance("JmUi", 1, 0, "Regress", &Regression::I());
    }
    // 启动预热 /setting 不在这里发：它是单通道请求队列的第一个任务，
    // 若抢先入队，首页首屏请求会被一个与渲染无关的请求挡住；改由 Main.qml 的
    // Qt.callLater(App.startupWarmup) 在首屏请求入队之后排一次。
    // 回归门禁同样启用预热（真实启动路径）：startup-home 套件要断言
    // /promote、/latest 先入队、/setting 排在其后且只排一次；离线门禁下
    // /setting 只会落到本机死端口，不产生真实出站（C-01 出站计数仍为 0）。

    RegisterSingletons();
    AppVm::I().SetStartupWarmupEnabled(true);

    // SettingsVm 构造时会按 ui.ini 的 logLevel 再设一次等级，会把上面门禁强制的
    // debug 等级盖回 warn —— 超分/ Vulkan 的 qInfo 诊断与门禁结论就全被吞掉。
    // 门禁必须在单例注册之后重新钉住等级。
    if (regressMode)
        JmLog::SetLevel(2);

    // i18n：必须在 QML 引擎加载前安装 QTranslator。语言取自 ui.ini 的
    // ui/language（zh_CN / en_US）；未设置时用系统语言，非中/英回退 zh_CN。
    QTranslator appTranslator;
    QString appLanguage = UiPrefs::GetLanguage();
    if (!installTranslatorForLanguage(appTranslator, appLanguage, &appLanguage))
        UiPrefs::SetLanguage(appLanguage);
    qInfo("i18n: language=%s", qPrintable(appLanguage));
    QGuiApplication::setLayoutDirection(layoutDirectionForLanguage(appLanguage));

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("covers"), CoverProvider::I().MakeShell());

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    // 设置页切换语言：换 translator → 更新 LayoutDirection → 重新求值 qsTr()。
    QObject::connect(&SettingsVm::I(), &SettingsVm::languageChanged, &engine,
                     [&engine, &appTranslator](const QString &language) {
        QString effective = language;
        if (!installTranslatorForLanguage(appTranslator, language, &effective))
            UiPrefs::SetLanguage(effective);
        QGuiApplication::setLayoutDirection(layoutDirectionForLanguage(effective));
        engine.retranslate();
    });

    // 回归门禁：Main 加载期间的 QML 错误也要记进断言，所以先接管 warnings。
    if (regressMode)
        Regression::I().Attach(&engine);

    engine.loadFromModule("JmUi", "Main");
    if (engine.rootObjects().isEmpty())
        return -1;

    QObject *root = engine.rootObjects().first();

    // 唤醒主窗口（单实例的第二条进程 / 托盘点击共用）
    auto showMainWindow = [root] {
        if (auto *win = qobject_cast<QQuickWindow *>(root)) {
            win->show();
            win->raise();
            win->requestActivate();
        }
    };

    if (!regressMode && !parser.isSet(smokeOpt)) {
        QString siErr;
        if (!SingleInstance::StartServer(showMainWindow, &siErr))
            qWarning("single-instance: 无法监听 %s：%s",
                     qPrintable(SingleInstance::ServerName()), qPrintable(siErr));

#ifndef Q_OS_ANDROID
        // 系统托盘：设置里打开且系统真的支持时才装（门禁/冒烟不装）
        if (UiPrefs::GetBool(QStringLiteral("trayEnabled"), false) && TrayIcon::Supported()) {
            TrayIcon::Setup(QStringLiteral("JMComic"), showMainWindow,
                            [] { QCoreApplication::quit(); });
            QObject::connect(&app, &QCoreApplication::aboutToQuit, &app,
                             [] { TrayIcon::Shutdown(); SingleInstance::Stop(); });
        } else {
            QObject::connect(&app, &QCoreApplication::aboutToQuit, &app,
                             [] { SingleInstance::Stop(); });
        }
#else
        QObject::connect(&app, &QCoreApplication::aboutToQuit, &app,
                         [] { SingleInstance::Stop(); });
#endif
    }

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
    } else if (regressMode) {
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
        driver->setProperty("gridOnly", parser.isSet(gridCheckOpt));
        driver->setProperty("suite", parser.value(suiteOpt));
        // 挂进窗口：确认框（Popup/Overlay）必须在窗口里才能打开并拿到焦点。
        if (auto *item = qobject_cast<QQuickItem *>(driver)) {
            if (auto *win = qobject_cast<QQuickWindow *>(root))
                item->setParentItem(win->contentItem());
        }
        QMetaObject::invokeMethod(driver, "start");
    }

    return app.exec();
}
