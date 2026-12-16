#include "vm_sr.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include "sr_engine.h"
#include "sr_plugin.h"

namespace {

// 后端偏好取值（与 SrEngine::BackendPref 的规范化值一致）
QVariantList BackendOptions()
{
    QVariantList out = {
        QVariantMap{{QStringLiteral("label"), QStringLiteral("自动（NPU → GPU → CPU）")},
                    {QStringLiteral("value"), QStringLiteral("auto")}},
        QVariantMap{{QStringLiteral("label"), QStringLiteral("CPU（ONNX Runtime）")},
                    {QStringLiteral("value"), QStringLiteral("cpu")}},
        QVariantMap{{QStringLiteral("label"), QStringLiteral("QNN（NPU）")},
                    {QStringLiteral("value"), QStringLiteral("qnn")}},
        QVariantMap{{QStringLiteral("label"), QStringLiteral("Vulkan（GPU）")},
                    {QStringLiteral("value"), QStringLiteral("vulkan")}},
    };
#ifndef Q_OS_ANDROID
    // Intel OpenVINO 插件 EP 只在 Windows 桌面分发（Android 上没有对应 .dll 插件）
    out.append(QVariantMap{{QStringLiteral("label"), QStringLiteral("OpenVINO NPU")},
                           {QStringLiteral("value"), QStringLiteral("ov-npu")}});
    out.append(QVariantMap{{QStringLiteral("label"), QStringLiteral("OpenVINO XPU")},
                           {QStringLiteral("value"), QStringLiteral("xpu")}});
#endif
    return out;
}

}  // namespace

SrVm &SrVm::I()
{
    static SrVm vm;
    return vm;
}

SrVm::SrVm()
{
    backends_ = BackendOptions();
    bench_ = &SrBenchVm::I();
    // 不在构造期扫模型目录：SrEngine::Catalog()/SrPlugin::Catalog() 会 stat
    // 几十个模型并读取清单，冷启动时能占住主线程近一秒（真机更大）。
    // PageSr 打开时会调用 Sr.refresh()，这里保持空状态即可。
}

void SrVm::Rebuild()
{
    models_.clear();
    const QVector<SrEngine::ModelInfo> cat = SrEngine::Catalog();
    for (const SrEngine::ModelInfo &m : cat) {
        models_.append(QVariantMap{
            {QStringLiteral("name"), m.name},
            {QStringLiteral("file"), m.file},
            {QStringLiteral("arch"), m.arch},
            {QStringLiteral("scale"), m.scale},
            {QStringLiteral("denoise"), m.denoise},
            {QStringLiteral("tile"), m.tile},
            {QStringLiteral("note"), m.note},
            {QStringLiteral("installed"), m.installed},
        });
    }

    packages_.clear();
    const QHash<QString, SrPlugin::StatusEntry> snap = SrPlugin::StatusSnapshot();
    const QVector<SrPlugin::Package> pkgs = SrPlugin::Catalog(cat);
    for (const SrPlugin::Package &p : pkgs) {
        const auto it = snap.constFind(p.file);
        const QString state = it != snap.constEnd() && it->state != QLatin1String("idle")
                                  ? it->state
                                  : (p.installed ? QStringLiteral("installed")
                                                 : QStringLiteral("not_installed"));
        const int progress = it != snap.constEnd() ? it->progress : -1;
        packages_.append(QVariantMap{
            {QStringLiteral("file"), p.file},
            {QStringLiteral("name"), p.name},
            {QStringLiteral("arch"), p.arch},
            {QStringLiteral("scale"), p.scale},
            {QStringLiteral("denoise"), p.denoise},
            {QStringLiteral("sha256"), p.sha256},
            {QStringLiteral("installed"), p.installed},
            {QStringLiteral("inPluginDir"), p.inPluginDir},
            {QStringLiteral("state"), state},
            {QStringLiteral("progress"), progress},
            {QStringLiteral("error"), p.error},
        });
    }

    currentModel_ = SrEngine::CurrentModel();
    backendPref_ = SrEngine::BackendPref();
    // 界面刷新必须用非阻塞读：推理期间（阅读器自动超分 / 批量超分在跑）引擎锁被整段
    // 占用，带锁的 getter 会把整个页面卡死；TileForCurrentModel 还会同步建会话。
    backendName_ = SrEngine::BackendNameLite();
    backendLabel_ = SrEngine::BackendLabelLite();
    backendDetail_ = SrEngine::BackendDetailLite();
    tilePref_ = SrEngine::TilePreference();
    tileForModel_ = SrEngine::TileForCurrentModelLite();
    // LightStatus 是轻量接口；Available()/Status() 会同步建会话（可能卡数秒），不用。
    status_ = SrEngine::LightStatus();
    anyActive_ = SrPlugin::AnyActive();

    emit changed();
}

void SrVm::refresh()
{
    Rebuild();
}

bool SrVm::selectModel(const QString &name)
{
    if (!SrEngine::SetModel(name)) {
        emit toast(QStringLiteral("模型不可用：%1").arg(name), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    emit toast(QStringLiteral("已切换模型：%1").arg(name), QStringLiteral("success"));
    return true;
}

bool SrVm::setBackend(const QString &pref)
{
    if (!SrEngine::SetBackendPreference(pref, true)) {
        emit toast(QStringLiteral("后端不可用：%1").arg(pref), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    return true;
}

bool SrVm::setTile(int tile)
{
    if (!SrEngine::SetTilePreference(tile)) {
        emit toast(QStringLiteral("Tile 设置未生效"), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    return true;
}

void SrVm::installPackage(const QString &fileOrName)
{
    if (busy_)
        return;
    busy_ = true;
    emit stateChanged();

    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, fileOrName] {
        const bool ok = watcher->result();
        watcher->deleteLater();
        busy_ = false;
        Rebuild();
        emit stateChanged();
        emit toast(ok ? QStringLiteral("模型包已安装：%1").arg(fileOrName)
                      : QStringLiteral("安装失败：%1").arg(fileOrName),
                   ok ? QStringLiteral("success") : QStringLiteral("danger"));
    });

    // 进度回调在 worker 线程里触发，用 queued 调用回主线程刷新界面
    watcher->setFuture(QtConcurrent::run([this, fileOrName] {
        QString err;
        return SrPlugin::Install(
            fileOrName,
            [this](qint64 done, qint64 total) {
                QMetaObject::invokeMethod(
                    this,
                    [this, done, total] {
                        Q_UNUSED(done)
                        Q_UNUSED(total)
                        // 进度细节由 poll() 读 StatusSnapshot 呈现，这里只触发一次刷新
                        emit stateChanged();
                    },
                    Qt::QueuedConnection);
            },
            [] { return false; }, &err);
    }));
}

void SrVm::uninstallPackage(const QString &fileOrName, bool alsoBundled)
{
    if (busy_)
        return;
    busy_ = true;
    emit stateChanged();

    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, fileOrName] {
        const bool ok = watcher->result();
        watcher->deleteLater();
        busy_ = false;
        Rebuild();
        emit stateChanged();
        emit toast(ok ? QStringLiteral("已卸载：%1").arg(fileOrName)
                      : QStringLiteral("卸载失败：%1").arg(fileOrName),
                   ok ? QStringLiteral("text") : QStringLiteral("danger"));
    });
    watcher->setFuture(QtConcurrent::run([fileOrName, alsoBundled] {
        QString err;
        return SrPlugin::Uninstall(fileOrName, alsoBundled, &err);
    }));
}

void SrVm::refreshManifest()
{
    QString err;
    const bool ok = SrPlugin::RefreshManifest(&err);
    Rebuild();
    emit toast(ok ? QStringLiteral("模型清单已刷新")
                  : QStringLiteral("清单刷新失败：%1").arg(err),
               ok ? QStringLiteral("success") : QStringLiteral("danger"));
}

void SrVm::poll()
{
    if (!SrPlugin::AnyActive() && !anyActive_)
        return;
    Rebuild();
    emit stateChanged();
}

int SrVm::gpuDevice() const { return SrEngine::GpuDevicePreference(); }
int SrVm::cpuThreads() const { return SrEngine::CpuThreads(); }
bool SrVm::vulkanEnabled() const { return SrEngine::VulkanEnabled(); }

void SrVm::refreshGpuDevices()
{
    gpuDevices_.clear();
    const QVector<SrEngine::BenchHw> hw = SrEngine::BenchHardware();
    for (const SrEngine::BenchHw &h : hw) {
        // 只列 GPU：NPU / CPU 不在「GPU 设备」这个下拉里
        if (!h.id.startsWith(QLatin1String("gpu")))
            continue;
        gpuDevices_.append(QVariantMap{
            {QStringLiteral("id"), h.id},
            {QStringLiteral("label"), h.label},
            {QStringLiteral("available"), h.available},
            {QStringLiteral("note"), h.note},
        });
    }
    emit changed();
}

bool SrVm::setGpuDevice(int index)
{
    if (!SrEngine::SetGpuDevicePreference(index)) {
        emit toast(QStringLiteral("GPU 设备设置未生效"), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    emit toast(index < 0 ? QStringLiteral("已恢复自动挑选 GPU")
                         : QStringLiteral("已指定 GPU %1（下次推理生效）").arg(index),
               QStringLiteral("success"));
    return true;
}

bool SrVm::setCpuThreads(int n)
{
    if (!SrEngine::SetCpuThreads(n)) {
        emit toast(QStringLiteral("CPU 线程数设置未生效"), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    emit toast(n <= 0 ? QStringLiteral("已恢复自动线程数")
                      : QStringLiteral("CPU 线程数已设为 %1").arg(n),
               QStringLiteral("success"));
    return true;
}

bool SrVm::setVulkanEnabled(bool on)
{
    if (!SrEngine::SetVulkanEnabled(on)) {
        emit toast(QStringLiteral("Vulkan 开关设置未生效"), QStringLiteral("danger"));
        return false;
    }
    Rebuild();
    emit toast(on ? QStringLiteral("Vulkan 加速已开启") : QStringLiteral("Vulkan 加速已关闭"),
               QStringLiteral("success"));
    return true;
}
