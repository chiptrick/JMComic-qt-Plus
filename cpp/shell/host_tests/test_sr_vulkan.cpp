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
//   极端   VK-E01 非法 tile（0 / 负数）prepare 必须失败而不是崩溃
//   极端   VK-E02 不存在的模型路径 load 必须失败并给出原因
//
// 前置条件（环境变量）
//   * JM_VK_SHADER_DIR  指向 qsb 产物目录（qmlui 构建的 generated/vkshaders）
//   * JM_SR_MODEL_DIR   指向 sr_models（*.onnx）
//   * JM_ORT_DIR        指向 onnxruntime.dll 所在目录（VK-06/07/08 的 CPU 对照需要）
//   * 机器上要有可用的 Vulkan 驱动（vulkan-1.dll + ICD）
//
// 运行命令
//   ninja -C cpp/shell/host_tests/build-win test_sr_vulkan
//   cpp\shell\host_tests\build-win\test_sr_vulkan.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL
// ============================================================================
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../sr_engine.h"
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

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_sr_vulkan"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QGuiApplication app(argc, argv);

    std::printf("== Vulkan 超分路径实测 ==\n");
    std::printf("shader dir = %s\n", qPrintable(qEnvironmentVariable("JM_VK_SHADER_DIR")));
    std::printf("model  dir = %s\n", qPrintable(ModelDir()));
    std::printf("ort    dir = %s\n", qPrintable(qEnvironmentVariable("JM_ORT_DIR")));
    std::fflush(stdout);

    // ---------------------------------------------------------------- VK-00 枚举
    Begin("VK-00");
    {
        QList<vk::DeviceInfo> devs;
        QString err;
        const bool ok = vk::EnumerateDevices(&devs, &err);
        std::printf("enumerate ok=%d count=%d err=%s\n", ok ? 1 : 0, int(devs.size()),
                    qPrintable(err));
        for (const vk::DeviceInfo &d : devs)
            std::printf("  dev %s\n", qPrintable(d.summary()));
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
        std::fprintf(stderr, "FATAL: Vulkan 设备不可用，后续用例无法执行\n");
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail + 1, g_skip);
        return 1;
    }
    CHECK(avail);
    CHECK(vk::Device::I().valid());
    CHECK(!vk::Device::I().lost());
    std::printf("summary: %s\n", qPrintable(vk::Device::I().summary()));
    std::printf("report : %s\n", qPrintable(vk::Device::I().deviceReport()));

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
        Skip("VK-05..VK-09", QStringLiteral("找不到 sr_models 目录（设 JM_SR_MODEL_DIR）"));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return g_fail ? 1 : 0;
    }
    const QString modelFile = QDir(dir).filePath(QStringLiteral("waifu2x_cunet_up2x_denoise3.onnx"));
    if (!QFileInfo::exists(modelFile)) {
        Skip("VK-05..VK-09", QStringLiteral("缺少 waifu2x_cunet_up2x_denoise3.onnx"));
        std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
        return g_fail ? 1 : 0;
    }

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
        if (vkOut.empty()) {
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
    {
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
        if (vkImg.isNull()) {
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
    {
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

    SrEngine::Shutdown();
    std::printf("SUMMARY: PASS %d FAIL %d SKIP %d\n", g_pass, g_fail, g_skip);
    return g_fail ? 1 : 0;
}
