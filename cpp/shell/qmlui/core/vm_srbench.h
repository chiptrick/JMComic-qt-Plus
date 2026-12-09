// 模型测速（QML 侧状态层）。
//
// 内核 SrBench（ui/sr_bench.*）是进程级状态 + 工作线程，界面只能靠轮询
// Snapshot() 取进度与结果；这里把它包成一份可直接绑定的快照：
// 硬件图例 / 可选范围 / 结果行（每个模型 × 每块硬件）/ 进度文案。
//
// 阻塞点与线程约定：
//   * SrBench::Hardware() 首次调用会建 Vulkan 实例并探测 QNN，而且枚举期间
//     SrBench 的锁被持有（Snapshot()/All() 也会被挡住），所以枚举必须放工作
//     线程，枚举期间主线程一律不碰 SrBench —— loading_ 就是这个闸门。
//   * 测速本身由 SrBench::Start() 自己在后台跑，这里只负责发起 / 停止 / 轮询。
//   * 落盘沿用 SrBench 自己的逻辑（跑完写 ui.ini，签名不符自动作废），这里
//     不另造一套。
#pragma once

#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "sr_engine.h"

class SrBenchVm : public QObject
{
    Q_OBJECT
    // [{id, shortLabel, label, available, note}]
    Q_PROPERTY(QVariantList hardware READ hardware NOTIFY changed)
    // [{label, value, count, installedCount}] —— 按架构分组
    Q_PROPERTY(QVariantList groups READ groups NOTIFY changed)
    // {all: n, installed: n}
    Q_PROPERTY(QVariantMap scopeCounts READ scopeCounts NOTIFY changed)
    // [{model, arch, scale, denoise, installed, tile, state, tested, ok, bestMs,
    //   bestText, bestHw, bestHwLabel, detail, summary, note, cells: [...]}]
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool cancelling READ cancelling NOTIFY changed)
    Q_PROPERTY(bool canStart READ canStart NOTIFY changed)
    Q_PROPERTY(int done READ done NOTIFY changed)
    Q_PROPERTY(int total READ total NOTIFY changed)
    Q_PROPERTY(QString activeModel READ activeModel NOTIFY changed)
    Q_PROPERTY(QString activeHw READ activeHw NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(QString legendText READ legendText NOTIFY changed)
    Q_PROPERTY(bool hasPending READ hasPending NOTIFY changed)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY changed)
    Q_PROPERTY(bool sortFastest READ sortFastest WRITE setSortFastest NOTIFY changed)
    Q_PROPERTY(int tile READ tile CONSTANT)

public:
    static SrBenchVm &I();
    ~SrBenchVm() override;

    QVariantList hardware() const { return hardware_; }
    QVariantList groups() const { return groups_; }
    QVariantMap scopeCounts() const { return scopeCounts_; }
    QVariantList rows() const { return rows_; }
    bool loading() const { return loading_; }
    bool running() const { return running_; }
    bool cancelling() const { return cancelling_; }
    bool canStart() const { return canStart_; }
    int done() const { return done_; }
    int total() const { return total_; }
    QString activeModel() const { return activeModel_; }
    QString activeHw() const { return activeHw_; }
    QString statusText() const { return statusText_; }
    QString legendText() const { return legendText_; }
    bool hasPending() const { return hasPending_; }
    int pendingCount() const { return pendingCount_; }
    bool sortFastest() const { return sortFastest_; }
    int tile() const { return kTile; }

    void setSortFastest(bool on);

    // 首次进入 / 手动刷新：读回落盘结果并枚举硬件（工作线程）。
    Q_INVOKABLE void reload();
    // scope：all（全部目录）| installed（已安装）| group（按架构，配合 group）
    Q_INVOKABLE bool start(const QString &scope, const QString &group = QString());
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool resume();
    Q_INVOKABLE void dismissPending();
    Q_INVOKABLE bool clear();
    // 界面定时调用：版本号变了才重绘
    Q_INVOKABLE void poll();

signals:
    void changed();
    void toast(QString text, QString tone);

private:
    SrBenchVm() = default;
    void Rebuild();
    void EnsureCatalog();

    static constexpr int kTile = 192;

    QVariantList hardware_;
    QVariantList groups_;
    QVariantMap scopeCounts_;
    QVariantList rows_;

    bool loading_ = false;
    bool running_ = false;
    bool cancelling_ = false;
    bool canStart_ = false;
    int done_ = 0;
    int total_ = 0;
    QString activeModel_;
    QString activeHw_;
    QString statusText_;
    QString legendText_;
    bool hasPending_ = false;
    int pendingCount_ = 0;
    bool sortFastest_ = true;

    quint64 version_ = 0;
    bool catalogDirty_ = true;
    QStringList requested_;   // 最近一次发起测速的模型（补「无结果」行，不静默丢）
    QVector<SrEngine::ModelInfo> catalog_;
    QVector<SrEngine::BenchHw> hwCache_;
    QFutureWatcher<void> *loadWatcher_ = nullptr;
};
