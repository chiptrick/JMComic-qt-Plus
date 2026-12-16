// 纯逻辑宿主测试：SearchHistory / HistoryStore / UiPrefs。
// 配置目录用 JM_UI_CONFIG 隔离到 QTemporaryDir；数据目录用 Qt 的
// QStandardPaths test mode 隔离（D8：AppPaths::DataDir 不读 JM_UI_CONFIG），
// 并显式设置 JM_DATA_DIR。临时目录统一建在系统临时目录（QDir::tempPath()），
// 不落在仓库/build 目录内；全程不触网，也不会读写用户真实的 ui.ini / history.json。
// 跑法：cpp\shell\host_tests\build-win\host_test_qml_core.exe   退出码 0 = 全 PASS
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstdio>

#include "../qmlui/core/historystore.h"
#include "../ui/app_paths.h"
#include "../ui/search_history.h"
#include "../ui/ui_prefs.h"

static int g_pass = 0;
static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                            \
        } else {                                                                 \
            ++g_pass;                                                            \
        }                                                                        \
    } while (0)

static void WriteText(const QString &path, const QString &text)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(text.toUtf8());
}

static QString ReadAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

int main(int argc, char **argv)
{
    // 数据目录隔离：AppPaths::DataDir() 取 AppLocalDataLocation，不读 JM_UI_CONFIG。
    // test mode 会把它重定向到 ~/.qttest（Windows: %LOCALAPPDATA%\qttest），
    // 再配合独立 applicationName，绝不会碰到 jmcomic_qml 的真实数据。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_qml_core"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    QTemporaryDir tmp(QDir(QDir::tempPath())
                          .filePath(QStringLiteral("tmp-core-XXXXXX")));
    if (!tmp.isValid()) { std::fprintf(stderr, "FAIL cannot create temp dir\n"); return 2; }
    qputenv("JM_UI_CONFIG", QDir(tmp.path()).filePath(QStringLiteral("cfg")).toUtf8());
    // 显式数据目录覆盖：验证 D8 的修复入口本身。
    QTemporaryDir dataTmp(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("tmp-data-XXXXXX")));
    if (!dataTmp.isValid()) { std::fprintf(stderr, "FAIL cannot create data dir\n"); return 2; }
    qputenv("JM_DATA_DIR", dataTmp.path().toUtf8());
    qunsetenv("JM_SESSION_FILE");
    qunsetenv("JM_CACHE_DIR");
    QDir().mkpath(AppPaths::ConfigDir());
    const QString ini = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    CHECK(!ini.isEmpty());

    // 配置/数据目录必须严格落在隔离的临时目录内；否则 --regress / 宿主测试会写真实数据。
    const QString dataDir = AppPaths::DataDir();
    const QString cfgDir = AppPaths::ConfigDir();
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const bool dataIsolated = QDir(dataDir).absolutePath()
            == QDir(dataTmp.path()).absolutePath()
        && QDir(dataDir).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive);
    const bool cfgIsolated = !cfgDir.isEmpty()
        && QDir(cfgDir).absolutePath()
               == QDir(QDir(tmp.path()).filePath(QStringLiteral("cfg"))).absolutePath()
        && QDir(cfgDir).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive);
    std::printf("configDir=%s (isolated=%s)\ndataDir=%s (isolated=%s)\n",
                qPrintable(cfgDir), cfgIsolated ? "yes" : "no",
                qPrintable(dataDir), dataIsolated ? "yes" : "no");
    CHECK(cfgIsolated);
    CHECK(dataIsolated);
    if (dataIsolated)
        QDir(dataDir).remove(QStringLiteral("history.json"));
    if (!cfgIsolated || !dataIsolated) {
        std::printf("\nhost_test_qml_core: ISOLATION FAILURE\n");
        std::printf("PASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
        return 2;
    }

    // ---------------- SearchHistory：MRU / 去重 / 容量 / 落盘 ----------------
    std::printf("== SearchHistory ==\n");
    SearchHistory::Clear();
    CHECK(SearchHistory::Items().isEmpty());

    CHECK(SearchHistory::Add(QStringLiteral("  ")) == false);        // 纯空白必须被忽略
    CHECK(SearchHistory::Add(QString()) == false);
    CHECK(SearchHistory::Items().isEmpty());

    SearchHistory::Add(QStringLiteral("  a  "));                     // trim
    SearchHistory::Add(QStringLiteral("b"));
    SearchHistory::Add(QStringLiteral("c"));
    CHECK(SearchHistory::Items() == QStringList({"c", "b", "a"}));   // 最新在前（Add 插队首）

    SearchHistory::Add(QStringLiteral("A"));                         // 忽略大小写去重 + 置顶
    CHECK(SearchHistory::Items() == QStringList({"A", "c", "b"}));   // 旧位置的 a 必须消失（MRU：c,b,a -> A,c,b）
    CHECK(SearchHistory::Items().size() == 3);

    CHECK(SearchHistory::Add(QStringLiteral("A")) == false);         // 已在队首：不重复写盘
    for (int i = 0; i < 20; ++i)
        SearchHistory::Add(QStringLiteral("k%1").arg(i));
    CHECK(SearchHistory::Items().size() == SearchHistory::MaxItems());   // 容量封顶
    CHECK(SearchHistory::Items().first() == QStringLiteral("k19"));      // 最新在队首
    CHECK(!SearchHistory::Items().contains(QStringLiteral("A")));       // 最旧的被挤掉

    // 重新读回（Items 每次都从 ui.ini 解析）：顺序必须一致
    CHECK(SearchHistory::Items() == QStringList({"k19","k18","k17","k16","k15",
                                                 "k14","k13","k12","k11","k10"}));

    // 手工编辑过的脏数据：空项、重复项、超长列表都要被净化
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue(QStringLiteral("search/recent"),
                   QStringList({"", "  ", "x", "X", "y"}));
        s.sync();
        CHECK(SearchHistory::Items() == QStringList({"x", "y"}));
    }
    // 删除单条必须保持其余条目的 MRU 顺序（旧实现 Clear()+Add() 会整体反转）
    SearchHistory::Clear();
    SearchHistory::Add(QStringLiteral("a"));
    SearchHistory::Add(QStringLiteral("b"));
    SearchHistory::Add(QStringLiteral("c"));
    CHECK(SearchHistory::Remove(QStringLiteral("b")) == true);
    CHECK(SearchHistory::Items() == QStringList({"c", "a"}));
    CHECK(SearchHistory::Remove(QStringLiteral("nope")) == false);
    CHECK(SearchHistory::Items() == QStringList({"c", "a"}));

    SearchHistory::Clear();
    CHECK(SearchHistory::Items().isEmpty());
    CHECK(!ReadAll(ini).contains(QStringLiteral("recent=")));        // 清空必须真的落盘

    // ---------------- HistoryStore：去重 / 置顶 / 容量 / 损坏 ----------------
    std::printf("== HistoryStore ==\n");
    HistoryStore::I().clear();
    CHECK(HistoryStore::I().items().isEmpty());

    ReadRecord r;
    r.chapterId = QStringLiteral("c1"); r.albumId = QStringLiteral("a1");
    r.chapterName = QStringLiteral("第一章"); r.at = 100;
    HistoryStore::I().add(r);
    r.chapterId = QStringLiteral("c2"); r.at = 200;
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("c2"));

    r.chapterId = QStringLiteral("c1"); r.at = 300;                  // 同章节重读：只留最新一条并置顶
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("c1"));
    CHECK(HistoryStore::I().items().first().at == 300);

    r.chapterId.clear();                                             // 空章节 id 必须被拒
    HistoryStore::I().add(r);
    CHECK(HistoryStore::I().items().size() == 2);

    for (int i = 0; i < 260; ++i) {                                  // 容量 200
        ReadRecord x; x.chapterId = QStringLiteral("bulk%1").arg(i); x.at = i;
        HistoryStore::I().add(x);
    }
    CHECK(HistoryStore::I().items().size() == 200);
    CHECK(HistoryStore::I().items().first().chapterId == QStringLiteral("bulk259"));

    // 损坏的 history.json：必须隔离保留现场，不能静默清空后覆盖（D18）。
    const QString hist = QDir(AppPaths::DataDir()).filePath(QStringLiteral("history.json"));
    WriteText(hist, QStringLiteral("{ this is not json"));
    HistoryStore::I().load();
    CHECK(HistoryStore::I().items().isEmpty());
    const QStringList corrupts = QDir(AppPaths::DataDir())
        .entryList({QStringLiteral("history.json.corrupt-*")}, QDir::Files);
    CHECK(!corrupts.isEmpty());
    if (!corrupts.isEmpty())
        CHECK(ReadAll(QDir(AppPaths::DataDir()).filePath(corrupts.first()))
              == QStringLiteral("{ this is not json"));
    // 后续写入不能把保留的损坏现场删掉
    ReadRecord afterCorrupt;
    afterCorrupt.chapterId = QStringLiteral("after-corrupt");
    HistoryStore::I().add(afterCorrupt);
    const QStringList stillThere = QDir(AppPaths::DataDir())
        .entryList({QStringLiteral("history.json.corrupt-*")}, QDir::Files);
    CHECK(stillThere.size() == corrupts.size());

    // ---------------- UiPrefs：非法值回退 ----------------
    std::printf("== UiPrefs ==\n");
    {
        QSettings s(ini, QSettings::IniFormat);
        s.setValue(QStringLiteral("ui/autoStart"), QStringLiteral("not-a-bool"));
        s.setValue(QStringLiteral("ui/netTimeout"), QStringLiteral("abc"));
        s.sync();
    }
    CHECK(UiPrefs::GetInt(QStringLiteral("netTimeout"), 7) == 7);      // 非法 int 必须回退默认值
    // 非法 bool 必须回退调用方给的默认值，而不是被 QString::toBool() 当成 true。
    CHECK(UiPrefs::GetBool(QStringLiteral("autoStart"), false) == false);
    CHECK(UiPrefs::GetBool(QStringLiteral("autoStart"), true) == true);
    CHECK(UiPrefs::GetBool(QStringLiteral("missingKey"), true) == true);   // 缺键回退默认值
    CHECK(UiPrefs::GetBool(QStringLiteral("missingKey"), false) == false);

    // dataTmp 由 QTemporaryDir 自动清理。

    std::printf(g_fail == 0 ? "\nhost_test_qml_core: ALL PASS\n"
                            : "\nhost_test_qml_core: %d FAILURE(S)\n", g_fail);
    std::printf("PASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}