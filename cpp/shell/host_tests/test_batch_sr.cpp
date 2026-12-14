// ============================================================================
// 测试目标
//   BatchSrVm（批量超分）的目录扫描与**本地图片导入**行为，以及启动 / 输出目录
//   保护 / 跳过已存在 / 清空的状态机。不触网。
//
// 驱动方式
//   * 夹具：在临时目录里造真实的小 PNG（8×8），走真实的扫盘 / 导入 / 解码 / 写盘路径。
//   * 推理：引擎可用（onnxruntime + 模型）时跑真实推理；不可用时只验证状态机，
//     推理相关用例整体跳过（打印 SKIP，不记 FAIL）。
//
// 覆盖场景
//   正常   BSR-N01 addPaths 导入图片进列表、默认输出目录取首张图所在目录_sr
//   正常   BSR-N02 addFiles 接受 file:// URL
//   边界   BSR-N03 重复路径 / 非图片 / 不存在的路径 / 空串都被跳过
//   边界   BSR-N04 不同目录的同名图都进列表（输出名由状态机去重）
//   边界   BSR-N05 clear 清空列表与计数
//   极端   BSR-E01 空列表导入返回 0 且不改动已有列表
//   极端   BSR-E02 输出目录不能等于任何一张源图所在目录（会覆盖原图）
//   正常   BSR-N06 目录扫描按文件名排序、默认输出目录 = 输入目录_sr
//   正常   BSR-N07 真实推理：导入 → 开始 → 全部完成，输出尺寸 = 原图 × 倍数
//   边界   BSR-N08 跳过已存在：重跑同一批不再写盘
//   边界   BSR-N09 同名图各写各的输出文件（不互相覆盖）
//   极端   BSR-E03 处理中再次导入被拒绝
//
// 前置条件
//   * JM_UI_CONFIG / JM_DATA_DIR 必须在第一次触碰 BatchSrVm 单例之前设好。
//   * 推理用例需要 JM_ORT_DIR / JM_SR_MODEL_DIR（或程序目录）里有运行时与模型。
//
// 运行命令
//   ninja -C cpp/shell/host_tests/build-win test_batch_sr
//   cpp\shell\host_tests\build-win\test_batch_sr.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL
// ============================================================================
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
#include <QUrl>

#include <cstdio>
#include <functional>

#include "../qmlui/core/vm_batchsr.h"
#include "../sr_engine.h"
#include "../ui/app_paths.h"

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

// 在 dir 里写 count 张真 PNG
static int SeedImages(const QString &dir, int count, const QString &prefix = QStringLiteral("p"))
{
    QDir().mkpath(dir);
    QImage img(8, 8, QImage::Format_RGB32);
    img.fill(Qt::green);
    int written = 0;
    for (int i = 0; i < count; ++i) {
        const QString name = QStringLiteral("%1%2.png").arg(prefix).arg(i + 1, 3, 10,
                                                                       QLatin1Char('0'));
        if (img.save(QDir(dir).filePath(name), "PNG"))
            ++written;
    }
    return written;
}

static QString ItemName(const QVariantList &items, int index)
{
    if (index < 0 || index >= items.size())
        return QString();
    return items.at(index).toMap().value(QStringLiteral("name")).toString();
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_batch_sr"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QGuiApplication app(argc, argv);

    QTemporaryDir root(QDir(QCoreApplication::applicationDirPath())
                           .filePath(QStringLiteral("tmp-bsr-XXXXXX")));
    if (!root.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp dir\n");
        return 2;
    }
    const QString dataDir = QDir(root.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", QDir(root.path()).filePath(QStringLiteral("cfg")).toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    QDir().mkpath(AppPaths::ConfigDir());

    BatchSrVm &b = BatchSrVm::I();
    QObject::connect(&b, &BatchSrVm::toast, [](QString text, QString tone) {
        g_lastToast = text;
        g_lastToastTone = tone;
        std::printf("   [toast:%s] %s\n", qPrintable(tone), qPrintable(text));
    });
    std::printf("== BatchSrVm 行为测试 ==\nconfigDir=%s\n", qPrintable(AppPaths::ConfigDir()));

    const QString dirA = QDir(root.path()).filePath(QStringLiteral("albumA"));
    const QString dirB = QDir(root.path()).filePath(QStringLiteral("albumB"));
    CHECK(SeedImages(dirA, 3) == 3);
    CHECK(SeedImages(dirB, 1) == 1);   // dirB/p001.png 与 dirA 同名

    // ======================================================== 导入图片（此时还没有输入目录）
    Begin("BSR-N01 addPaths 导入图片进列表");
    {
        CHECK(b.inputDir().isEmpty());
        const QString f1 = QDir(dirA).filePath(QStringLiteral("p001.png"));
        const QString f2 = QDir(dirA).filePath(QStringLiteral("p002.png"));
        CHECK(b.addPaths({f1, f2}) == 2);
        CHECK(b.totalCount() == 2);
        CHECK(ItemName(b.items(), 0) == QStringLiteral("p001.png"));
        CHECK(ItemName(b.items(), 1) == QStringLiteral("p002.png"));
        // 文件模式没有输入目录：默认输出取首张图所在目录的同级 _sr
        CHECK(b.outputDir() == QDir::cleanPath(dirA + QStringLiteral("_sr")));
    }

    Begin("BSR-N02 addFiles 接受 file:// URL");
    {
        b.clear();
        const QString f = QDir(dirA).filePath(QStringLiteral("p003.png"));
        CHECK(b.addFiles({QUrl::fromLocalFile(f).toString()}) == 1);
        CHECK(b.totalCount() == 1);
        CHECK(ItemName(b.items(), 0) == QStringLiteral("p003.png"));
    }

    Begin("BSR-N03 重复 / 非图片 / 不存在 / 空串都被跳过");
    {
        b.clear();
        const QString f = QDir(dirA).filePath(QStringLiteral("p001.png"));
        CHECK(b.addPaths({f}) == 1);
        const QString txt = QDir(root.path()).filePath(QStringLiteral("readme.txt"));
        QFile tf(txt);
        CHECK(tf.open(QIODevice::WriteOnly));
        tf.write("not an image");
        tf.close();
        CHECK(b.addPaths({f, txt, QDir(root.path()).filePath(QStringLiteral("不存在.png")),
                          QString()}) == 0);
        CHECK(b.totalCount() == 1);
    }

    Begin("BSR-N04 不同目录的同名图都进列表");
    {
        b.clear();
        CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png")),
                          QDir(dirB).filePath(QStringLiteral("p001.png"))}) == 2);
        CHECK(b.totalCount() == 2);
        CHECK(ItemName(b.items(), 0) == QStringLiteral("p001.png"));
        CHECK(ItemName(b.items(), 1) == QStringLiteral("p001.png"));
    }

    Begin("BSR-N05 clear 清空列表与计数");
    {
        b.clear();
        CHECK(b.totalCount() == 0);
        CHECK(b.doneCount() == 0);
        CHECK(b.failedCount() == 0);
        CHECK(b.items().isEmpty());
    }

    Begin("BSR-E01 空列表导入返回 0 且不改动已有列表");
    {
        b.clear();
        CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png"))}) == 1);
        CHECK(b.addPaths(QStringList()) == 0);
        CHECK(b.addPaths({QString()}) == 0);
        CHECK(b.totalCount() == 1);
    }

    Begin("BSR-E02 输出目录不能等于任何一张源图所在目录");
    {
        CHECK(b.setOutputDir(dirA) == false);   // 源图就在 dirA：会覆盖原图
        CHECK(b.setOutputDir(dirB) == true);    // 与源图目录不同：允许
        CHECK(b.outputDir() == QDir::cleanPath(QDir(dirB).absolutePath()));
        b.useDefaultOutputDir();
        CHECK(b.outputDir() == QDir::cleanPath(dirA + QStringLiteral("_sr")));
    }

    // ======================================================== 目录扫描
    Begin("BSR-N06 目录扫描按文件名排序、默认输出目录 = 输入目录_sr");
    {
        CHECK(b.setInputDir(dirA) == true);
        CHECK(b.totalCount() == 3);
        CHECK(ItemName(b.items(), 0) == QStringLiteral("p001.png"));
        CHECK(ItemName(b.items(), 2) == QStringLiteral("p003.png"));
        CHECK(b.outputDir() == QDir::cleanPath(dirA + QStringLiteral("_sr")));
        CHECK(b.inputDir() == QDir::cleanPath(QDir(dirA).absolutePath()));
    }

    // ======================================================== 真实推理
    Begin("BSR-00 超分可用性探测");
    QString why;
    const bool ready = SrEngine::CanAttempt(&why);
    std::printf("   CanAttempt=%d why='%s' model='%s'\n", int(ready), qPrintable(why),
                qPrintable(SrEngine::CurrentModel()));
    if (!ready) {
        std::printf("SKIP: 超分不可用（%s）\n", qPrintable(why));
    } else {
        const int scale = qMax(1, SrEngine::CurrentScaleLite());
        const QString outDir = QDir(root.path()).filePath(QStringLiteral("imported_sr"));

        Begin("BSR-N07 导入 → 开始 → 全部完成，输出尺寸 = 原图 × 倍数");
        {
            b.clear();
            CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png")),
                              QDir(dirA).filePath(QStringLiteral("p002.png"))}) == 2);
            CHECK(b.setOutputDir(outDir) == true);
            b.start();
            CHECK(WaitFor([&b] { return !b.running() && !b.busy(); }, 300000));
            CHECK(b.doneCount() == 2);
            CHECK(b.failedCount() == 0);
            const QStringList outs = QDir(outDir).entryList(QDir::Files, QDir::Name);
            CHECK(outs.size() == 2);
            if (!outs.isEmpty()) {
                const QImage up(QDir(outDir).filePath(outs.first()));
                CHECK(!up.isNull());
                CHECK(up.width() == 8 * scale && up.height() == 8 * scale);
            }
        }

        Begin("BSR-N08 跳过已存在：重跑同一批不再写盘");
        {
            b.setSkipExisting(true);
            const QStringList before = QDir(outDir).entryList(QDir::Files, QDir::Name);
            const QString first = QDir(outDir).filePath(before.value(0));
            const qint64 mtimeBefore = QFileInfo(first).lastModified().toMSecsSinceEpoch();
            b.clear();
            CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png"))}) == 1);
            b.start();
            CHECK(WaitFor([&b] { return !b.running() && !b.busy(); }, 300000));
            CHECK(b.doneCount() == 1);
            CHECK(QDir(outDir).entryList(QDir::Files, QDir::Name) == before);
            CHECK(QFileInfo(first).lastModified().toMSecsSinceEpoch() == mtimeBefore);
            b.setSkipExisting(false);
        }

        Begin("BSR-N09 同名图各写各的输出文件（不互相覆盖）");
        {
            b.clear();
            CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png")),
                              QDir(dirB).filePath(QStringLiteral("p001.png"))}) == 2);
            b.start();
            CHECK(WaitFor([&b] { return !b.running() && !b.busy(); }, 300000));
            CHECK(b.doneCount() == 2);
            CHECK(b.failedCount() == 0);
            const QStringList outs = QDir(outDir).entryList(QDir::Files, QDir::Name);
            int sameName = 0;
            for (const QString &n : outs) {
                if (n.startsWith(QStringLiteral("p001")))
                    ++sameName;
            }
            CHECK(sameName == 2);   // p001.png 与去重后的另一个名字
        }

        Begin("BSR-E03 处理中再次导入被拒绝");
        {
            b.clear();
            CHECK(b.addPaths({QDir(dirA).filePath(QStringLiteral("p001.png")),
                              QDir(dirA).filePath(QStringLiteral("p002.png")),
                              QDir(dirA).filePath(QStringLiteral("p003.png"))}) == 3);
            b.start();
            // 刚启动就抢在第一张跑完之前导入：必须被拒绝
            CHECK(b.addPaths({QDir(dirB).filePath(QStringLiteral("p001.png"))}) == 0);
            CHECK(WaitFor([&b] { return !b.running() && !b.busy(); }, 300000));
            CHECK(b.totalCount() == 3);
        }
    }

    std::printf("\nPASS %d / FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
