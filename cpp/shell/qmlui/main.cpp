// 新页面层入口（桌面与 Android 共用）。
//
// 启动顺序与旧 ui/main_desktop.cpp 保持一致，因为内核的初始化依赖是既定的：
//   DataMigrator::Run  →  AppFont::Init  →  SessionStore::Load  →  Theme::Init
// 任何读写 ui.ini / session.ini 的分支都必须在 DataMigrator 之后。
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickImageProvider>
#include <QQuickStyle>

#include "app_font.h"
#include "cover_provider.h"
#include "core/appcontext.h"
#include "core/theme.h"
#include "core/vm_about.h"
#include "core/vm_app.h"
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
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Category", &CategoryVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Comments", &CommentsVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "Nas", &NasVm::I());
    qmlRegisterSingletonInstance("JmUi", 1, 0, "About", &AboutVm::I());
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
    parser.addOption(pageOpt);
    parser.addOption(smokeOpt);
    parser.addOption(shotOpt);
    parser.process(app);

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

    RegisterSingletons();

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("covers"), CoverProvider::I().MakeShell());

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    engine.loadFromModule("JmUi", "Main");
    if (engine.rootObjects().isEmpty())
        return -1;

    QObject *root = engine.rootObjects().first();
    if (parser.isSet(smokeOpt)) {
        const QString dir = parser.value(shotOpt);
        QMetaObject::invokeMethod(root, "runSmoke", Q_ARG(QVariant, dir));
    } else if (parser.isSet(pageOpt)) {
        QMetaObject::invokeMethod(root, "openPage", Q_ARG(QVariant, parser.value(pageOpt)));
    }

    return app.exec();
}
