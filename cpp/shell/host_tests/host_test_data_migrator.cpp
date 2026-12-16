// DataMigrator 宿主测试：升级迁移 / 备份 / 损坏隔离 / 导出导入 / 编码边界。
//
// 跑法（host_tests/build-win 已配置）：
//   build-win\host_test_data_migrator.exe
//
// 用 JM_UI_CONFIG 指到临时目录（QDir::tempPath() 下，不落仓库树），并开启
// QStandardPaths 测试模式；ConfigDir 在进程内只解析一次，所以各场景共用同一个
// 目录，场景开始前清空它。
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>

#include <cstdio>

#include "../ui/app_paths.h"
#include "../ui/data_migrator.h"
#include "../ui/models.h"
#include "../ui/session.h"

static int g_pass = 0;
static int g_fail = 0;
static int g_skip = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                          \
        } else {                                                               \
            ++g_pass;                                                          \
        }                                                                      \
    } while (0)

static QString ReadAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(f.readAll());
}

static QByteArray ReadBytes(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

static void WriteText(const QString &path, const QString &text)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(text.toUtf8());
}

static void WriteBytes(const QString &path, const QByteArray &bytes)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(bytes);
        f.close();
    }
}

// 手工拼 UTF-16 BOM 字节：QSettings 写不出 UTF-16，只能自己造旧配置样本。
static QByteArray Utf16BomBytes(const QString &text, bool bigEndian)
{
    QByteArray out;
    out.append(bigEndian ? '\xFE' : '\xFF');
    out.append(bigEndian ? '\xFF' : '\xFE');
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (bigEndian) {
            out.append(char((u >> 8) & 0xFF));
            out.append(char(u & 0xFF));
        } else {
            out.append(char(u & 0xFF));
            out.append(char((u >> 8) & 0xFF));
        }
    }
    return out;
}

static bool HasUtf16Bom(const QByteArray &raw)
{
    if (raw.size() < 2)
        return false;
    const unsigned char b0 = static_cast<unsigned char>(raw.at(0));
    const unsigned char b1 = static_cast<unsigned char>(raw.at(1));
    return (b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF);
}

static QStringList FindByPattern(const QDir &dir, const QString &prefix)
{
    return dir.entryList(QStringList() << (prefix + QStringLiteral("*")), QDir::Files);
}

static void CleanConfigDir(const QString &dir)
{
    QDir d(dir);
    for (const QFileInfo &fi : d.entryInfoList(QDir::Files))
        QFile::remove(fi.absoluteFilePath());
    if (d.exists(QStringLiteral("backup")))
        QDir(d.filePath(QStringLiteral("backup"))).removeRecursively();
}

static void ResetUser()
{
    UserSession::Ref() = UserState();
}

int main(int argc, char **argv)
{
    // 双重隔离：Qt test mode + JM_UI_CONFIG 指向 QDir::tempPath() 下的临时目录，
    // 绝不读写真实配置目录。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_data_migrator"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);   // applicationVersion 参与迁移日志
    QCoreApplication::setApplicationVersion(QStringLiteral("0.96-test"));
    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-XXXXXX")));
    tmp.setAutoRemove(true);
    if (!tmp.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp dir\n");
        std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
        return 2;
    }
    qputenv("JM_UI_CONFIG", tmp.path().toUtf8());
    qputenv("JM_DATA_DIR", QDir(tmp.path()).filePath(QStringLiteral("data")).toUtf8());
    qunsetenv("JM_CACHE_DIR");
    // SessionStore::Path() 不得被 JM_SESSION_FILE 重定向，否则迁移器操作的
    // session.ini 与配置目录脱节。
    qunsetenv("JM_SESSION_FILE");

    const QString cfg = AppPaths::ConfigDir();
    CHECK(!cfg.isEmpty());
    const QDir dir(cfg);
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const bool cfgIsolated = !cfg.isEmpty()
        && QDir(cfg).absolutePath().compare(QDir(tmp.path()).absolutePath(),
                                            Qt::CaseInsensitive) == 0
        && QDir(cfg).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive);
    CHECK(cfgIsolated);
    const QString sessionPath = SessionStore::Path();
    CHECK(!sessionPath.isEmpty()
          && QDir(sessionPath).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive));
    if (!cfgIsolated) {
        std::printf("\nhost_test_data_migrator: ISOLATION FAILURE\n");
        std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
        return 2;
    }

    // ---- 场景 1：全新安装（两份配置都不存在）——不创建文件、不建备份 ----
    DataMigrator::Run();
    CHECK(!QFileInfo::exists(dir.filePath(QStringLiteral("ui.ini"))));
    CHECK(!QFileInfo::exists(dir.filePath(QStringLiteral("session.ini"))));
    CHECK(!dir.exists(QStringLiteral("backup")));
    CHECK(!QFileInfo::exists(dir.filePath(QStringLiteral("ui.ini.cfgwrite.lock"))));
    CHECK(DataMigrator::SchemaVersion() == 1);

    // ---- 场景 2：v1 升级（无 schemaVersion 的旧配置）----
    CleanConfigDir(cfg);
    const QString uiIni = dir.filePath(QStringLiteral("ui.ini"));
    const QString sessionIni = dir.filePath(QStringLiteral("session.ini"));
    WriteText(uiIni, QStringLiteral("[proxy]\nhttp3=true\napiLine=3\n[ui]\ntheme=dark_pink\n"));
    WriteText(sessionIni,
              QStringLiteral("[session]\nloggedIn=true\navs=abcdef\nuid=42\n[user]\nname=tester\n"));
    const QString uiBefore = ReadAll(uiIni);
    const QString sessionBefore = ReadAll(sessionIni);

    DataMigrator::Run();
    CHECK(!QFileInfo::exists(uiIni + QStringLiteral(".cfgwrite.lock")));

    // 升级前备份：原始字节
    const QString backupUi = dir.filePath(QStringLiteral("backup/v1/ui.ini"));
    const QString backupSession = dir.filePath(QStringLiteral("backup/v1/session.ini"));
    CHECK(QFileInfo::exists(backupUi));
    CHECK(QFileInfo::exists(backupSession));
    CHECK(ReadAll(backupUi) == uiBefore);
    CHECK(ReadAll(backupSession) == sessionBefore);
    // 迁移结果
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("proxy/http3On")).toBool() == true);
        CHECK(s.value(QStringLiteral("proxy/apiLine")).toInt() == 3);      // 未知键保留
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("dark_pink"));
    }
    CHECK(ReadAll(sessionIni) == sessionBefore);   // v1->v2 不动 session
    CHECK(DataMigrator::SchemaVersion() == 2);

    // 幂等：再跑一次文件字节不变、不新建备份
    const QString uiAfterFirst = ReadAll(uiIni);
    DataMigrator::Run();
    CHECK(ReadAll(uiIni) == uiAfterFirst);
    CHECK(!dir.exists(QStringLiteral("backup/v2")));

    // ---- 场景 3：损坏隔离 + .bak 恢复 ----
    CleanConfigDir(cfg);
    // 垃圾字节刻意不带 '='/'[' 行、不带 BOM：让 INI 解析器得到"零个键"的
    // 结果（带 UTF-16 BOM 的形态会走编码规范化路径，见场景 7）。
    WriteText(sessionIni + QStringLiteral(".bak"),
              QStringLiteral("[session]\nloggedIn=true\navs=goodbak\n"));
    WriteText(sessionIni, QString::fromUtf8(QByteArray("\x01\x02\x03\x04\x05")));
    WriteText(uiIni, QString::fromUtf8(QByteArray("\x01\x02broken\x03")));
    DataMigrator::Run();
    const QStringList corruptUi = FindByPattern(dir, QStringLiteral("ui.ini.corrupt-"));
    const QStringList corruptSession = FindByPattern(dir, QStringLiteral("session.ini.corrupt-"));
    CHECK(corruptUi.size() == 1);
    CHECK(corruptSession.size() == 1);
    CHECK(ReadAll(sessionIni).contains(QStringLiteral("avs=goodbak")));   // 从 .bak 恢复
    CHECK(!ReadAll(uiIni).contains(QStringLiteral("theme=")));           // 无备份 -> 空配置

    // ---- 场景 4：--export-data / --import-data ----
    CleanConfigDir(cfg);
    WriteText(uiIni, QStringLiteral("[ui]\ntheme=light_teal\n"));
    WriteText(sessionIni,
              QStringLiteral("[session]\nloggedIn=true\navs=exportme\n[user]\nname=exporter\n"));
    // 临时目录一律建在 QDir::tempPath() 下（不落仓库/构建目录）
    QTemporaryDir outDir(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-out-XXXXXX")));
    const QString err = DataMigrator::ExportData(outDir.path());
    CHECK(err.isEmpty());
    CHECK(ReadAll(QDir(outDir.path()).filePath(QStringLiteral("session.ini")))
              .contains(QStringLiteral("avs=exportme")));
    CHECK(ReadAll(QDir(outDir.path()).filePath(QStringLiteral("ui.ini")))
              .contains(QStringLiteral("theme=light_teal")));

    // 导入覆盖当前现场：旧值先进 .bak
    WriteText(sessionIni, QStringLiteral("[session]\nloggedIn=false\n"));
    const QString err2 = DataMigrator::ImportData(outDir.path());
    CHECK(err2.isEmpty());
    CHECK(ReadAll(sessionIni).contains(QStringLiteral("avs=exportme")));
    CHECK(ReadAll(sessionIni + QStringLiteral(".bak")).contains(QStringLiteral("loggedIn=false")));

    // 负例：空目录 / 不存在的目录
    QTemporaryDir emptyDir(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-empty-XXXXXX")));
    CHECK(!DataMigrator::ImportData(QDir(emptyDir.path()).filePath(QStringLiteral("nope")))
               .isEmpty());
    CHECK(!DataMigrator::ImportData(emptyDir.path()).isEmpty());

    // ---- 场景 5：RollingBackup 只滚动"解析通过"的文件 ----
    CleanConfigDir(cfg);
    WriteText(uiIni, QStringLiteral("[ui]\ntheme=v5\n"));
    DataMigrator::RollingBackup(uiIni);
    CHECK(ReadAll(uiIni + QStringLiteral(".bak")).contains(QStringLiteral("theme=v5")));
    WriteText(uiIni, QString::fromUtf8(QByteArray("\x07\x08broken")));
    DataMigrator::RollingBackup(uiIni);
    CHECK(ReadAll(uiIni + QStringLiteral(".bak")).contains(QStringLiteral("theme=v5")));  // 坏文件没有滚进去

    // ---- 场景 6：.bak 也坏 —— 主文件与坏备份都隔离保留现场，不崩溃 ----
    CleanConfigDir(cfg);
    ResetUser();
    const QByteArray badUiMain = QByteArrayLiteral("\x01\x02\x03ui-main");
    const QByteArray badUiBak = QByteArrayLiteral("\x04\x05\x06ui-bak");
    const QByteArray badSessionMain = QByteArrayLiteral("\x07\x08session-main");
    const QByteArray badSessionBak = QByteArrayLiteral("\x09\x0asession-bak");
    WriteBytes(uiIni, badUiMain);
    WriteBytes(uiIni + QStringLiteral(".bak"), badUiBak);
    WriteBytes(sessionIni, badSessionMain);
    WriteBytes(sessionIni + QStringLiteral(".bak"), badSessionBak);
    DataMigrator::Run();
    {
        const QStringList uiCorrupt = FindByPattern(dir, QStringLiteral("ui.ini.corrupt-"));
        const QStringList uiBakCorrupt = FindByPattern(dir, QStringLiteral("ui.ini.bak.corrupt-"));
        const QStringList sessionCorrupt = FindByPattern(dir, QStringLiteral("session.ini.corrupt-"));
        const QStringList sessionBakCorrupt =
            FindByPattern(dir, QStringLiteral("session.ini.bak.corrupt-"));
        CHECK(uiCorrupt.size() == 1);
        CHECK(uiBakCorrupt.size() == 1);
        CHECK(sessionCorrupt.size() == 1);
        CHECK(sessionBakCorrupt.size() == 1);
        if (!uiCorrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(uiCorrupt.first())) == badUiMain);       // 现场保留
        if (!uiBakCorrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(uiBakCorrupt.first())) == badUiBak);
        if (!sessionCorrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(sessionCorrupt.first())) == badSessionMain);
        if (!sessionBakCorrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(sessionBakCorrupt.first())) == badSessionBak);
    }
    CHECK(!QFileInfo::exists(uiIni));
    CHECK(!QFileInfo::exists(sessionIni));
    CHECK(!QFileInfo::exists(uiIni + QStringLiteral(".bak")));
    CHECK(!QFileInfo::exists(sessionIni + QStringLiteral(".bak")));
    CHECK(!dir.exists(QStringLiteral("backup")));
    CHECK(DataMigrator::SchemaVersion() == 1);
    SessionStore::Load();   // 两份都坏：不崩溃、保持未登录
    CHECK(UserSession::Ref().loggedIn == false);
    CHECK(UserSession::Ref().avs.isEmpty());
    // 再启动一次：不重复隔离、不崩溃
    DataMigrator::Run();
    CHECK(FindByPattern(dir, QStringLiteral("ui.ini.corrupt-")).size() == 1);
    CHECK(FindByPattern(dir, QStringLiteral("session.ini.corrupt-")).size() == 1);

    // ---- 场景 7：UTF-16 BOM 迁移（ui.ini / session.ini 读取正确并写回 UTF-8）----
    CleanConfigDir(cfg);
    ResetUser();
    const QString uiU16Text = QStringLiteral(
        "[proxy]\nhttp3=true\napiLine=3\n[ui]\ntheme=dark_pink\n[user]\nnick=\u6D4B\u8BD5\u7528\u6237\n");
    const QString sessionU16Text = QStringLiteral(
        "[session]\nloggedIn=true\navs=utf16avs\nuid=77\nsignedToday=true\n"
        "[user]\nname=\u6D4B\u8BD5\u7528\u6237\ntitle=\u4E66\u53CB\ncoins=5\nlevel=2\nfavorites=9\n"
        "hideWords=\u6D4B\u8BD5\u8BCD, foo\n");
    WriteBytes(uiIni, Utf16BomBytes(uiU16Text, false));
    WriteBytes(sessionIni, Utf16BomBytes(sessionU16Text, false));
    const QByteArray uiU16Raw = ReadBytes(uiIni);
    const QByteArray sessionU16Raw = ReadBytes(sessionIni);
    CHECK(HasUtf16Bom(uiU16Raw));
    CHECK(HasUtf16Bom(sessionU16Raw));

    DataMigrator::Run();
    CHECK(!QFileInfo::exists(uiIni + QStringLiteral(".cfgwrite.lock")));
    // 升级前备份保留原始 UTF-16 字节（可回滚）
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v1/ui.ini"))) == uiU16Raw);
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v1/session.ini"))) == sessionU16Raw);
    // ui.ini 写回 UTF-8 且内容完整
    const QByteArray uiUtf8 = ReadBytes(uiIni);
    CHECK(!uiUtf8.isEmpty());
    CHECK(!HasUtf16Bom(uiUtf8));
    CHECK(!uiUtf8.contains('\0'));
    CHECK(uiUtf8.contains(QStringLiteral("theme=dark_pink").toUtf8()));
    CHECK(uiUtf8.contains(QStringLiteral("\u6D4B\u8BD5\u7528\u6237").toUtf8()));
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("proxy/http3On")).toBool() == true);
        CHECK(s.value(QStringLiteral("proxy/http3")).toBool() == true);
        CHECK(s.value(QStringLiteral("proxy/apiLine")).toInt() == 3);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("dark_pink"));
        CHECK(s.value(QStringLiteral("user/nick")).toString()
              == QStringLiteral("\u6D4B\u8BD5\u7528\u6237"));
    }
    // session.ini 同样写回 UTF-8，内容保留
    const QByteArray sessionUtf8 = ReadBytes(sessionIni);
    CHECK(!sessionUtf8.isEmpty());
    CHECK(!HasUtf16Bom(sessionUtf8));
    CHECK(!sessionUtf8.contains('\0'));
    CHECK(sessionUtf8.contains("avs=utf16avs"));
    CHECK(sessionUtf8.contains(QStringLiteral("\u6D4B\u8BD5\u7528\u6237").toUtf8()));
    // SessionStore 读取规范化后的登录态（含中文与屏蔽词）
    SessionStore::Load();
    {
        const UserState &u = UserSession::Ref();
        CHECK(u.loggedIn == true);
        CHECK(u.avs == QStringLiteral("utf16avs"));
        CHECK(u.uid == 77);
        CHECK(u.signedToday == true);
        CHECK(u.name == QStringLiteral("\u6D4B\u8BD5\u7528\u6237"));
        CHECK(u.title == QStringLiteral("\u4E66\u53CB"));
        CHECK(u.coins == 5);
        CHECK(u.level == 2);
        CHECK(u.favorites == 9);
        CHECK(u.hideWordList.contains(QStringLiteral("\u6D4B\u8BD5\u8BCD")));
        CHECK(u.hideWordList.contains(QStringLiteral("foo")));
    }
    // Save 回写仍是 UTF-8（不会退回 UTF-16），内容保留
    UserSession::Ref().name = QStringLiteral("\u4FDD\u5B58\u540E");
    SessionStore::Save();
    const QByteArray sessionSaved = ReadBytes(sessionIni);
    CHECK(!sessionSaved.isEmpty());
    CHECK(!HasUtf16Bom(sessionSaved));
    CHECK(sessionSaved.contains("avs=utf16avs"));
    CHECK(sessionSaved.contains(QStringLiteral("\u4FDD\u5B58\u540E").toUtf8()));
    CHECK(!HasUtf16Bom(ReadBytes(sessionIni + QStringLiteral(".bak"))));
    ResetUser();
    SessionStore::Load();
    CHECK(UserSession::Ref().loggedIn == true);
    CHECK(UserSession::Ref().avs == QStringLiteral("utf16avs"));
    CHECK(UserSession::Ref().name == QStringLiteral("\u4FDD\u5B58\u540E"));
    // 幂等：再跑 Run 不改任何字节
    const QByteArray uiStable = ReadBytes(uiIni);
    const QByteArray sessionStable = ReadBytes(sessionIni);
    DataMigrator::Run();
    CHECK(ReadBytes(uiIni) == uiStable);
    CHECK(ReadBytes(sessionIni) == sessionStable);

    // UTF-16BE BOM 同样识别并迁移
    CleanConfigDir(cfg);
    ResetUser();
    WriteBytes(uiIni, Utf16BomBytes(
                          QStringLiteral("[proxy]\nhttp3=true\n[ui]\ntheme=bige\n"), true));
    WriteBytes(sessionIni, Utf16BomBytes(
                               QStringLiteral("[session]\nloggedIn=true\navs=bebak\nuid=8\n"), true));
    const QByteArray uiBeRaw = ReadBytes(uiIni);
    DataMigrator::Run();
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v1/ui.ini"))) == uiBeRaw);
    const QByteArray uiBeAfter = ReadBytes(uiIni);
    CHECK(!HasUtf16Bom(uiBeAfter));
    CHECK(!uiBeAfter.contains('\0'));
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("bige"));
        CHECK(s.value(QStringLiteral("proxy/http3On")).toBool() == true);
    }
    ResetUser();
    SessionStore::Load();
    CHECK(UserSession::Ref().loggedIn == true);
    CHECK(UserSession::Ref().avs == QStringLiteral("bebak"));
    CHECK(UserSession::Ref().uid == 8);

    // schema 已是当前版本但仍是 UTF-16：Run 只做编码规范化（原字节进 backup/v2）
    CleanConfigDir(cfg);
    ResetUser();
    WriteBytes(uiIni, Utf16BomBytes(
                          QStringLiteral("[meta]\nschemaVersion=2\n[ui]\ntheme=v2u16\n"
                                         "[proxy]\nhttp3On=true\n"),
                          false));
    const QByteArray uiV2Raw = ReadBytes(uiIni);
    CHECK(DataMigrator::SchemaVersion() == 2);   // SchemaVersion 本身也要能读 UTF-16
    DataMigrator::Run();
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v2/ui.ini"))) == uiV2Raw);
    const QByteArray uiV2After = ReadBytes(uiIni);
    CHECK(!HasUtf16Bom(uiV2After));
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("v2u16"));
        CHECK(s.value(QStringLiteral("proxy/http3On")).toBool() == true);
    }
    DataMigrator::Run();
    CHECK(ReadBytes(uiIni) == uiV2After);        // 幂等

    // ---- 场景 8：迁移中断 / 半截文件 / 遗留临时文件 ----
    // 8a：迁移中途崩溃留下的半截主文件 + 完好 .bak + 遗留临时文件
    CleanConfigDir(cfg);
    ResetUser();
    const QByteArray bakV1 = QByteArrayLiteral(
        "[proxy]\nhttp3=true\napiLine=7\n[ui]\ntheme=from_bak\n");
    WriteBytes(uiIni + QStringLiteral(".bak"), bakV1);
    const QByteArray halfMain = QByteArrayLiteral("\x01\x02\x03\x04");
    WriteBytes(uiIni, halfMain);
    const QString orphanTemp = dir.filePath(QStringLiteral("ui.ini.a1b2c3"));
    WriteText(orphanTemp, QStringLiteral("[ui]\ntheme=half"));
    const QByteArray orphanRaw = ReadBytes(orphanTemp);
    DataMigrator::Run();
    {
        const QStringList corrupt = FindByPattern(dir, QStringLiteral("ui.ini.corrupt-"));
        CHECK(corrupt.size() == 1);
        if (!corrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(corrupt.first())) == halfMain);
    }
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("from_bak"));
        CHECK(s.value(QStringLiteral("proxy/http3On")).toBool() == true);
        CHECK(s.value(QStringLiteral("proxy/apiLine")).toInt() == 7);
    }
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v1/ui.ini"))) == bakV1);
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == bakV1);   // 备份仍在
    CHECK(QFileInfo::exists(orphanTemp));
    CHECK(ReadBytes(orphanTemp) == orphanRaw);   // 遗留临时文件不被误改/误删
    const QByteArray interruptedStable = ReadBytes(uiIni);
    DataMigrator::Run();
    CHECK(ReadBytes(uiIni) == interruptedStable);   // 再启动幂等

    // 8b：上次在"已备份、未迁移"时中断——重试不得覆盖第一次备份的原始字节
    CleanConfigDir(cfg);
    const QByteArray firstBackup = QByteArrayLiteral(
        "[proxy]\nhttp3=true\n[ui]\ntheme=first_backup_original\n");
    QDir().mkpath(dir.filePath(QStringLiteral("backup/v1")));
    WriteBytes(dir.filePath(QStringLiteral("backup/v1/ui.ini")), firstBackup);
    WriteText(uiIni, QStringLiteral("[proxy]\nhttp3=true\napiLine=3\n[ui]\ntheme=v1_now\n"));
    DataMigrator::Run();
    CHECK(ReadBytes(dir.filePath(QStringLiteral("backup/v1/ui.ini"))) == firstBackup);
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("v1_now"));
        CHECK(s.value(QStringLiteral("proxy/apiLine")).toInt() == 3);
    }

    // 8c：半截 UTF-16（奇数长度）主文件按损坏隔离，从 .bak 恢复并完成迁移
    CleanConfigDir(cfg);
    WriteText(uiIni + QStringLiteral(".bak"),
              QStringLiteral("[proxy]\nhttp3=true\n[ui]\ntheme=utf8bak\n"));
    const QByteArray u16Full =
        Utf16BomBytes(QStringLiteral("[ui]\ntheme=half_utf16\n"), false);
    const QByteArray u16Trunc = u16Full.left(9);
    CHECK(u16Trunc.size() % 2 == 1);
    WriteBytes(uiIni, u16Trunc);
    DataMigrator::Run();
    {
        const QStringList corrupt = FindByPattern(dir, QStringLiteral("ui.ini.corrupt-"));
        CHECK(corrupt.size() == 1);
        if (!corrupt.isEmpty())
            CHECK(ReadBytes(dir.filePath(corrupt.first())) == u16Trunc);
    }
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("meta/schemaVersion")).toInt() == 2);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("utf8bak"));
    }

    // ---- 场景 9：ImportData 边界（空目录 / 半截坏文件 / 部分成功 / 不抹 session.ini）----
    // 说明：导出格式是目录内的 ini 文件（不是 zip，见 data_migrator.h 设计说明），
    // 因此"截断"用半截 ini / 空文件 / 垃圾字节覆盖。
    CleanConfigDir(cfg);
    WriteText(uiIni, QStringLiteral("[ui]\ntheme=import_old\n"));
    WriteText(sessionIni, QStringLiteral("[session]\nloggedIn=true\navs=keepme\n[user]\nname=old\n"));
    WriteText(uiIni + QStringLiteral(".bak"), QStringLiteral("[ui]\ntheme=ui_old_bak\n"));
    WriteText(sessionIni + QStringLiteral(".bak"),
              QStringLiteral("[session]\nloggedIn=true\navs=session_old_bak\n"));
    const QByteArray uiImportBefore = ReadBytes(uiIni);
    const QByteArray sessionImportBefore = ReadBytes(sessionIni);
    const QByteArray uiBakImportBefore = ReadBytes(uiIni + QStringLiteral(".bak"));
    const QByteArray sessionBakImportBefore = ReadBytes(sessionIni + QStringLiteral(".bak"));

    // 9a 空目录 / 不存在的目录：报错且现有配置与 .bak 逐字节不变
    QTemporaryDir emptySrc(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-emptysrc-XXXXXX")));
    CHECK(!DataMigrator::ImportData(emptySrc.path()).isEmpty());
    CHECK(!DataMigrator::ImportData(QDir(emptySrc.path()).filePath(QStringLiteral("nope")))
               .isEmpty());
    CHECK(ReadBytes(uiIni) == uiImportBefore);
    CHECK(ReadBytes(sessionIni) == sessionImportBefore);
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == uiBakImportBefore);
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == sessionBakImportBefore);

    // 9b 半截 / 垃圾来源：拒绝导入，现有配置与 .bak 逐字节不变
    QTemporaryDir badSrc(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-badsrc-XXXXXX")));
    WriteBytes(QDir(badSrc.path()).filePath(QStringLiteral("ui.ini")),
               QByteArrayLiteral("[ui]\ntheme"));   // 半截：解析出零个键
    WriteBytes(QDir(badSrc.path()).filePath(QStringLiteral("session.ini")),
               QByteArrayLiteral("\x01\x02trunc"));
    CHECK(!DataMigrator::ImportData(badSrc.path()).isEmpty());
    CHECK(ReadBytes(uiIni) == uiImportBefore);
    CHECK(ReadBytes(sessionIni) == sessionImportBefore);
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == uiBakImportBefore);
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == sessionBakImportBefore);

    // 9c 空文件来源：同样拒绝，不覆盖
    QTemporaryDir blankSrc(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-blanksrc-XXXXXX")));
    WriteBytes(QDir(blankSrc.path()).filePath(QStringLiteral("ui.ini")), QByteArray());
    WriteBytes(QDir(blankSrc.path()).filePath(QStringLiteral("session.ini")), QByteArray());
    CHECK(!DataMigrator::ImportData(blankSrc.path()).isEmpty());
    CHECK(ReadBytes(uiIni) == uiImportBefore);
    CHECK(ReadBytes(sessionIni) == sessionImportBefore);

    // 9d 历史缺陷回归（旧实现 remove(dst)->copy 会在 copy 失败时抹掉 session.ini）：
    //    来源 session.ini 不可读（同名目录）时，目标 session.ini 必须原样保留。
    QTemporaryDir unreadableSrc(
        QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-unreadablesrc-XXXXXX")));
    CHECK(QDir().mkpath(QDir(unreadableSrc.path()).filePath(QStringLiteral("session.ini"))));
    CHECK(!DataMigrator::ImportData(unreadableSrc.path()).isEmpty());
    CHECK(QFileInfo::exists(sessionIni));                          // 没被抹成不存在
    CHECK(ReadBytes(sessionIni) == sessionImportBefore);           // 原字节完整
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == sessionBakImportBefore);
    CHECK(ReadBytes(uiIni) == uiImportBefore);

    // 9e 部分成功：只提供 session.ini -> 只更新 session，ui 原样不动
    QTemporaryDir onlySessionSrc(
        QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-onlysession-XXXXXX")));
    WriteText(QDir(onlySessionSrc.path()).filePath(QStringLiteral("session.ini")),
              QStringLiteral("[session]\nloggedIn=true\navs=imported_one\n[user]\nname=new\n"));
    CHECK(DataMigrator::ImportData(onlySessionSrc.path()).isEmpty());
    const QByteArray sessionImported = ReadBytes(sessionIni);
    CHECK(sessionImported.contains("avs=imported_one"));
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == sessionImportBefore);  // 旧现场进 .bak
    CHECK(ReadBytes(uiIni) == uiImportBefore);
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == uiBakImportBefore);

    // 9f 部分成功：合法 ui.ini + 坏 session.ini -> ui 导入成功、坏来源不覆盖 session
    QTemporaryDir partialSrc(
        QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-partialsrc-XXXXXX")));
    WriteText(QDir(partialSrc.path()).filePath(QStringLiteral("ui.ini")),
              QStringLiteral("[ui]\ntheme=imported_ui\n"));
    WriteBytes(QDir(partialSrc.path()).filePath(QStringLiteral("session.ini")),
               QByteArrayLiteral("[session]\nloggedIn"));   // 半截零键坏文件
    CHECK(DataMigrator::ImportData(partialSrc.path()).isEmpty());   // 至少一份成功即整体成功
    CHECK(ReadBytes(uiIni).contains("theme=imported_ui"));
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == uiImportBefore);   // ui 旧现场滚动
    CHECK(ReadBytes(sessionIni) == sessionImported);                      // 坏来源不碰目标
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == sessionImportBefore);

    // 9g UTF-16 BOM 来源：导入时规范化为 UTF-8（内容保留），旧现场进 .bak
    QTemporaryDir u16Src(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-migr-u16src-XXXXXX")));
    WriteBytes(QDir(u16Src.path()).filePath(QStringLiteral("ui.ini")),
               Utf16BomBytes(QStringLiteral("[ui]\ntheme=utf16_import\n"), false));
    const QByteArray uiBeforeU16Import = ReadBytes(uiIni);
    CHECK(DataMigrator::ImportData(u16Src.path()).isEmpty());
    const QByteArray uiImportedU16 = ReadBytes(uiIni);
    CHECK(!HasUtf16Bom(uiImportedU16));
    CHECK(!uiImportedU16.contains('\0'));
    CHECK(uiImportedU16.contains("theme=utf16_import"));
    CHECK(ReadBytes(uiIni + QStringLiteral(".bak")) == uiBeforeU16Import);
    {
        QSettings s(uiIni, QSettings::IniFormat);
        CHECK(s.status() == QSettings::NoError);
        CHECK(s.value(QStringLiteral("ui/theme")).toString() == QStringLiteral("utf16_import"));
    }

    // ---- 场景 10：SessionStore 的 .bak 回退与恢复 ----
    CleanConfigDir(cfg);
    ResetUser();
    const QByteArray corruptSessionMain = QByteArrayLiteral("\x01\x02\x03garbage");
    WriteBytes(sessionIni, corruptSessionMain);
    WriteText(sessionIni + QStringLiteral(".bak"),
              QStringLiteral("[session]\nloggedIn=true\navs=goodbak\nuid=42\n"
                             "[user]\nname=bakuser\nhideWords=foo, bar\n"));
    SessionStore::Load();
    {
        const UserState &u = UserSession::Ref();
        CHECK(u.loggedIn == true);
        CHECK(u.avs == QStringLiteral("goodbak"));
        CHECK(u.uid == 42);
        CHECK(u.name == QStringLiteral("bakuser"));
        CHECK(u.hideWordList.contains(QStringLiteral("foo")));
        CHECK(u.hideWordList.contains(QStringLiteral("bar")));
    }
    CHECK(ReadBytes(sessionIni) == corruptSessionMain);   // Load 只读，不动磁盘
    // 接着启动迁移：坏主文件隔离，从 .bak 恢复好数据并落盘
    DataMigrator::Run();
    {
        const QStringList corruptSession = FindByPattern(dir, QStringLiteral("session.ini.corrupt-"));
        CHECK(corruptSession.size() == 1);
        if (!corruptSession.isEmpty())
            CHECK(ReadBytes(dir.filePath(corruptSession.first())) == corruptSessionMain);
    }
    CHECK(ReadBytes(sessionIni).contains("avs=goodbak"));
    // 删掉 .bak 后仍能恢复：证明好数据已回到主文件，而不是每次靠 .bak
    QFile::remove(sessionIni + QStringLiteral(".bak"));
    ResetUser();
    SessionStore::Load();
    CHECK(UserSession::Ref().loggedIn == true);
    CHECK(UserSession::Ref().avs == QStringLiteral("goodbak"));
    CHECK(UserSession::Ref().uid == 42);
    // 恢复后的主文件上 Save 正常并滚动 .bak
    UserSession::Ref().name = QStringLiteral("saved_after_restore");
    SessionStore::Save();
    CHECK(ReadBytes(sessionIni).contains("name=saved_after_restore"));
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")).contains("avs=goodbak"));

    // 主文件缺失、.bak 完好：Load 直接回退 .bak
    CleanConfigDir(cfg);
    ResetUser();
    WriteText(sessionIni + QStringLiteral(".bak"),
              QStringLiteral("[session]\nloggedIn=true\navs=bakonly\nuid=9\n"
                             "[user]\nname=bakonlyuser\n"));
    SessionStore::Load();
    CHECK(UserSession::Ref().loggedIn == true);
    CHECK(UserSession::Ref().avs == QStringLiteral("bakonly"));
    CHECK(UserSession::Ref().uid == 9);
    CHECK(UserSession::Ref().name == QStringLiteral("bakonlyuser"));

    // 主文件与 .bak 都坏：Load 不崩溃、保持未登录、不删现场
    CleanConfigDir(cfg);
    ResetUser();
    const QByteArray badBak2 = QByteArrayLiteral("\x05\x06\x07garbage2");
    WriteBytes(sessionIni, corruptSessionMain);
    WriteBytes(sessionIni + QStringLiteral(".bak"), badBak2);
    SessionStore::Load();
    CHECK(UserSession::Ref().loggedIn == false);
    CHECK(UserSession::Ref().avs.isEmpty());
    CHECK(ReadBytes(sessionIni) == corruptSessionMain);
    CHECK(ReadBytes(sessionIni + QStringLiteral(".bak")) == badBak2);

    // ---- 汇总 ----
    if (g_fail == 0) {
        std::printf("host_test_data_migrator: ALL PASS\n");
        std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
        return 0;
    }
    std::printf("host_test_data_migrator: %d FAILURE(S)\n", g_fail);
    std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
    return 1;
}
