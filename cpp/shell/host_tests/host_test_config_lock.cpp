// 配置写入锁（ConfigLock）宿主测试。
//
// 覆盖：
//   1. Guard 基本互斥 / 释放后可再次获取；
//   2. 两个线程同时写 ui.ini 各 100 次：最终 ini 可解析、键值完整、无丢键；
//   3. 两个进程同时写 ui.ini 各 100 次：锁竞争至少一次写失败，最终文件仍完整；
//   4. 持锁期间 UiPrefs / SearchHistory / CachePath 的写入口必须失败且不改文件；
//   5. 进程崩溃留下的 .lock 可被下一次 Guard 回收（进程退出后可再次获取）。
//
// 配置目录全部用 JM_UI_CONFIG 隔离到临时目录，不碰真实 ui.ini。
// 退出码 0 = 全 PASS。
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "../ui/app_paths.h"
#include "../ui/cache_path.h"
#include "../ui/config_lock.h"
#include "../ui/search_history.h"
#include "../ui/ui_prefs.h"

static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                            \
        }                                                                        \
    } while (0)

namespace {

constexpr int kWrites = 100;
constexpr int kPayloadChars = 700;

QString Payload(const QString &id, int seq)
{
    return QStringLiteral("%1-%2-").arg(id).arg(seq)
        + QString(kPayloadChars, QLatin1Char('x'));
}

struct Stats {
    std::atomic<int> ok{0};
    std::atomic<int> lockedOut{0};
    std::atomic<int> errors{0};
};

void WriteLoop(const QString &iniPath, const QString &id, int count, int holdFirstMs,
               Stats *stats)
{
    for (int i = 0; i < count; ++i) {
        ConfigLock::Guard guard(iniPath);
        if (!guard.isLocked()) {
            ++stats->lockedOut;
            continue;
        }
        // 第一次故意持锁更久，制造确定性的锁竞争（另一个写者 200ms 超时）。
        const int hold = (i == 0 && holdFirstMs > 0) ? holdFirstMs : 2;
        std::this_thread::sleep_for(std::chrono::milliseconds(hold));

        QSettings s(iniPath, QSettings::IniFormat);
        s.setValue(QStringLiteral("stress/%1_%2").arg(id).arg(i), Payload(id, i));
        s.sync();
        if (s.status() == QSettings::NoError)
            ++stats->ok;
        else
            ++stats->errors;
    }
}

QByteArray ReadBytes(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

bool ValidEntry(const QString &key, const QString &value)
{
    if (!key.startsWith(QStringLiteral("stress/")))
        return false;
    const QString tail = key.mid(int(std::strlen("stress/")));
    const int us = tail.indexOf(QLatin1Char('_'));
    if (us <= 0)
        return false;
    bool ok = false;
    const int seq = tail.mid(us + 1).toInt(&ok);
    if (!ok)
        return false;
    return value == Payload(tail.left(us), seq);
}

// 返回通过校验的键数；bad 记录解析失败/值不完整的键数。
int ValidateIni(const QString &iniPath, int *total, int *bad)
{
    QSettings s(iniPath, QSettings::IniFormat);
    const QStringList keys = s.allKeys();   // 触发真实解析
    *total = keys.size();
    *bad = 0;
    if (s.status() != QSettings::NoError)
        return 0;
    int good = 0;
    for (const QString &key : keys) {
        if (ValidEntry(key, s.value(key).toString()))
            ++good;
        else
            ++*bad;
    }
    return good;
}

bool HasCorruptSibling(const QString &dir)
{
    return !QDir(dir).entryList({QStringLiteral("*.corrupt-*")}, QDir::Files).isEmpty();
}

// ---------- 子进程模式 ----------

int RunWriterProcess(int argc, char **argv)
{
    // exe --writer <dir> <id> <holdFirstMs> <count> <gatePath>
    if (argc < 7) {
        std::fprintf(stderr, "writer: bad arguments\n");
        return 2;
    }
    const QString dir = QString::fromLocal8Bit(argv[2]);
    const QString id = QString::fromLocal8Bit(argv[3]);
    const int holdFirst = QString::fromLocal8Bit(argv[4]).toInt();
    const int count = QString::fromLocal8Bit(argv[5]).toInt();
    const QString gate = QString::fromLocal8Bit(argv[6]);
    Q_UNUSED(argc);

    qputenv("JM_UI_CONFIG", dir.toUtf8());
    QDir().mkpath(dir);
    const QString ini = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (ini.isEmpty()) {
        std::fprintf(stderr, "writer: no config path\n");
        return 3;
    }

    // 父进程在两个孩子都启动后才创建 gate，保证两边同时开始抢锁。
    for (int i = 0; i < 1500 && !QFileInfo::exists(gate); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));

    Stats stats;
    WriteLoop(ini, id, count, holdFirst, &stats);
    std::printf("WRITER id=%s ok=%d lockedOut=%d errors=%d\n", qPrintable(id),
                stats.ok.load(), stats.lockedOut.load(), stats.errors.load());
    std::fflush(stdout);
    return 0;
}

int RunCrashLockProcess(int argc, char **argv)
{
    // exe --crash-lock <dir>
    if (argc < 3) {
        std::fprintf(stderr, "crash-lock: bad arguments\n");
        return 2;
    }
    const QString dir = QString::fromLocal8Bit(argv[2]);
    qputenv("JM_UI_CONFIG", dir.toUtf8());
    QDir().mkpath(dir);
    const QString ini = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (ini.isEmpty())
        return 3;
    auto *guard = new ConfigLock::Guard(ini);
    if (!guard->isLocked())
        return 4;
    std::printf("LOCKED\n");
    std::fflush(stdout);
    std::_Exit(0);   // 不跑析构：模拟进程崩溃，.lock 留在磁盘上
}

struct WriterReport {
    int ok = -1;
    int lockedOut = -1;
    int errors = -1;
};

WriterReport ParseWriterReport(const QByteArray &out)
{
    WriterReport r;
    const QStringList lines = QString::fromUtf8(out).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (!line.startsWith(QStringLiteral("WRITER ")))
            continue;
        const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString &p : parts) {
            if (p.startsWith(QStringLiteral("ok=")))
                r.ok = p.mid(3).toInt();
            else if (p.startsWith(QStringLiteral("lockedOut=")))
                r.lockedOut = p.mid(10).toInt();
            else if (p.startsWith(QStringLiteral("errors=")))
                r.errors = p.mid(7).toInt();
        }
    }
    return r;
}

}  // namespace

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_config_lock"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    if (argc >= 2 && std::strcmp(argv[1], "--writer") == 0)
        return RunWriterProcess(argc, argv);
    if (argc >= 2 && std::strcmp(argv[1], "--crash-lock") == 0)
        return RunCrashLockProcess(argc, argv);

    QTemporaryDir tmp(QDir(QCoreApplication::applicationDirPath())
                          .filePath(QStringLiteral("tmp-lock-XXXXXX")));
    if (!tmp.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp dir\n");
        return 2;
    }

    // ---------------- 1. Guard 基本互斥 / 释放后可重获 ----------------
    std::printf("== ConfigLock Guard ==\n");
    const QString basicIni = QDir(tmp.filePath(QStringLiteral("basic")))
                                 .filePath(QStringLiteral("ui.ini"));
    QDir().mkpath(QFileInfo(basicIni).absolutePath());
    {
        ConfigLock::Guard first(basicIni);
        CHECK(first.isLocked());
        CHECK(QFileInfo::exists(ConfigLock::Guard::LockPathFor(basicIni)));
        ConfigLock::Guard second(basicIni);
        CHECK(!second.isLocked());   // 同线程第二次也必须失败
    }
    CHECK(!QFileInfo::exists(ConfigLock::Guard::LockPathFor(basicIni)));
    {
        ConfigLock::Guard again(basicIni);
        CHECK(again.isLocked());     // 释放后（模拟进程退出）可再次获取
    }

    // ---------------- 2. 持锁期间写入口必须失败且不改文件 ----------------
    std::printf("== 持锁时的真实写入口 ==\n");
    const QString cfgDir = tmp.filePath(QStringLiteral("cfg"));
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    QDir().mkpath(cfgDir);
    const QString ini = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    CHECK(!ini.isEmpty());

    UiPrefs::Set(QStringLiteral("theme"), QStringLiteral("light"));
    CHECK(UiPrefs::GetString(QStringLiteral("theme")) == QStringLiteral("light"));
    const QByteArray before = ReadBytes(ini);

    {
        ConfigLock::Guard held(ini);
        CHECK(held.isLocked());

        UiPrefs::Set(QStringLiteral("theme"), QStringLiteral("dark"));   // void：只能日志
        CHECK(UiPrefs::GetString(QStringLiteral("theme")) == QStringLiteral("light"));

        CHECK(!SearchHistory::Add(QStringLiteral("locked-out")));
        CHECK(SearchHistory::Items().isEmpty());

        const QString cacheCandidate = tmp.filePath(QStringLiteral("cache-candidate"));
        QDir().mkpath(cacheCandidate);
        CHECK(!CachePath::SetRoot(cacheCandidate));
        CHECK(CachePath::Root() != cacheCandidate);
    }
    CHECK(ReadBytes(ini) == before);   // 三次失败写都不能留下任何字节改动

    UiPrefs::Set(QStringLiteral("theme"), QStringLiteral("dark"));       // 解锁后恢复可写
    CHECK(UiPrefs::GetString(QStringLiteral("theme")) == QStringLiteral("dark"));

    // ---------------- 3. 两线程各写 100 次 ----------------
    std::printf("== 两线程 x %d 次 ==\n", kWrites);
    const QString threadIni = QDir(tmp.filePath(QStringLiteral("thread")))
                                  .filePath(QStringLiteral("ui.ini"));
    QDir().mkpath(QFileInfo(threadIni).absolutePath());
    Stats ta;
    Stats tb;
    {
        std::thread t1(WriteLoop, threadIni, QStringLiteral("A"), kWrites, 0, &ta);
        std::thread t2(WriteLoop, threadIni, QStringLiteral("B"), kWrites, 0, &tb);
        t1.join();
        t2.join();
    }
    CHECK(ta.errors.load() == 0);
    CHECK(tb.errors.load() == 0);
    CHECK(ta.ok.load() + tb.ok.load() == 2 * kWrites);   // 200ms 超时足够短持锁排队
    int threadTotal = 0;
    int threadBad = 0;
    const int threadGood = ValidateIni(threadIni, &threadTotal, &threadBad);
    CHECK(threadBad == 0);
    CHECK(threadTotal == ta.ok.load() + tb.ok.load());
    CHECK(threadGood == threadTotal);
    CHECK(!HasCorruptSibling(QDir(threadIni).absolutePath()));
    {
        const QByteArray raw = ReadBytes(threadIni);
        CHECK(!raw.isEmpty());
        CHECK(!raw.contains('\0'));
        CHECK(raw.endsWith('\n'));
    }

    // ---------------- 4. 两进程各写 100 次（锁竞争必须失败） ----------------
    std::printf("== 两进程 x %d 次 ==\n", kWrites);
    const QString procDir = tmp.filePath(QStringLiteral("proc"));
    QDir().mkpath(procDir);
    const QString procIni = QDir(procDir).filePath(QStringLiteral("ui.ini"));
    const QString gate = QDir(procDir).filePath(QStringLiteral("gate"));

    const QString self = QCoreApplication::applicationFilePath();
    QProcess pa;
    QProcess pb;
    pa.start(self, {QStringLiteral("--writer"), procDir, QStringLiteral("A"),
                    QStringLiteral("1200"), QString::number(kWrites), gate});
    pb.start(self, {QStringLiteral("--writer"), procDir, QStringLiteral("B"),
                    QStringLiteral("0"), QString::number(kWrites), gate});
    CHECK(pa.waitForStarted(15000));
    CHECK(pb.waitForStarted(15000));
    {
        QFile f(gate);   // 两个孩子都已启动：放行
        CHECK(f.open(QIODevice::WriteOnly));
        f.write("go");
    }
    CHECK(pa.waitForFinished(180000));
    CHECK(pb.waitForFinished(180000));
    CHECK(pa.exitStatus() == QProcess::NormalExit && pa.exitCode() == 0);
    CHECK(pb.exitStatus() == QProcess::NormalExit && pb.exitCode() == 0);

    const WriterReport ra = ParseWriterReport(pa.readAllStandardOutput());
    const WriterReport rb = ParseWriterReport(pb.readAllStandardOutput());
    std::printf("writer A: ok=%d lockedOut=%d errors=%d\n", ra.ok, ra.lockedOut, ra.errors);
    std::printf("writer B: ok=%d lockedOut=%d errors=%d\n", rb.ok, rb.lockedOut, rb.errors);
    CHECK(ra.ok >= 0 && ra.lockedOut >= 0 && ra.errors >= 0);
    CHECK(rb.ok >= 0 && rb.lockedOut >= 0 && rb.errors >= 0);
    CHECK(ra.errors == 0 && rb.errors == 0);
    // A 首次持锁 1200ms，B 的 tryLock(200ms) 必然至少失败一次。
    CHECK(ra.lockedOut + rb.lockedOut >= 1);
    CHECK(ra.ok + rb.ok >= 1);
    CHECK(ra.ok + ra.lockedOut + ra.errors == kWrites);
    CHECK(rb.ok + rb.lockedOut + rb.errors == kWrites);

    int procTotal = 0;
    int procBad = 0;
    const int procGood = ValidateIni(procIni, &procTotal, &procBad);
    CHECK(procBad == 0);
    CHECK(procTotal == ra.ok + rb.ok);   // 每个成功写入恰好一个键，失败的不留半截键
    CHECK(procGood == procTotal);
    CHECK(!HasCorruptSibling(procDir));
    {
        const QByteArray raw = ReadBytes(procIni);
        CHECK(!raw.isEmpty());
        CHECK(!raw.contains('\0'));
        CHECK(raw.endsWith('\n'));
    }
    // 两个进程都正常退出：锁文件必须已被清理，且可以再次获取。
    CHECK(!QFileInfo::exists(ConfigLock::Guard::LockPathFor(procIni)));
    {
        ConfigLock::Guard afterProcs(procIni);
        CHECK(afterProcs.isLocked());
    }

    // ---------------- 5. 崩溃遗留锁可回收 ----------------
    std::printf("== 崩溃遗留锁 ==\n");
    const QString crashDir = tmp.filePath(QStringLiteral("crash"));
    QDir().mkpath(crashDir);
    const QString crashIni = QDir(crashDir).filePath(QStringLiteral("ui.ini"));
    {
        QProcess pc;
        pc.start(self, {QStringLiteral("--crash-lock"), crashDir});
        CHECK(pc.waitForStarted(15000));
        CHECK(pc.waitForFinished(30000));
        CHECK(pc.exitStatus() == QProcess::NormalExit && pc.exitCode() == 0);
    }
    CHECK(QFileInfo::exists(ConfigLock::Guard::LockPathFor(crashIni)));   // _Exit 未解锁
    {
        ConfigLock::Guard recover(crashIni);
        CHECK(recover.isLocked());   // 死进程的锁按 PID 判定为陈旧并回收
    }

    std::printf(g_fail == 0 ? "\nhost_test_config_lock: ALL PASS\n"
                            : "\nhost_test_config_lock: %d FAILURE(S)\n",
                g_fail);
    return g_fail == 0 ? 0 : 1;
}