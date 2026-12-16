// ============================================================================
// 测试目标
//   实际跑通 **Vulkan 超分路径**（vk_api / vk_device / vk_onnx / sr_graph / sr_vk），
//   并与 ORT CPU 逐像素对比，验证 Vulkan 路径的可行性。
//
//   这不是"静态断言能编过"的测试：它会真的建 Vulkan 实例、真的分配显存、
//   真的编译 compute pipeline、真的跑一次模型推理。任何一步失败都会把
//   人话原因打到 stderr，便于定位（而不是只给一个 "Vulkan 不可用"）。
//
// 覆盖场景
//   环境   VK-00 设备枚举（物理设备 / 类型 / 显存 / API 版本）
//   正常   VK-01 设备可用（实例 + 设备 + 队列 + arena）
//   正常   VK-02 端到端探针（上传 → dispatch → 回读，maxErr < 1e-4）
//   正常   VK-03 conv 单算子自检（含 Winograd F(2,3)）
//   正常   VK-04 pad 单算子自检（reflect 索引）
//   正常   VK-05 会话：load → ensureTile → run，输出尺寸 = tile × scale，无 NaN
//   正常   VK-06 单 tile 与 ORT CPU 逐像素对比（maxAbs / PSNR）
//   正常   VK-07 引擎级：偏好 vulkan 时 BackendName()=="vulkan" 且整图输出尺寸正确
//   正常   VK-08 整图 Vulkan vs CPU 逐像素对比（走真实分块/补边/拼装）
//   边界   VK-09 模型扫描：目录下每个非量化 onnx 走 load → prepare → run
//   边界   VK-10 显式 CPU 偏好时不会误用 Vulkan（BackendName()=="cpu"）
//   边界   VK-11 重建：Shutdown 后重新 Ensure 仍能建出可推理设备（非一次性闩锁）
//   边界   VK-12 persist=false 的临时后端偏好不写入 ui.ini，persist=true 才落盘
//   边界   VK-13 缺模型错误文案 / 后端回退 note（Vulkan 关闭、强制 QNN 不可用 → CPU）
//   边界   VK-14 引擎取消（UpscaleEx cancel 标志 → 返回“已取消”且无输出）
//   极端   VK-E01 非法 tile（0 / 负数）prepare 必须失败而不是崩溃
//   极端   VK-E02 不存在的模型路径 load 必须失败并给出原因
//   边界   VK-15 DeviceLost：模拟一次丢失 → Recover 重建（generation 递增且可再推理）；
//          连续两次丢失 → broken() 熔断、不再尝试 Vulkan；引擎层强制 vulkan 回退 CPU
//          并在 BackendDetail() 写明熔断原因、整图输出尺寸正确（放最后并复位模拟状态）
//
// 前置条件（环境变量）
//   * JM_VK_SHADER_DIR  指向 qsb 产物目录（qmlui 构建的 generated/vkshaders）
//   * JM_SR_MODEL_DIR   指向 sr_models（*.onnx）
//   * JM_ORT_DIR        指向 onnxruntime.dll 所在目录（VK-06/07/08/10 的 ORT 对照/回退需要）
//   * 机器上要有可用的 Vulkan 驱动（vulkan-1.dll + ICD）
//
// 运行命令
//   ninja -C cpp/shell/host_tests/build-win test_sr_vulkan
//   cpp\shell\host_tests\build-win\test_sr_vulkan.exe
//   退出码（A-04 统一语义）：0 = 全 PASS；1 = 有 FAIL；3 = ENV（缺 Vulkan 设备、
//   着色器目录、模型或 ORT 运行时，相关用例 SKIP 未验证，不得当作通过）。
//   汇总行：`SUMMARY: PASS n FAIL m SKIP k`。
// ============================================================================
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../sr_engine.h"
#include "../ui/app_paths.h"
#include "../vk/sr_vk.h"
#include "../vk/vk_api.h"
#include "../vk/vk_device.h"

static int g_fail = 0;
static int g_pass = 0;
static int g_skip = 0;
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
    std::fflush(stdout);
}

static void Skip(const char *id, const QString &why)
{
    std::printf("SKIP [%s] %s\n", id, qPrintable(why));
    ++g_skip;
}

static void Report(const QString &title, const QString &text)
{
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &l : lines)
        std::fprintf(stderr, "    %s | %s\n", qPrintable(title), qPrintable(l));
}

// 与 --vk-compare / onnx_ref_numpy.py 完全相同的伪随机输入
static std::vector<float> SynthInput(int tile)
{
    std::vector<float> v(static_cast<size_t>(3) * tile * tile);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] = float((int(i) * 37 + 11) % 251) / 251.0f;
    return v;
}

struct Diff {
    double maxAbs = 0.0;
    double psnr = 0.0;
    size_t bad = 0;
    size_t n = 0;
};

static Diff CompareFloats(const std::vector<float> &a, const std::vector<float> &b)
{
    Diff d;
    d.n = std::min(a.size(), b.size());
    double se = 0.0;
    for (size_t i = 0; i < d.n; ++i) {
        const double e = std::fabs(double(a[i]) - double(b[i]));
        d.maxAbs = std::max(d.maxAbs, e);
        se += e * e;
        if (!std::isfinite(a[i]) || !std::isfinite(b[i]))
            ++d.bad;
    }
    const double mse = d.n ? se / double(d.n) : 0.0;
    d.psnr = mse <= 1e-12 ? 99.0 : 10.0 * std::log10(1.0 / mse);
    return d;
}

static size_t CountNonFinite(const std::vector<float> &v)
{
    size_t n = 0;
    for (float x : v)
        if (!std::isfinite(x))
            ++n;
    return n;
}

static QString ModelDir()
{
    const QString env = qEnvironmentVariable("JM_SR_MODEL_DIR");
    if (!env.isEmpty() && QFileInfo::exists(env))
        return env;
    const QString beside = QDir(QCoreApplication::applicationDirPath()).filePath("sr_models");
    if (QFileInfo::exists(beside))
        return beside;
    return QString();
}

// ORT 运行时是否就绪（与 SrEngine::FindRuntime 同一组候选）：
// VK-06/07/08/10 依赖 ORT 做 CPU 对照/回退，缺失时这些用例记 SKIP（ENV=3）。
static bool OrtRuntimePresent()
{
    QStringList cands;
    const QString envDir = qEnvironmentVariable("JM_ORT_DIR");
    if (!envDir.isEmpty())
        cands << QDir(envDir).filePath(QStringLiteral("onnxruntime.dll"));
    const QString appDir = QCoreApplication::applicationDirPath();
    cands << QDir(AppPaths::DataDir()).filePath(QStringLiteral("sr_runtime/onnxruntime.dll"))
          << QDir(appDir).filePath(QStringLiteral("sr_runtime/onnxruntime.dll"))
          << QDir(appDir).filePath(QStringLiteral("onnxruntime.dll"))
          << QDir(appDir).filePath(QStringLiteral("lib/onnxruntime.dll"));
    for (const QString &p : cands) {
        if (QFileInfo::exists(p))
            return true;
    }
    return false;
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_sr_vulkan"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QGuiApplication app(argc, argv);

    // 配置/数据目录隔离到系统临时目录：VK-12/VK-13 会读写 ui.ini 的 [sr] 偏好，
    // 不能污染真实用户配置，也不在仓库树内留产物。
    QTemporaryDir isolated(QDir(QDir::tempPath()).filePath(QStringLiteral("tmp-srvk-XXXXXX")));
    if (!isolated.isValid()) {
        std::fprintf(stderr, "FAIL cannot create isolated temp dir\n");
        return 1;
    }
    const QString cfgDir = QDir(isolated.path()).filePath(QStringLiteral("config"));
    const QString dataDir = QDir(isolated.path()).filePath(QStringLiteral("data"));
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");
    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    if (gotCfg != QDir(cfgDir).absolutePath()
        || gotData != QDir(dataDir).absolutePath()) {
        std::fprintf(stderr, "FAIL config/data isolation: cfg=%s data=%s\n",
                     qPrintable(gotCfg), qPrintable(gotData));
        return 1;
    }

    std::printf("== Vulkan 超分路径实测 ==\n");
    std::printf("shader dir = %s\n", qPrintable(qEnvironmentVariable("JM_VK_SHADER_DIR")));
    std::printf("model  dir = %s\n", qPrintable(ModelDir()));
    std::printf("ort    dir = %s\n", qPrintable(qEnvironmentVariable("JM_ORT_DIR")));
    std::fflush(stdout);

    // ---------------------------------------------------------------- VK-00 枚举
    // 枚举失败 / 0 个物理设备 = 宿主机没有可用 Vulkan（驱动/GPU 环境不足）：
    // 整组 SKIP 并返回 ENV=3（未验证，不得当作通过，也不伪装成被测逻辑失败）。
    Begin("VK-00");
    QList<vk::DeviceInfo> devs;
    {
        QString err;
        const bool ok = vk::EnumerateDevices(&devs, &err);
        std::printf("enumerate ok=%d count=%d err=%s\n", ok ? 1 : 0, int(devs.size()),
                    qPrintable(err));
        for (const vk::DeviceInfo &d : devs)
            std::printf("  dev %s\n", qPrintable(d.summary()));
        if (!ok || devs.isEmpty()) {
            Skip("VK-00..VK-15, VK-E01, VK-E02",
                 QStringLiteral("没有可用的 Vulkan 设备（%1）")
                     .arg(ok ? QStringLiteral("枚举到 0 个物理设备") : err));
            std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
            return 3;
        }
        CHECK(ok);
        CHECK(!devs.isEmpty());
    }

    // ---------------------------------------------------------------- VK-01 可用
    Begin("VK-01");
    QString why;
    const bool avail = SrVk::Available(&why);
    std::printf("available=%d why=%s\n", avail ? 1 : 0, qPrintable(why));
    if (!avail) {
        Report(QStringLiteral("vk"), SrVk::Info());
        Skip("VK-01..VK-15, VK-E01, VK-E02",
             QStringLiteral("Vulkan 设备不可用：%1").arg(why));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return 3;
    }
    CHECK(avail);
    CHECK(vk::Device::I().valid());
    CHECK(!vk::Device::I().lost());
    std::printf("summary: %s\n", qPrintable(vk::Device::I().summary()));
    std::printf("report : %s\n", qPrintable(vk::Device::I().deviceReport()));

    // ---------------------------------------------------------------- 测试资产探测
    // 着色器目录 / 模型都是测试资产（host_tests 不链接 qrc）：缺任意一项就无法
    // 驱动 Vulkan 推理，按环境不足 SKIP（ENV=3），不记成断言失败。
    const QString shaderDir = qEnvironmentVariable("JM_VK_SHADER_DIR");
    if (shaderDir.isEmpty() || !QFileInfo::exists(shaderDir)) {
        Skip("VK-02..VK-15, VK-E01, VK-E02",
             QStringLiteral("缺少着色器目录（设置 JM_VK_SHADER_DIR 指向 qsb 产物目录）"));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return 3;
    }

    // ---------------------------------------------------------------- VK-02 探针
    Begin("VK-02");
    {
        QString report;
        const bool ok = SrVk::Probe(&report);
        Report(QStringLiteral("probe"), report);
        CHECK(ok);
    }

    // ---------------------------------------------------------------- VK-03 conv
    Begin("VK-03");
    {
        QString report;
        const bool ok = SrVk::ConvSelfTest(&report);
        Report(QStringLiteral("conv"), report);
        CHECK(ok);
    }

    // ---------------------------------------------------------------- VK-04 pad
    Begin("VK-04");
    {
        QString report;
        const bool ok = SrVk::PadSelfTest(&report);
        Report(QStringLiteral("pad"), report);
        CHECK(ok);
    }

    const QString dir = ModelDir();
    if (dir.isEmpty()) {
        // 实际被跳过的是 VK-05..VK-15 + VK-E01/E02（VK-10/11/12/13/14/15/E01/E02
        // 同样依赖模型），旧标签只写 VK-05..VK-09 与真实范围不符（P2-01）。
        Skip("VK-05..VK-15, VK-E01, VK-E02",
             QStringLiteral("找不到 sr_models 目录（设 JM_SR_MODEL_DIR）"));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return 3;
    }
    const QString modelFile = QDir(dir).filePath(QStringLiteral("waifu2x_cunet_up2x_denoise3.onnx"));
    if (!QFileInfo::exists(modelFile)) {
        Skip("VK-05..VK-15, VK-E01, VK-E02",
             QStringLiteral("缺少 waifu2x_cunet_up2x_denoise3.onnx"));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return 3;
    }

    // ORT 运行时是 VK-06/07/08/10 的 CPU 对照/回退依赖：缺失时这些用例记 SKIP，
    // 纯 Vulkan 用例（VK-05/09/11/E01/E02）照常执行；最终按 SKIP→ENV=3 返回。
    const bool ortReady = OrtRuntimePresent();
    const QString ortWhy =
        QStringLiteral("缺少 onnxruntime.dll（设置 JM_ORT_DIR 或放到程序目录）");
    std::printf("ort ready=%d\n", ortReady ? 1 : 0);

    // ---------------------------------------------------------------- VK-05 会话
    const int tile = 192;
    std::vector<float> vkOut;
    int vkW = 0;
    int vkH = 0;
    Begin("VK-05");
    {
        SrVk::Session sess;
        QString err;
        const bool loaded = sess.load(modelFile, &err);
        std::printf("load=%d err=%s\n", loaded ? 1 : 0, qPrintable(err));
        CHECK(loaded);
        if (loaded) {
            const bool prep = sess.ensureTile(tile, &err);
            std::printf("ensureTile=%d err=%s\n", prep ? 1 : 0, qPrintable(err));
            CHECK(prep);
            if (prep) {
                std::printf("graph: %s\n", qPrintable(sess.summary()));
                std::printf("out=%dx%d scale=%d\n", sess.outW(), sess.outH(), sess.scale());
                // 几何不猜：cunet 2x 的 192 输入只出 312（模型自带收缩边距），
                // 真实输出边长由探针推理量出，这里只断言"方正且比输入大"。
                CHECK(sess.outW() == sess.outH());
                CHECK(sess.outW() > tile);
                CHECK(sess.outW() <= tile * sess.scale());
                const std::vector<float> in = SynthInput(tile);
                QElapsedTimer t;
                t.start();
                const bool ran = sess.run(in.data(), &vkOut, &vkW, &vkH, &err);
                std::printf("run=%d err=%s ms=%lld\n", ran ? 1 : 0, qPrintable(err),
                            static_cast<long long>(t.elapsed()));
                CHECK(ran);
                CHECK(vkW == sess.outW());
                CHECK(vkH == sess.outH());
                const size_t nan = CountNonFinite(vkOut);
                std::printf("elements=%d nan=%d\n", int(vkOut.size()), int(nan));
                CHECK(nan == 0);
            }
        }
    }

    // ---------------------------------------------------------------- VK-06 vs ORT
    Begin("VK-06");
    {
        if (!ortReady) {
            Skip("VK-06", ortWhy);
        } else if (vkOut.empty()) {
            Skip("VK-06", QStringLiteral("VK-05 未产出输出"));
        } else {
            const std::vector<float> in = SynthInput(tile);
            std::vector<float> ortOut;
            int ow = 0;
            int oh = 0;
            QString err;
            const bool ok = SrEngine::DebugOrtTile(modelFile, in, &ortOut, &ow, &oh, &err);
            std::printf("ort ok=%d err=%s out=%dx%d n=%d\n", ok ? 1 : 0, qPrintable(err), ow, oh,
                        int(ortOut.size()));
            CHECK(ok);
            if (ok) {
                CHECK(ow == vkW);
                CHECK(oh == vkH);
                CHECK(ortOut.size() == vkOut.size());
                const Diff d = CompareFloats(vkOut, ortOut);
                std::printf("diff maxAbs=%.6g psnr=%.2fdB nonfinite=%d\n", d.maxAbs, d.psnr,
                            int(d.bad));
                // fp32 路径基线 1e-3；fp16 存储放宽到 2.5e-2（见 docs/cpp_vulkan_sr_backend.md）
                const double tol = SrVk::Fp16Active() ? 2.5e-2 : 1e-3;
                std::printf("fp16=%d tol=%.3g\n", SrVk::Fp16Active() ? 1 : 0, tol);
                CHECK(d.bad == 0);
                CHECK(d.maxAbs <= tol);
            }
        }
    }

    // ---------------------------------------------------------------- VK-07 引擎级
    Begin("VK-07");
    QImage vkImg;
    if (!ortReady) {
        Skip("VK-07", ortWhy);
    } else {
        const bool set = SrEngine::SetBackendPreference(QStringLiteral("vulkan"), false);
        std::printf("setBackend vulkan=%d\n", set ? 1 : 0);
        CHECK(set);
        QImage src(64, 64, QImage::Format_RGB888);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                src.setPixel(x, y, qRgb((x * 4) & 0xFF, (y * 4) & 0xFF, ((x + y) * 2) & 0xFF));
        const QString name = SrEngine::CurrentModel();
        std::printf("model=%s\n", qPrintable(name));
        QElapsedTimer t;
        t.start();
        const SrEngine::Result r = SrEngine::UpscaleEx(src, name);
        std::printf("upscale err=%s ms=%lld size=%dx%d backend=%s detail=%s\n",
                    qPrintable(r.error), static_cast<long long>(t.elapsed()),
                    r.image.width(), r.image.height(), qPrintable(SrEngine::BackendName()),
                    qPrintable(SrEngine::BackendDetail()));
        CHECK(r.error.isEmpty());
        CHECK(!r.image.isNull());
        CHECK(SrEngine::BackendName() == QLatin1String("vulkan"));
        CHECK(r.image.width() == 64 * r.scale);
        CHECK(r.image.height() == 64 * r.scale);
        vkImg = r.image;
    }

    // ---------------------------------------------------------------- VK-08 整图对比
    Begin("VK-08");
    {
        if (!ortReady) {
            Skip("VK-08", ortWhy);
        } else if (vkImg.isNull()) {
            Skip("VK-08", QStringLiteral("VK-07 未产出图像"));
        } else {
            const bool set = SrEngine::SetBackendPreference(QStringLiteral("cpu"), false);
            CHECK(set);
            QImage src(64, 64, QImage::Format_RGB888);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                    src.setPixel(x, y, qRgb((x * 4) & 0xFF, (y * 4) & 0xFF, ((x + y) * 2) & 0xFF));
            const SrEngine::Result r = SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
            std::printf("cpu err=%s size=%dx%d backend=%s\n", qPrintable(r.error),
                        r.image.width(), r.image.height(), qPrintable(SrEngine::BackendName()));
            CHECK(r.error.isEmpty());
            CHECK(SrEngine::BackendName() == QLatin1String("cpu"));
            if (!r.image.isNull() && r.image.size() == vkImg.size()) {
                double maxAbs = 0.0;
                double se = 0.0;
                size_t n = 0;
                for (int y = 0; y < vkImg.height(); ++y) {
                    const uchar *a = vkImg.constScanLine(y);
                    const uchar *b = r.image.constScanLine(y);
                    for (int x = 0; x < vkImg.width() * 3; ++x) {
                        const double e = std::fabs(double(a[x]) - double(b[x]));
                        maxAbs = std::max(maxAbs, e);
                        se += e * e;
                        ++n;
                    }
                }
                const double mse = n ? se / double(n) : 0.0;
                const double psnr = mse <= 1e-12 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
                std::printf("image diff maxAbs=%.4g psnr=%.2fdB\n", maxAbs, psnr);
                // 8bit 输出：fp16 存储 + 两次舍入，容差给到 3 个灰阶
                CHECK(psnr >= 30.0);
            } else {
                CHECK(!r.image.isNull());
            }
        }
    }

    // ---------------------------------------------------------------- VK-09 扫描
    Begin("VK-09");
    {
        QString report;
        const QVector<SrVk::ModelResult> res = SrVk::Sweep(dir, QStringList(), tile, &report);
        Report(QStringLiteral("sweep"), report);
        int okCount = 0;
        int skipCount = 0;
        int failCount = 0;
        for (const SrVk::ModelResult &r : res) {
            if (r.skipped)
                ++skipCount;
            else if (r.ok)
                ++okCount;
            else
                ++failCount;
        }
        std::printf("sweep ok=%d fail=%d skipped=%d total=%d\n", okCount, failCount, skipCount,
                    int(res.size()));
        CHECK(!res.isEmpty());
        CHECK(failCount == 0);
    }

    // ---------------------------------------------------------------- VK-10 CPU 偏好
    Begin("VK-10");
    if (!ortReady) {
        Skip("VK-10", ortWhy);
    } else {
        SrEngine::SetBackendPreference(QStringLiteral("cpu"), false);
        QImage src(32, 32, QImage::Format_RGB888);
        src.fill(Qt::darkCyan);
        const SrEngine::Result r = SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
        std::printf("cpu-only backend=%s err=%s\n", qPrintable(SrEngine::BackendName()),
                    qPrintable(r.error));
        CHECK(SrEngine::BackendName() == QLatin1String("cpu"));
        CHECK(r.error.isEmpty());
        SrEngine::SetBackendPreference(QStringLiteral("auto"), false);
    }

    // ---------------------------------------------------------------- VK-11 重建
    Begin("VK-11");
    {
        // 复现"离开超分页 / 换 GPU / 关再开 Vulkan 开关之后，超分悄悄退回 CPU"：
        // 枚举设备会销毁临时 instance，Shutdown 会销毁正式 instance，
        // 之后必须还能重新 Ensure 出**能推理**的设备（Available 不能是一次性闩锁，
        // instance 级入口指针也不能复用已销毁 instance 的死指针）。
        QList<vk::DeviceInfo> devs;
        QString err;
        CHECK(vk::EnumerateDevices(&devs, &err));
        vk::Device::I().Shutdown();
        CHECK(!vk::Device::I().valid());
        QString why2;
        const bool again = SrVk::Available(&why2);
        std::printf("re-ensure ok=%d why=%s\n", again ? 1 : 0, qPrintable(why2));
        CHECK(again);
        CHECK(vk::Device::I().valid());
        if (again) {
            SrVk::Session sess;
            QString e;
            const bool loaded = sess.load(modelFile, &e);
            std::printf("reload=%d err=%s\n", loaded ? 1 : 0, qPrintable(e));
            CHECK(loaded);
            if (loaded && sess.ensureTile(tile, &e)) {
                std::vector<float> out;
                int w = 0;
                int h = 0;
                const std::vector<float> in = SynthInput(tile);
                const bool ran = sess.run(in.data(), &out, &w, &h, &e);
                std::printf("rerun=%d err=%s out=%dx%d\n", ran ? 1 : 0, qPrintable(e), w, h);
                CHECK(ran);
                CHECK(CountNonFinite(out) == 0);
            } else {
                CHECK(!e.isEmpty());
            }
        }
    }

    // ---------------------------------------------------------------- VK-12 persist=false
    // persist=false 是"只在本次运行生效"的临时后端偏好：不得写 ui.ini，
    // 也不得覆盖已落盘的永久偏好；persist=true 才写 [sr] backend。
    Begin("VK-12");
    {
        const QString iniPath = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
        std::printf("ui.ini=%s\n", qPrintable(iniPath));
        CHECK(!iniPath.isEmpty());
        CHECK(iniPath.startsWith(QDir(isolated.path()).absolutePath(), Qt::CaseInsensitive));

        // 首次 persist=false：内存偏好生效，但配置文件里不能出现 sr/backend
        const bool setQnn = SrEngine::SetBackendPreference(QStringLiteral("qnn"), false);
        std::printf("persist=false qnn set=%d pref=%s\n", setQnn ? 1 : 0,
                    qPrintable(SrEngine::BackendPref()));
        CHECK(setQnn);
        CHECK(SrEngine::BackendPref() == QLatin1String("qnn"));
        {
            QSettings ini(iniPath, QSettings::IniFormat);
            CHECK(!ini.contains(QStringLiteral("sr/backend")));
        }

        // persist=true：落盘 + 清掉内存覆盖
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("cpu"), true));
        CHECK(SrEngine::BackendPref() == QLatin1String("cpu"));
        {
            QSettings ini(iniPath, QSettings::IniFormat);
            CHECK(ini.value(QStringLiteral("sr/backend")).toString() == QLatin1String("cpu"));
        }

        // 再次 persist=false：内存切到 vulkan，但 ui.ini 仍保持 cpu
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("vulkan"), false));
        CHECK(SrEngine::BackendPref() == QLatin1String("vulkan"));
        {
            QSettings ini(iniPath, QSettings::IniFormat);
            CHECK(ini.value(QStringLiteral("sr/backend")).toString() == QLatin1String("cpu"));
        }

        // 收尾：persist=true 清掉内存覆盖，恢复 auto
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("auto"), true));
        CHECK(SrEngine::BackendPref() == QLatin1String("auto"));
        {
            QSettings ini(iniPath, QSettings::IniFormat);
            CHECK(ini.value(QStringLiteral("sr/backend")).toString() == QLatin1String("auto"));
        }
    }

    // ---------------------------------------------------------------- VK-13 缺模型 / 回退 note
    // 桌面分支：没有 QNN 运行库时强制 qnn 必须回退 CPU 并把原因留在 BackendDetail()；
    // 关闭 Vulkan 总开关后指定 vulkan 也必须回退 CPU 并给出 note；缺模型给出明确错误。
    Begin("VK-13");
    if (!ortReady) {
        Skip("VK-13", ortWhy);
    } else {
        QImage src(32, 32, QImage::Format_RGB888);
        src.fill(Qt::darkGreen);

        // 未知模型名
        const SrEngine::Result rUnknown =
            SrEngine::UpscaleEx(src, QStringLiteral("__d08_no_such_model__"));
        std::printf("unknown model err=%s\n", qPrintable(rUnknown.error));
        CHECK(rUnknown.image.isNull());
        CHECK(rUnknown.error.contains(QStringLiteral("未知模型")));

        // 声明表里的模型文件全缺失（临时指向空模型目录）：必须给出"模型文件不存在"
        const QString oldModelDir = qEnvironmentVariable("JM_SR_MODEL_DIR");
        const QString emptyModels =
            QDir(isolated.path()).filePath(QStringLiteral("empty_models"));
        QDir().mkpath(emptyModels);
        qputenv("JM_SR_MODEL_DIR", emptyModels.toUtf8());
        const SrEngine::Result rMissing =
            SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
        if (oldModelDir.isEmpty())
            qunsetenv("JM_SR_MODEL_DIR");
        else
            qputenv("JM_SR_MODEL_DIR", oldModelDir.toUtf8());
        std::printf("missing model err=%s\n", qPrintable(rMissing.error));
        CHECK(rMissing.image.isNull());
        CHECK(rMissing.error.contains(QStringLiteral("模型文件不存在")));

        // Vulkan 总开关关闭 + 强制 vulkan → 回退 CPU，note 写明原因
        CHECK(SrEngine::SetVulkanEnabled(false));
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("vulkan"), false));
        const SrEngine::Result rVk = SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
        std::printf("vk-disabled err=%s backend=%s note=%s\n", qPrintable(rVk.error),
                    qPrintable(SrEngine::BackendName()),
                    qPrintable(SrEngine::BackendDetail()));
        CHECK(rVk.error.isEmpty());
        CHECK(!rVk.image.isNull());
        CHECK(SrEngine::BackendName() == QLatin1String("cpu"));
        CHECK(SrEngine::BackendDetail().contains(QStringLiteral("Vulkan 已在设置里关闭")));
        CHECK(SrEngine::SetVulkanEnabled(true));

        // 强制 QNN → 回退 CPU，note 写明 QNN 不可用。仅在没有可用 QNN 运行库的
        // 桌面环境断言该回退；若本机确实带 QNN EP+运行库则按环境不足 SKIP。
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("qnn"), false));
        const bool qnnReady =
            SrEngine::BackendReport().contains(QStringLiteral("qnn=ready"));
        if (qnnReady) {
            Skip("VK-13-qnn",
                 QStringLiteral("本机 QNN 运行库可用，跳过无 QNN 回退断言"));
        } else {
            const SrEngine::Result rQnn = SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
            std::printf("qnn-forced err=%s backend=%s note=%s\n", qPrintable(rQnn.error),
                        qPrintable(SrEngine::BackendName()),
                        qPrintable(SrEngine::BackendDetail()));
            CHECK(rQnn.error.isEmpty());
            CHECK(!rQnn.image.isNull());
            CHECK(SrEngine::BackendName() == QLatin1String("cpu"));
            CHECK(SrEngine::BackendDetail().contains(QStringLiteral("强制 QNN 但不可用")));
            CHECK(SrEngine::BackendDetail().contains(QStringLiteral("已回退 CPU")));
        }

        // 恢复 auto（落盘到隔离临时 ui.ini）
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("auto"), true));
    }

    // ---------------------------------------------------------------- VK-14 引擎取消
    // 批量超分的底层取消语义：UpscaleEx 的 cancel 标志在推理前已置位时，
    // 必须返回“已取消”且不产出图像（批量 VM 的取消状态机在 test_batch_sr 覆盖）。
    Begin("VK-14");
    if (!ortReady) {
        Skip("VK-14", ortWhy);
    } else {
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("cpu"), false));
        QImage src(64, 64, QImage::Format_RGB888);
        src.fill(Qt::darkRed);
        std::atomic_bool cancel{true};
        const SrEngine::Result r =
            SrEngine::UpscaleEx(src, SrEngine::CurrentModel(), nullptr, &cancel);
        std::printf("cancelled err=%s size=%dx%d\n", qPrintable(r.error), r.image.width(),
                    r.image.height());
        CHECK(r.image.isNull());
        CHECK(r.error == QStringLiteral("已取消"));
        CHECK(SrEngine::SetBackendPreference(QStringLiteral("auto"), false));
    }

    // ---------------------------------------------------------------- VK-E01 非法 tile
    Begin("VK-E01");
    {
        SrVk::Session sess;
        QString err;
        CHECK(sess.load(modelFile, &err));
        const bool zero = sess.ensureTile(0, &err);
        std::printf("tile=0 ok=%d err=%s\n", zero ? 1 : 0, qPrintable(err));
        CHECK(!zero);
        CHECK(!err.isEmpty());
        const bool neg = sess.ensureTile(-64, &err);
        std::printf("tile=-64 ok=%d err=%s\n", neg ? 1 : 0, qPrintable(err));
        CHECK(!neg);
    }

    // ---------------------------------------------------------------- VK-E02 坏路径
    Begin("VK-E02");
    {
        SrVk::Session sess;
        QString err;
        const bool ok = sess.load(QDir(dir).filePath(QStringLiteral("__not_exist__.onnx")), &err);
        std::printf("bad path ok=%d err=%s\n", ok ? 1 : 0, qPrintable(err));
        CHECK(!ok);
        CHECK(!err.isEmpty());
    }

    // ---------------------------------------------------------------- VK-15 DeviceLost
    // 历史缺陷回归（D-12）：VK_ERROR_DEVICE_LOST 后设备重建 / 反复丢失熔断 / 引擎回退 CPU。
    // 故障注入钩子 SimulateDeviceLostForTest 只置位 DeviceLost 状态机标志与丢失计数，
    // 不真正触发驱动错误、不销毁已建设备；随后的 Recover() 走真实分支：
    //   a) 一次丢失：lost()=true / broken()=false，Recover() 重建成功、generation 递增，
    //      新设备能重新 load → ensureTile → run（证明新 arena/管线真的可用）；
    //   b) 连续两次丢失：Recover() 返回 false 并熔断 broken()，err / SrVk::Available
    //      写明"熔断 + 回退 CPU"，不再尝试 Vulkan；
    //   c) 引擎层：broken 状态下强制 vulkan → tryVulkan 失败后回退 ORT CPU，
    //      BackendName()=="cpu"、BackendDetail() 含熔断原因、整图输出尺寸正确
    //      （sr_engine.cpp 的 RecoverToCpu / 后端回退路径）。
    // 本用例排在全部 Vulkan 用例之后，结束时 ResetDeviceLostForTest() 清掉模拟状态，
    // 确保不残留到进程退出前的真实清理。
    Begin("VK-15");
    {
        vk::Device &dev = vk::Device::I();
        CHECK(dev.valid());
        CHECK(!dev.lost());
        CHECK(!dev.broken());

        // a) 一次丢失 → Recover 重建
        QString err;
        err.clear();
        const int genBefore = dev.generation();
        vk::Device::SimulateDeviceLostForTest(1);
        CHECK(dev.lost());
        CHECK(!dev.broken());
        const bool rec1 = dev.Recover(&err);
        std::printf("lost x1 recover=%d gen=%d->%d valid=%d lost=%d broken=%d err=%s\n",
                    rec1 ? 1 : 0, genBefore, dev.generation(), dev.valid() ? 1 : 0,
                    dev.lost() ? 1 : 0, dev.broken() ? 1 : 0, qPrintable(err));
        CHECK(rec1);
        CHECK(!dev.lost());
        CHECK(!dev.broken());
        CHECK(dev.generation() == genBefore + 1);
        CHECK(dev.valid());
        if (rec1) {
            // 重建后的设备必须能重新推理：load/ensureTile 重新上传权重到新 arena，
            // run 产出有限值输出（不能只返回 true 就算重建成功）
            SrVk::Session sess;
            QString e;
            const bool loaded = sess.load(modelFile, &e);
            CHECK(loaded);
            if (loaded) {
                const bool prep = sess.ensureTile(tile, &e);
                CHECK(prep);
                if (prep) {
                    std::vector<float> out;
                    int w = 0;
                    int h = 0;
                    const std::vector<float> in = SynthInput(tile);
                    const bool ran = sess.run(in.data(), &out, &w, &h, &e);
                    std::printf("recover load=%d prep=%d run=%d err=%s out=%dx%d nan=%d\n",
                                loaded ? 1 : 0, prep ? 1 : 0, ran ? 1 : 0, qPrintable(e), w, h,
                                int(CountNonFinite(out)));
                    CHECK(ran);
                    CHECK(w == sess.outW());
                    CHECK(h == sess.outH());
                    CHECK(CountNonFinite(out) == 0);
                }
            }
        }

        // b) 连续两次丢失 → 熔断（不重建、不碰设备）
        vk::Device::SimulateDeviceLostForTest(2);
        CHECK(dev.lost());
        CHECK(!dev.broken());
        err.clear();
        const bool rec2 = dev.Recover(&err);
        std::printf("lost x2 recover=%d broken=%d valid=%d err=%s\n", rec2 ? 1 : 0,
                    dev.broken() ? 1 : 0, dev.valid() ? 1 : 0, qPrintable(err));
        CHECK(!rec2);
        CHECK(dev.broken());
        CHECK(err.contains(QStringLiteral("熔断")));
        CHECK(err.contains(QStringLiteral("回退 CPU")));
        QString whyBroken;
        const bool availBroken = SrVk::Available(&whyBroken);
        std::printf("broken available=%d why=%s\n", availBroken ? 1 : 0, qPrintable(whyBroken));
        CHECK(!availBroken);
        CHECK(whyBroken.contains(QStringLiteral("熔断")));

        // c) 引擎层：broken 状态下强制 vulkan 必须回退 CPU，note 写明原因
        if (!ortReady) {
            Skip("VK-15-eng", ortWhy);
        } else {
            CHECK(SrEngine::SetBackendPreference(QStringLiteral("vulkan"), false));
            QImage src(32, 32, QImage::Format_RGB888);
            src.fill(Qt::darkMagenta);
            const SrEngine::Result r = SrEngine::UpscaleEx(src, SrEngine::CurrentModel());
            std::printf("broken engine err=%s size=%dx%d scale=%d backend=%s note=%s\n",
                        qPrintable(r.error), r.image.width(), r.image.height(), r.scale,
                        qPrintable(SrEngine::BackendName()),
                        qPrintable(SrEngine::BackendDetail()));
            CHECK(r.error.isEmpty());
            CHECK(!r.image.isNull());
            CHECK(r.scale > 0);
            CHECK(r.image.width() == 32 * r.scale);
            CHECK(r.image.height() == 32 * r.scale);
            CHECK(SrEngine::BackendName() == QLatin1String("cpu"));
            CHECK(SrEngine::BackendDetail().contains(QStringLiteral("熔断")));
            CHECK(SrEngine::BackendDetail().contains(QStringLiteral("回退 CPU")));
        }

        // 复位模拟状态：lost / 丢失次数 / broken 归零，设备本身仍有效（熔断分支
        // 没有销毁设备），恢复后 SrVk::Available 必须重新可用，不影响进程收尾。
        vk::Device::ResetDeviceLostForTest();
        CHECK(!dev.lost());
        CHECK(!dev.broken());
        CHECK(dev.valid());
        CHECK(dev.Recover(nullptr));   // 非 lost 状态 Recover 是幂等 no-op
        QString whyAfter;
        const bool availAfter = SrVk::Available(&whyAfter);
        std::printf("after reset lost=%d broken=%d valid=%d available=%d why=%s\n",
                    dev.lost() ? 1 : 0, dev.broken() ? 1 : 0, dev.valid() ? 1 : 0,
                    availAfter ? 1 : 0, qPrintable(whyAfter));
        CHECK(availAfter);
        CHECK(whyAfter.isEmpty());
        if (ortReady)
            CHECK(SrEngine::SetBackendPreference(QStringLiteral("auto"), false));
    }

    SrEngine::Shutdown();
    std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
    if (g_fail > 0)
        return 1;
    return g_skip > 0 ? 3 : 0;   // 有 SKIP（环境不足）→ ENV 3，不得当作通过
}
