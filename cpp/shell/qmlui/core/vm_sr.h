// 超分（QML 单例 Sr）：模型目录 / 模型包安装 / 推理后端 / Tile。
//
// SrEngine 与 SrPlugin 的安装接口是同步阻塞的（内部起事件循环下载），
// 绝不能在 QML 主线程直接调；这里用 QtConcurrent 放到工作线程，进度与结果
// 用 queued 调用回主线程。
#pragma once

#include <QObject>
#include <QVariantList>

#include "vm_srbench.h"

class SrVm : public QObject
{
    Q_OBJECT
    // [{name, file, arch, scale, denoise, tile, note, installed}]
    Q_PROPERTY(QVariantList models READ models NOTIFY changed)
    Q_PROPERTY(QString currentModel READ currentModel NOTIFY changed)
    Q_PROPERTY(QVariantList packages READ packages NOTIFY changed)
    // [{file, name, arch, scale, denoise, state, progress, error, installed}]
    Q_PROPERTY(QVariantList backends READ backends CONSTANT)
    Q_PROPERTY(QString backendPref READ backendPref NOTIFY changed)
    Q_PROPERTY(QString backendName READ backendName NOTIFY changed)
    Q_PROPERTY(QString backendLabel READ backendLabel NOTIFY changed)
    Q_PROPERTY(QString backendDetail READ backendDetail NOTIFY changed)
    Q_PROPERTY(int tilePreference READ tilePreference NOTIFY changed)
    Q_PROPERTY(int tileForModel READ tileForModel NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool anyActive READ anyActive NOTIFY stateChanged)
    // ---- GPU 设备 / CPU 核数 / Vulkan 总开关 ----
    // [{id, label, available, note}]（首次枚举会建 Vulkan 实例，页面打开时再调）
    Q_PROPERTY(QVariantList gpuDevices READ gpuDevices NOTIFY changed)
    Q_PROPERTY(int gpuDevice READ gpuDevice NOTIFY changed)
    Q_PROPERTY(int cpuThreads READ cpuThreads NOTIFY changed)
    Q_PROPERTY(bool vulkanEnabled READ vulkanEnabled NOTIFY changed)
    // 模型测速（子对象：Sr.bench.xxx）。新页面层只在超分页挂这一份，不新开单例。
    Q_PROPERTY(SrBenchVm *bench READ bench CONSTANT)

public:
    static SrVm &I();

    SrBenchVm *bench() const { return bench_; }
    QVariantList models() const { return models_; }
    QString currentModel() const { return currentModel_; }
    QVariantList packages() const { return packages_; }
    QVariantList backends() const { return backends_; }
    QString backendPref() const { return backendPref_; }
    QString backendName() const { return backendName_; }
    QString backendLabel() const { return backendLabel_; }
    QString backendDetail() const { return backendDetail_; }
    int tilePreference() const { return tilePref_; }
    int tileForModel() const { return tileForModel_; }
    QString status() const { return status_; }
    bool busy() const { return busy_; }
    bool anyActive() const { return anyActive_; }
    QVariantList gpuDevices() const { return gpuDevices_; }
    int gpuDevice() const;
    int cpuThreads() const;
    bool vulkanEnabled() const;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool selectModel(const QString &name);
    Q_INVOKABLE bool setBackend(const QString &pref);
    Q_INVOKABLE bool setTile(int tile);
    Q_INVOKABLE void installPackage(const QString &fileOrName);
    Q_INVOKABLE void uninstallPackage(const QString &fileOrName, bool alsoBundled);
    Q_INVOKABLE void refreshManifest();
    // 模型包在下载/校验时由界面轮询刷新进度
    Q_INVOKABLE void poll();
    // 枚举 GPU（会建 Vulkan 实例，页面打开时调一次即可）
    Q_INVOKABLE void refreshGpuDevices();
    // index：-1 = 自动（独显优先），0..15 = 指定物理设备
    Q_INVOKABLE bool setGpuDevice(int index);
    Q_INVOKABLE bool setCpuThreads(int n);
    Q_INVOKABLE bool setVulkanEnabled(bool on);

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    SrVm();
    void Rebuild();

    QVariantList models_;
    QVariantList packages_;
    QVariantList backends_;
    QString currentModel_;
    QString backendPref_;
    QString backendName_;
    QString backendLabel_;
    QString backendDetail_;
    int tilePref_ = 0;
    int tileForModel_ = 0;
    QString status_;
    bool busy_ = false;
    bool anyActive_ = false;
    QVariantList gpuDevices_;
    SrBenchVm *bench_ = nullptr;
};
