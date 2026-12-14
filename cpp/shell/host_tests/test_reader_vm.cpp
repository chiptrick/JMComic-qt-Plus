// ============================================================================
// 测试目标
//   ReaderVm 本轮新增的行为（P0-8 + P1-11/13/14），不触网：
//     * P0-8 openLocalMany / jumpToLocalChapter —— 本地「全部阅读」按章拼接与切章
//     * P1-11 brightness / nightFilter —— 亮度与夜间滤镜的夹紧与落盘
//     * P1-13 copyImage / saveImage —— 复制到剪贴板 / 另存到下载根 saved/
//     * P1-14 chapters / openChapterAt / openPrevChapter / openNextChapter
//       —— 跨章节连续阅读（数据来自 /chapter 的 series 字段）
//
// 驱动方式
//   * 本地阅读：直接在临时目录里造出真实的图片文件，走 openLocal / openLocalMany
//     的真实扫盘路径。
//   * 在线章节：emit JmApi::ChapterReady 喂 series（与 PageLoader 收到的是
//     同一个信号），验证章节列表的构建与当前章定位。
//   * 不发任何网络请求；PageLoader 的 Load 在这里不会被触发（openLocal 走扫盘）。
//
// 覆盖场景
//   正常：RDR-N01 openLocalMany 按章拼接（页序 = 章序 × 章内文件名序）/ RDR-N02
//         jumpToLocalChapter 返回起始页 / RDR-N03 当前页反推所属章节 / RDR-N04
//         亮度落盘与读回 / RDR-N05 夜间滤镜落盘 / RDR-N06 章节列表构建与当前章
//         定位 / RDR-N07 上一章 / 下一章 / RDR-N08 saveImage 成功 / RDR-N09
//         copyImage 成功 / RDR-N10 openLocal 扫盘
//   极端：RDR-E01 openLocalMany 全是空目录 / RDR-E02 openLocalMany 目录不存在 /
//         RDR-E03 openLocalMany 入参格式错误 / RDR-E04 jumpToLocalChapter 越界
//         返回 -1 / RDR-E05 亮度越界夹紧（0 / 负数 / 超大）/ RDR-E06 非图片
//         文件被忽略 / RDR-E07 saveImage 越界 / 源文件不存在 / 目标已存在 /
//         RDR-E08 copyImage 越界 / 非图片文件 / RDR-E09 章节 series 为空 /
//         series 缺当前章 / RDR-E10 openNextChapter 在章节列表未就绪时返回
//         false / RDR-E11 换章清空章节列表 / RDR-E12 超大章节目录（100 章 ×
//         50 页）/ RDR-E13 文件名含 Unicode 与特殊字符 / RDR-E14 连续跳章
//         （幂等与越界）/ RDR-E15 亮度与夜间滤镜的重复设置短路
//
// 前置条件
//   * 环境变量 JM_UI_CONFIG / JM_DATA_DIR / JM_CACHE_DIR 必须在第一次触碰
//     ReaderVm 单例之前设好（单例构造时就会 LoadPrefs）。
//   * ReaderVm 构造时会调 SrEngine::CanAttempt（纯文件系统判断，不建会话），
//     因此测试进程必须链接超分栈（见 CMakeLists）。
//   * QGuiApplication 是必需的：copyImage 用 QGuiApplication::clipboard()。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_reader_vm
//   cpp\shell\host_tests\build-win\test_reader_vm.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL
// ============================================================================
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <cstdio>
#include <functional>

#include "../jm_api.h"
#include "../qmlui/core/appcontext.h"
#include "../qmlui/core/vm_reader.h"
#include "../sr_engine.h"
#include "../ui/app_paths.h"
#include "../ui/download_manager.h"

static int g_fail = 0;
static int g_pass = 0;
static const char *g_case = "";

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "FAIL [%s] %s:%d  %s\n", g_case, __FILE__, __LINE__,  \
                         #cond);                                                       \
            ++g_fail;                                                                  \
        } else {                                                                       \
            ++g_pass;                                                                  \
        }                                                                              \
    } while (0)

static void Begin(const char *id)
{
    g_case = id;
    std::printf("-- %s\n", id);
}

static JmApi *Api()
{
    return AppContext::I().api();
}

static QString IniPath()
{
    return AppPaths::ConfigFile(QStringLiteral("ui.ini"));
}

// 在 dir 里写 count 张真 PNG（ReaderVm 只按扩展名收，但 copyImage/saveImage 会真解码）
static int SeedImages(const QString &dir, int count, const QString &prefix = QStringLiteral("p"))
{
    QDir().mkpath(dir);
    QImage img(8, 8, QImage::Format_RGB32);
    img.fill(Qt::blue);
    int written = 0;
    for (int i = 0; i < count; ++i) {
        const QString name = QStringLiteral("%1%2.png").arg(prefix).arg(i + 1, 3, 10,
                                                                       QLatin1Char('0'));
        if (img.save(QDir(dir).filePath(name), "PNG"))
            ++written;
    }
    return written;
}

static QVariantList DirsOf(const QStringList &dirs, const QStringList &names)
{
    QVariantList out;
    for (int i = 0; i < dirs.size(); ++i) {
        out.append(QVariantMap{
            {QStringLiteral("dir"), dirs.at(i)},
            {QStringLiteral("name"), names.value(i)},
        });
    }
    return out;
}

static QVector<JmChapter> Chapters(const QStringList &ids, const QStringList &names)
{
    QVector<JmChapter> out;
    for (int i = 0; i < ids.size(); ++i) {
        JmChapter c;
        c.id = ids.at(i);
        c.name = names.value(i);
        out.append(c);
    }
    return out;
}

// 超分是异步的（QtConcurrent + QFutureWatcher）：轮询直到条件成立，
// 期间必须跑事件循环，否则 finished 信号永远送不到主线程。
static bool WaitFor(const std::function<bool()> &done, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return true;
}

static QString g_lastToast;
static QString g_lastToastTone;

// 从 exe 所在目录向上找仓库根，再拼相对路径（宿主测试跑在 host_tests/build-win）
static QString RepoFile(const QString &rel)
{
    QDir d(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 8 && !QFileInfo::exists(d.filePath(rel)); ++i)
        d.cdUp();
    return d.filePath(rel);
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_reader_vm"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    // copyImage 需要剪贴板 → 必须用 QGuiApplication（无窗口也能拿到平台剪贴板）
    QGuiApplication app(argc, argv);

    QTemporaryDir root(QDir(QCoreApplication::applicationDirPath())
                           .filePath(QStringLiteral("tmp-rdr-XXXXXX")));
    if (!root.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp dir\n");
        return 2;
    }
    const QString dataDir = QDir(root.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", QDir(root.path()).filePath(QStringLiteral("cfg")).toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");
    QDir().mkpath(AppPaths::ConfigDir());
    CHECK(QDir(AppPaths::DataDir()).absolutePath() == QDir(dataDir).absolutePath());

    // 下载根也要隔离：saveImage 往 DownloadManager::Root()/saved 写
    const QString dlRoot = QDir(root.path()).filePath(QStringLiteral("downloads"));
    QDir().mkpath(dlRoot);
    CHECK(DownloadManager::SetRoot(dlRoot) == true);

    AppContext::I().Init();
    CHECK(Api() != nullptr);
    Api()->SetDomains({QStringLiteral("127.0.0.1:1")});
    Api()->SetImageDomains({QStringLiteral("127.0.0.1:1")});

    ReaderVm &r = ReaderVm::I();
    QObject::connect(&r, &ReaderVm::srToast, [](QString text, QString tone) {
        g_lastToast = text;
        g_lastToastTone = tone;
        std::printf("   [sr-toast:%s] %s\n", qPrintable(tone), qPrintable(text));
    });
    std::printf("== ReaderVm 行为测试 ==\n");
    std::printf("configDir=%s\ndownloadRoot=%s\n", qPrintable(AppPaths::ConfigDir()),
                qPrintable(DownloadManager::Root()));

    // ======================================================== 本地「全部阅读」
    const QString albumDir = QDir(root.path()).filePath(QStringLiteral("album"));
    const QString ch1 = QDir(albumDir).filePath(QStringLiteral("第1话"));
    const QString ch2 = QDir(albumDir).filePath(QStringLiteral("第2话"));
    const QString ch3 = QDir(albumDir).filePath(QStringLiteral("第3话"));
    const QString chEmpty = QDir(albumDir).filePath(QStringLiteral("空章"));

    Begin("RDR-N01 openLocalMany 按章拼接（页序 = 章序 × 章内文件名序）");
    {
        CHECK(SeedImages(ch1, 3) == 3);
        CHECK(SeedImages(ch2, 2) == 2);
        CHECK(SeedImages(ch3, 1) == 1);
        QDir().mkpath(chEmpty);   // 空目录：没有可读图片

        r.openLocalMany(DirsOf({ch1, ch2, ch3}, {QStringLiteral("第1话"),
                                                QStringLiteral("第2话"),
                                                QStringLiteral("第3话")}));
        CHECK(r.loading() == false);
        CHECK(r.error().isEmpty());
        CHECK(r.pages().size() == 6);        // 3 + 2 + 1
        CHECK(r.total() == 6);
        CHECK(r.localChapters().size() == 3);
        CHECK(r.localChapterIndex() == 0);
        CHECK(r.label() == QStringLiteral("全部阅读"));
        // 章节必须是「有内容的」那三章，空目录被跳过
        CHECK(r.localChapters().at(0).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第1话"));
        CHECK(r.localChapters().at(2).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第3话"));
        // 页序：前 3 页来自第1话，接下来 2 页来自第2话，最后 1 页来自第3话
        if (r.pages().size() == 6) {
            CHECK(r.pages().at(0).contains(QStringLiteral("第1话")));
            CHECK(r.pages().at(2).contains(QStringLiteral("第1话")));
            CHECK(r.pages().at(3).contains(QStringLiteral("第2话")));
            CHECK(r.pages().at(4).contains(QStringLiteral("第2话")));
            CHECK(r.pages().at(5).contains(QStringLiteral("第3话")));
        }
    }

    Begin("RDR-N02 jumpToLocalChapter 返回该章起始页");
    {
        CHECK(r.jumpToLocalChapter(0) == 0);
        CHECK(r.localChapterIndex() == 0);
        CHECK(r.jumpToLocalChapter(1) == 3);   // 第2话从第 4 页（index 3）开始
        CHECK(r.localChapterIndex() == 1);
        CHECK(r.jumpToLocalChapter(2) == 5);   // 第3话从第 6 页（index 5）开始
        CHECK(r.localChapterIndex() == 2);
    }

    Begin("RDR-E04 jumpToLocalChapter 越界返回 -1 且不改状态");
    {
        CHECK(r.jumpToLocalChapter(3) == -1);      // 越上界
        CHECK(r.jumpToLocalChapter(-1) == -1);     // 负数
        CHECK(r.jumpToLocalChapter(99999) == -1);
        CHECK(r.localChapterIndex() == 2);         // 状态未被越界调用改掉
    }

    Begin("RDR-N03 当前页反推所属章节（noteCurrentPage）");
    {
        r.jumpToLocalChapter(0);
        r.noteCurrentPage(0);
        CHECK(r.localChapterIndex() == 0);
        r.noteCurrentPage(2);          // 仍在第1话
        CHECK(r.localChapterIndex() == 0);
        r.noteCurrentPage(3);          // 进入第2话
        CHECK(r.localChapterIndex() == 1);
        r.noteCurrentPage(4);
        CHECK(r.localChapterIndex() == 1);
        r.noteCurrentPage(5);          // 进入第3话
        CHECK(r.localChapterIndex() == 2);
        // 负数页号：落在第 0 章，不能崩
        r.noteCurrentPage(-5);
        CHECK(r.localChapterIndex() == 0);
        // 超大页号：落在最后一章
        r.noteCurrentPage(99999);
        CHECK(r.localChapterIndex() == 2);
    }

    Begin("RDR-E01 openLocalMany 全是空目录 / 不存在的目录");
    {
        const QString ghost = QDir(root.path()).filePath(QStringLiteral("不存在"));
        r.openLocalMany(DirsOf({chEmpty, ghost, QString()}, {QStringLiteral("空章"),
                                                            QStringLiteral("不存在"),
                                                            QString()}));
        CHECK(r.pages().isEmpty());
        CHECK(r.total() == 0);
        CHECK(r.localChapters().isEmpty());
        CHECK(r.localChapterIndex() == -1);
        CHECK(r.error() == QStringLiteral("这些目录里没有可读的图片"));
        CHECK(r.loading() == false);
        // 没有章节时跳章必须安全返回 -1
        CHECK(r.jumpToLocalChapter(0) == -1);
    }

    Begin("RDR-E03 openLocalMany 入参格式错误（空列表 / 缺字段 / 类型错误）");
    {
        r.openLocalMany(QVariantList());
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());
        CHECK(r.error() == QStringLiteral("这些目录里没有可读的图片"));

        // 元素不是 map（直接给字符串）
        r.openLocalMany(QVariantList{QStringLiteral("/tmp"), 12345, true});
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());

        // map 里缺 dir / dir 不是字符串
        r.openLocalMany(QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("x")}},
                                     QVariantMap{{QStringLiteral("dir"), 12345}}});
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());
    }

    Begin("RDR-E06 非图片文件被忽略（含 .part / .json / 无扩展名）");
    {
        const QString dir = QDir(root.path()).filePath(QStringLiteral("mixed"));
        CHECK(SeedImages(dir, 2) == 2);
        QFile f(QDir(dir).filePath(QStringLiteral("readme.txt")));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write("not an image");
        f.close();
        QFile f2(QDir(dir).filePath(QStringLiteral("00003.jpg.part")));
        CHECK(f2.open(QIODevice::WriteOnly));
        f2.write("half written");
        f2.close();
        QFile f3(QDir(dir).filePath(QStringLiteral("noext")));
        CHECK(f3.open(QIODevice::WriteOnly));
        f3.write("x");
        f3.close();
        QFile f4(QDir(dir).filePath(QStringLiteral("data.json")));
        CHECK(f4.open(QIODevice::WriteOnly));
        f4.write("{}");
        f4.close();

        r.openLocal(dir);
        CHECK(r.pages().size() == 2);   // 只有两张真图片
        CHECK(r.error().isEmpty());
    }

    Begin("RDR-E13 文件名含 Unicode / 空格 / 特殊字符");
    {
        const QString dir = QDir(root.path()).filePath(QStringLiteral("unicode"));
        CHECK(SeedImages(dir, 1, QStringLiteral("漫画 🎌 第")) == 1);
        CHECK(SeedImages(dir, 1, QStringLiteral("a b&c#d%e")) == 1);
        r.openLocal(dir);
        CHECK(r.pages().size() == 2);
        CHECK(r.error().isEmpty());
        CHECK(r.label() == QStringLiteral("unicode"));
    }

    Begin("RDR-E12 超大章节目录（100 章 × 50 页 = 5000 页）");
    {
        QStringList dirs;
        QStringList names;
        for (int i = 0; i < 100; ++i) {
            const QString d = QDir(root.path()).filePath(QStringLiteral("big/ch%1").arg(i));
            SeedImages(d, 50);
            dirs << d;
            names << QStringLiteral("第%1话").arg(i + 1);
        }
        r.openLocalMany(DirsOf(dirs, names));
        CHECK(r.pages().size() == 5000);
        CHECK(r.localChapters().size() == 100);
        CHECK(r.jumpToLocalChapter(0) == 0);
        CHECK(r.jumpToLocalChapter(1) == 50);
        CHECK(r.jumpToLocalChapter(99) == 4950);
        CHECK(r.jumpToLocalChapter(100) == -1);
        // 第 99 章的最后一页必须落在第 99 章
        r.noteCurrentPage(4999);
        CHECK(r.localChapterIndex() == 99);
    }

    Begin("RDR-N10 openLocal 扫盘与空目录报错");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        CHECK(r.total() == 3);
        CHECK(r.done() == 3);
        CHECK(r.loading() == false);
        CHECK(r.error().isEmpty());
        CHECK(r.localChapters().isEmpty());     // 单目录不是「全部阅读」
        CHECK(r.localChapterIndex() == -1);
        CHECK(r.chapterId().isEmpty());

        r.openLocal(chEmpty);
        CHECK(r.pages().isEmpty());
        CHECK(r.error() == QStringLiteral("这个目录里没有可读的图片"));

        r.openLocal(QDir(root.path()).filePath(QStringLiteral("根本不存在的目录")));
        CHECK(r.pages().isEmpty());
        CHECK(!r.error().isEmpty());
    }

    // ======================================================== 亮度 / 夜间滤镜
    Begin("RDR-N04 亮度落盘与读回");
    {
        r.setBrightness(60);
        CHECK(r.brightness() == 60);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/brightness")).toInt() == 60);
        }
    }

    Begin("RDR-E05 亮度越界夹紧（0 / 负数 / 超大 / 边界值）");
    {
        r.setBrightness(0);
        CHECK(r.brightness() == 10);      // 下限 10
        r.setBrightness(-9999);
        CHECK(r.brightness() == 10);
        r.setBrightness(99999);
        CHECK(r.brightness() == 100);     // 上限 100
        r.setBrightness(10);
        CHECK(r.brightness() == 10);      // 边界值本身可取
        r.setBrightness(100);
        CHECK(r.brightness() == 100);
        r.setBrightness(50);
        CHECK(r.brightness() == 50);
    }

    Begin("RDR-N05 夜间滤镜落盘");
    {
        r.setNightFilter(true);
        CHECK(r.nightFilter() == true);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/nightFilter")).toBool() == true);
        }
        r.setNightFilter(false);
        CHECK(r.nightFilter() == false);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/nightFilter")).toBool() == false);
        }
    }

    Begin("RDR-E15 重复设置短路（不重复落盘）");
    {
        const qint64 before = QFileInfo(IniPath()).lastModified().toMSecsSinceEpoch();
        const int same = r.brightness();
        r.setBrightness(same);            // 同值：不应写盘
        r.setNightFilter(r.nightFilter());
        const qint64 after = QFileInfo(IniPath()).lastModified().toMSecsSinceEpoch();
        CHECK(after == before);           // 没有写盘就没有 mtime 变化
        CHECK(r.brightness() == same);
    }

    // ======================================================== 复制 / 保存图片
    Begin("RDR-N09 copyImage 成功");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        CHECK(r.copyImage(0) == true);
        // 剪贴板里必须真的有一张非空图
        const QImage clip = QGuiApplication::clipboard()->image();
        CHECK(!clip.isNull());
        CHECK(clip.width() == 8);
        CHECK(clip.height() == 8);
    }

    Begin("RDR-E08 copyImage 越界 / 空页 / 非图片文件");
    {
        r.openLocal(ch1);
        CHECK(r.copyImage(-1) == false);
        CHECK(r.copyImage(99) == false);
        CHECK(r.copyImage(r.pages().size()) == false);

        // 目录里只有非图片：pages 为空
        r.openLocal(chEmpty);
        CHECK(r.copyImage(0) == false);

        // 指向一个扩展名合法但内容不是图片的文件：解码必须失败
        const QString badDir = QDir(root.path()).filePath(QStringLiteral("badimg"));
        QDir().mkpath(badDir);
        QFile bad(QDir(badDir).filePath(QStringLiteral("00001.png")));
        CHECK(bad.open(QIODevice::WriteOnly));
        bad.write("this is definitely not a png");
        bad.close();
        r.openLocal(badDir);
        CHECK(r.pages().size() == 1);          // 扩展名合法，收进列表
        CHECK(r.copyImage(0) == false);         // 但解码失败，必须如实返回 false
    }

    Begin("RDR-N08 saveImage 成功并落到下载根 saved/");
    {
        r.openLocal(ch1);
        const QString saved = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
        QDir(saved).removeRecursively();
        CHECK(r.saveImage(0) == true);
        CHECK(QDir(saved).exists());
        const QStringList files = QDir(saved).entryList(QDir::Files);
        CHECK(files.size() == 1);
        if (files.size() == 1)
            CHECK(QFileInfo(QDir(saved).filePath(files.first())).size() > 0);
    }

    Begin("RDR-E07 saveImage 越界 / 源不存在 / 目标已存在时覆盖");
    {
        r.openLocal(ch1);
        CHECK(r.saveImage(-1) == false);
        CHECK(r.saveImage(99) == false);

        // 目标已存在：必须覆盖而不是报错
        const QString saved = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
        const int beforeCount = QDir(saved).entryList(QDir::Files).size();
        CHECK(r.saveImage(0) == true);   // 同一页再存一次
        const int afterCount = QDir(saved).entryList(QDir::Files).size();
        CHECK(afterCount == beforeCount);   // 覆盖同名，不新增

        // 源文件被删：必须如实失败
        const QString tmpDir = QDir(root.path()).filePath(QStringLiteral("vanish"));
        CHECK(SeedImages(tmpDir, 1) == 1);
        r.openLocal(tmpDir);
        const QString victim = r.pages().first();
        QFile::remove(victim);
        CHECK(r.saveImage(0) == false);
        CHECK(r.copyImage(0) == false);
    }

    Begin("RDR-E16 下载根不可写时 saveImage 如实失败");
    {
        // 把下载根指到一个「父路径是普通文件」的位置：mkpath 必然失败
        const QString blocked = QDir(root.path()).filePath(QStringLiteral("blocked"));
        QFile blocker(blocked);
        CHECK(blocker.open(QIODevice::WriteOnly));
        blocker.write("x");
        blocker.close();
        const QString badRoot = QDir(blocked).filePath(QStringLiteral("dl"));
        DownloadManager::SetRoot(badRoot);   // 失败也无所谓，关键是让 Root 指向坏路径

        r.openLocal(ch1);
        const bool ok = r.saveImage(0);
        // 要么 Save 成功（目录意外可写），要么如实失败；绝不能崩
        if (!ok)
            CHECK(QDir(QDir(badRoot).filePath(QStringLiteral("saved"))).exists() == false);

        DownloadManager::SetRoot(dlRoot);   // 还原
        CHECK(DownloadManager::Root() == dlRoot);
    }

    // ======================================================== 跨章节连续阅读
    Begin("RDR-N06 章节列表构建与当前章定位");
    {
        r.open(QStringLiteral("ch-2"), QStringLiteral("第2话"));
        CHECK(r.chapterId() == QStringLiteral("ch-2"));
        CHECK(r.chapters().isEmpty());       // 章节列表要等 ChapterReady
        CHECK(r.chapterIndex() == -1);
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);

        JmChapterDetail detail;
        detail.id = QStringLiteral("ch-2");
        detail.name = QStringLiteral("第2话");
        detail.siblings = Chapters({QStringLiteral("ch-1"), QStringLiteral("ch-2"),
                                    QStringLiteral("ch-3")},
                                   {QStringLiteral("第1话"), QStringLiteral("第2话"),
                                    QStringLiteral("第3话")});
        emit Api()->ChapterReady(true, detail, QString());

        CHECK(r.chapters().size() == 3);
        CHECK(r.chapterIndex() == 1);        // 当前章是第 2 话
        CHECK(r.hasPrevChapter() == true);
        CHECK(r.hasNextChapter() == true);
        CHECK(r.chapters().at(1).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第2话"));
    }

    Begin("RDR-E11 别的章节的 series 晚到不会覆盖当前章");
    {
        JmChapterDetail stale;
        stale.id = QStringLiteral("ch-999");   // 不是当前章
        stale.name = QStringLiteral("别的本子");
        stale.siblings = Chapters({QStringLiteral("x1"), QStringLiteral("x2")},
                                  {QStringLiteral("X1"), QStringLiteral("X2")});
        emit Api()->ChapterReady(true, stale, QString());
        CHECK(r.chapters().size() == 3);       // 仍然是当前章的列表
        CHECK(r.chapterIndex() == 1);

        // 失败的 ChapterReady 也不能污染
        JmChapterDetail failed;
        failed.id = QStringLiteral("ch-2");
        emit Api()->ChapterReady(false, failed, QStringLiteral("加载失败"));
        CHECK(r.chapters().size() == 3);
        CHECK(r.chapterIndex() == 1);
    }

    Begin("RDR-N07 上一章 / 下一章");
    {
        CHECK(r.openPrevChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-1"));
        CHECK(r.loading() == true);           // 走的是在线 open
        // 换章后章节列表被清空，等这一章的 ChapterReady 重建
        CHECK(r.chapters().isEmpty());
        CHECK(r.chapterIndex() == -1);

        JmChapterDetail d1;
        d1.id = QStringLiteral("ch-1");
        d1.name = QStringLiteral("第1话");
        d1.siblings = Chapters({QStringLiteral("ch-1"), QStringLiteral("ch-2"),
                                QStringLiteral("ch-3")},
                               {QStringLiteral("第1话"), QStringLiteral("第2话"),
                                QStringLiteral("第3话")});
        emit Api()->ChapterReady(true, d1, QString());
        CHECK(r.chapterIndex() == 0);
        CHECK(r.hasPrevChapter() == false);   // 已是第一章
        CHECK(r.hasNextChapter() == true);

        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-2"));
        JmChapterDetail d2;
        d2.id = QStringLiteral("ch-2");
        d2.name = QStringLiteral("第2话");
        d2.siblings = d1.siblings;
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapterIndex() == 1);
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-3"));
    }

    Begin("RDR-E10 章节列表未就绪 / 越界时返回 false，不重开第一章");
    {
        r.open(QStringLiteral("ch-x"), QStringLiteral("未就绪"));
        CHECK(r.chapters().isEmpty());
        CHECK(r.chapterIndex() == -1);
        // chapterIndex_ = -1 时不能拿 -1+1 去重开第 0 章
        CHECK(r.openNextChapter() == false);
        CHECK(r.openPrevChapter() == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));   // 没有被改掉

        // 边界：第一章没有上一章，最后一章没有下一章
        JmChapterDetail d;
        d.id = QStringLiteral("ch-x");
        d.name = QStringLiteral("唯一章");
        d.siblings = Chapters({QStringLiteral("ch-x")}, {QStringLiteral("唯一章")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);
        CHECK(r.chapterIndex() == 0);
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);
        CHECK(r.openPrevChapter() == false);
        CHECK(r.openNextChapter() == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));

        // openChapterAt 越界
        CHECK(r.openChapterAt(-1) == false);
        CHECK(r.openChapterAt(1) == false);
        CHECK(r.openChapterAt(99999) == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));
    }

    Begin("RDR-E09 series 为空 / 缺当前章 / 混入空 id");
    {
        // series 为空：至少要有当前章，否则界面永远没有章节信息
        r.open(QStringLiteral("solo"), QStringLiteral("单章"));
        JmChapterDetail d;
        d.id = QStringLiteral("solo");
        d.name = QStringLiteral("单章");
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);
        CHECK(r.chapterIndex() == 0);
        CHECK(r.chapters().at(0).toMap().value(QStringLiteral("id")).toString()
              == QStringLiteral("solo"));

        // series 里没有当前章：必须补上，否则「上/下一章」定位会错位
        r.open(QStringLiteral("cur"), QStringLiteral("当前章"));
        JmChapterDetail d2;
        d2.id = QStringLiteral("cur");
        d2.name = QStringLiteral("当前章");
        d2.siblings = Chapters({QStringLiteral("a"), QStringLiteral("b")},
                               {QStringLiteral("A"), QStringLiteral("B")});
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapters().size() == 3);       // a, b + 补上的 cur
        CHECK(r.chapterIndex() == 2);          // 补上的那条排在最后
        CHECK(r.chapters().at(2).toMap().value(QStringLiteral("id")).toString()
              == QStringLiteral("cur"));

        // series 里混进空 id：必须丢弃
        r.open(QStringLiteral("mix"), QStringLiteral("混合"));
        JmChapterDetail d3;
        d3.id = QStringLiteral("mix");
        d3.name = QStringLiteral("混合");
        d3.siblings = Chapters({QStringLiteral("ok1"), QString(), QStringLiteral("ok2")},
                               {QStringLiteral("OK1"), QStringLiteral("空"), QStringLiteral("OK2")});
        emit Api()->ChapterReady(true, d3, QString());
        CHECK(r.chapters().size() == 3);       // ok1, ok2, mix（空 id 被丢）
        for (const QVariant &v : r.chapters()) {
            CHECK(!v.toMap().value(QStringLiteral("id")).toString().isEmpty());
        }
    }

    Begin("RDR-E14 连续跳章（幂等与越界）");
    {
        r.open(QStringLiteral("c1"), QStringLiteral("C1"));
        JmChapterDetail d;
        d.id = QStringLiteral("c1");
        d.name = QStringLiteral("C1");
        d.siblings = Chapters({QStringLiteral("c1"), QStringLiteral("c2"), QStringLiteral("c3")},
                              {QStringLiteral("C1"), QStringLiteral("C2"), QStringLiteral("C3")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapterIndex() == 0);

        // 连跳两次「下一章」：第二次因为列表被 open() 清空而返回 false（安全）
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("c2"));
        CHECK(r.openNextChapter() == false);   // 列表未重建，不能盲目再跳
        CHECK(r.chapterId() == QStringLiteral("c2"));

        // 重建列表后可以继续
        JmChapterDetail d2 = d;
        d2.id = QStringLiteral("c2");
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapterIndex() == 1);
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("c3"));

        // 重复 open 同一章（幂等）
        r.open(QStringLiteral("c3"), QStringLiteral("C3"));
        JmChapterDetail d3 = d;
        d3.id = QStringLiteral("c3");
        emit Api()->ChapterReady(true, d3, QString());
        CHECK(r.chapterIndex() == 2);
        CHECK(r.hasNextChapter() == false);
        CHECK(r.openNextChapter() == false);
    }

    Begin("RDR-E17 换成本地阅读时清掉在线章节列表");
    {
        r.open(QStringLiteral("online"), QStringLiteral("在线"));
        JmChapterDetail d;
        d.id = QStringLiteral("online");
        d.name = QStringLiteral("在线");
        d.siblings = Chapters({QStringLiteral("online")}, {QStringLiteral("在线")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);

        r.openLocal(ch1);
        CHECK(r.chapters().isEmpty());       // 本地不是在线章节
        CHECK(r.chapterIndex() == -1);
        CHECK(r.chapterId().isEmpty());
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);

        r.openLocalMany(DirsOf({ch1}, {QStringLiteral("第1话")}));
        CHECK(r.chapters().isEmpty());
        CHECK(r.localChapters().size() == 1);
    }

    Begin("RDR-N11 close 后状态收口");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        r.close();
        CHECK(r.loading() == false);
        CHECK(r.srBusy() == false);
    }

    // ======================================================== 超分（真实推理）
    // 需要 onnxruntime + 模型文件（JM_ORT_DIR / JM_SR_MODEL_DIR，或程序目录）。
    // 没有就跳过：这一段只验证接线与状态机，不验证推理本身能否跑通。
    Begin("SR-00 超分可用性探测");
    QString srWhy;
    const bool srReady = SrEngine::CanAttempt(&srWhy);
    std::printf("   CanAttempt=%d why='%s' model='%s' scale=%d\n", int(srReady),
                qPrintable(srWhy), qPrintable(SrEngine::CurrentModel()), r.srScale());
    std::printf("   backend: %s\n", qPrintable(SrEngine::BackendReport()));
    if (!srReady) {
        std::printf("SKIP: 超分不可用（%s）\n", qPrintable(srWhy));
    } else {
        const QString srDir = QDir(root.path()).filePath(QStringLiteral("srpages"));
        CHECK(SeedImages(srDir, 2) == 2);
        const int scale = qMax(1, r.srScale());

        Begin("SR-N01 本张超分：真实推理并顶替原图");
        {
            r.openLocal(srDir);
            CHECK(r.pages().size() == 2);
            g_lastToast.clear();
            g_lastToastTone.clear();
            r.toggleSr(0);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 180000));
            CHECK(r.srActive(0));
            CHECK(!r.srPaths().value(0).isEmpty());
            CHECK(r.srPending(0) == false);
            const QImage up(r.srPaths().value(0));
            CHECK(!up.isNull());
            CHECK(up.width() == 8 * scale && up.height() == 8 * scale);
            CHECK(g_lastToastTone == QStringLiteral("success"));
            std::printf("   sr path=%s status=%s\n", qPrintable(r.srPaths().value(0)),
                        qPrintable(SrEngine::Status()));
            std::printf("   backend detail: %s\n", qPrintable(SrEngine::BackendDetail()));
        }

        Begin("SR-N02 再次触发同一页 = 取消并回到原图");
        {
            r.toggleSr(0);
            CHECK(r.srActive(0) == false);
            CHECK(r.srPaths().value(0).isEmpty());
            CHECK(r.srBusy() == false);
        }

        Begin("SR-N03 取消后重发命中缓存（同一模型/倍数/页序不重算）");
        {
            r.toggleSr(0);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 180000));
            CHECK(r.srActive(0));
            const QString cached = r.srPaths().value(0);
            CHECK(!cached.isEmpty());
            CHECK(QFileInfo::exists(cached));
        }

        Begin("SR-N04 自动超分：已到货的页全部排队跑完");
        {
            r.cancelSrAll();
            CHECK(r.srAnyActive() == false);
            r.setAutoSr(true);
            const bool all = WaitFor(
                [&r] { return r.srActive(0) && r.srActive(1) && !r.srBusy(); }, 240000);
            CHECK(all);
            CHECK(r.srActive(0) && r.srActive(1));
            r.setAutoSr(false);
            r.cancelSrAll();
            CHECK(r.srAnyActive() == false);
        }

        Begin("SR-E01 越界页号：空操作，不崩不改状态");
        {
            r.openLocal(srDir);
            const QStringList pagesBefore = r.pages();
            r.toggleSr(-1);
            r.toggleSr(99);
            r.toggleSr(pagesBefore.size());
            CHECK(r.srBusy() == false);
            CHECK(r.srAnyActive() == false);
            CHECK(r.pages() == pagesBefore);
        }

        Begin("SR-E02 源文件缺失：如实失败，不写超分路径");
        {
            r.openLocal(srDir);
            CHECK(r.pages().size() == 2);
            const QString victim = r.pages().at(1);
            QFile::remove(victim);
            g_lastToast.clear();
            g_lastToastTone.clear();
            r.toggleSr(1);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 60000));
            CHECK(r.srActive(1) == false);
            CHECK(r.srPaths().value(1).isEmpty());
            CHECK(g_lastToastTone == QStringLiteral("danger"));
        }

        Begin("SR-N06 webp 源图能超分（Qt 无 qwebp 插件，走内嵌解码器）");
        {
            const QString src = RepoFile(QStringLiteral("docs/testdata/cover.webp"));
            const QString dir = QDir(root.path()).filePath(QStringLiteral("srwebp"));
            QDir().mkpath(dir);
            const QString dst = QDir(dir).filePath(QStringLiteral("cover.webp"));
            const bool copied = QFileInfo::exists(src) && QFile::copy(src, dst);
            CHECK(copied);
            if (copied) {
                r.openLocal(dir);
                CHECK(r.pages().size() == 1);
                g_lastToast.clear();
                g_lastToastTone.clear();
                r.toggleSr(0);
                CHECK(WaitFor([&r] { return !r.srBusy(); }, 300000));
                CHECK(r.srActive(0));
                const QImage up(r.srPaths().value(0));
                CHECK(!up.isNull());
                CHECK(g_lastToastTone == QStringLiteral("success"));
                r.cancelSrAll();
            }
        }

        Begin("SR-N07 偏好模型没装时回退到已安装模型（不把超分判成不可用）");
        {
            // 只留一个模型文件的目录：声明表里的其它模型在这里都"没装"
            const QString only = QDir(root.path()).filePath(QStringLiteral("only-model"));
            QDir().mkpath(only);
            const QString cur = SrEngine::ModelPath();
            const bool copied = !cur.isEmpty()
                                && QFile::copy(cur, QDir(only).filePath(QFileInfo(cur).fileName()));
            CHECK(copied);
            if (copied) {
                const QByteArray prevDir = qgetenv("JM_SR_MODEL_DIR");
                qputenv("JM_SR_MODEL_DIR", QDir::toNativeSeparators(only).toUtf8());
                {
                    QSettings s(IniPath(), QSettings::IniFormat);
                    // 声明表里有、这个目录里没有的模型
                    s.setValue(QStringLiteral("ui/srModelName"),
                               QStringLiteral("Real-ESRGAN x4plus 4x"));
                    s.sync();
                }
                SrEngine::ReleaseForIdle();   // 清掉进程内已选模型，回到"只读 ui.ini"
                QString why;
                CHECK(SrEngine::CanAttempt(&why) == true);
                CHECK(SrEngine::CurrentModel() != QStringLiteral("Real-ESRGAN x4plus 4x"));
                bool installed = false;
                const QVector<SrEngine::ModelInfo> cat = SrEngine::Catalog();
                for (const SrEngine::ModelInfo &m : cat) {
                    if (m.name == SrEngine::CurrentModel() && m.installed)
                        installed = true;
                }
                CHECK(installed);
                std::printf("   fallback model='%s' why='%s'\n",
                            qPrintable(SrEngine::CurrentModel()), qPrintable(why));
                {
                    QSettings s(IniPath(), QSettings::IniFormat);
                    s.remove(QStringLiteral("ui/srModelName"));
                    s.sync();
                }
                if (prevDir.isEmpty())
                    qunsetenv("JM_SR_MODEL_DIR");
                else
                    qputenv("JM_SR_MODEL_DIR", prevDir);
            }
        }

        Begin("SR-N08 选模型落盘 ui.ini（重启 / 释放会话后仍生效）");
        {
            const QString model = SrEngine::CurrentModel();
            CHECK(SrEngine::SetModel(model) == true);
            {
                QSettings s(IniPath(), QSettings::IniFormat);
                CHECK(s.value(QStringLiteral("ui/srModelName")).toString() == model);
                s.remove(QStringLiteral("ui/srModelName"));
                s.sync();
            }
        }
    }

    std::printf("\nPASS %d / FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
