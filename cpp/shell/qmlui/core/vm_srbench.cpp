#include "vm_srbench.h"

#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

#include "sr_bench.h"

namespace {

QString FormatMs(double ms)
{
    if (ms >= 1000.0)
        return QStringLiteral("%1 s").arg(ms / 1000.0, 0, 'f', 2);
    return QStringLiteral("%1 ms").arg(qRound(ms));
}

// 行内排序权重：最快优先时，有成绩的排前面，其次是失败，最后是没测到的
int RankOf(const QString &state)
{
    if (state == QLatin1String("ok"))
        return 0;
    if (state == QLatin1String("failed"))
        return 1;
    if (state == QLatin1String("testing") || state == QLatin1String("queued"))
        return 2;
    return 3;
}

}  // namespace

SrBenchVm &SrBenchVm::I()
{
    static SrBenchVm vm;
    return vm;
}

SrBenchVm::~SrBenchVm()
{
    // 退出时必须等硬件枚举收工：worker 还活着就去跑静态析构会崩。
    if (loadWatcher_)
        loadWatcher_->waitForFinished();
}

void SrBenchVm::EnsureCatalog()
{
    if (!catalogDirty_ && !catalog_.isEmpty())
        return;
    catalog_ = SrEngine::Catalog();
    catalogDirty_ = false;
}

void SrBenchVm::reload()
{
    if (loading_)
        return;
    loading_ = true;
    emit changed();

    if (!loadWatcher_) {
        loadWatcher_ = new QFutureWatcher<void>(this);
        connect(loadWatcher_, &QFutureWatcher<void>::finished, this, [this] {
            loading_ = false;
            catalogDirty_ = true;
            Rebuild();
        });
    }
    // lambda 不捕获 this：worker 只碰进程级的 SrBench。
    loadWatcher_->setFuture(QtConcurrent::run([] {
        SrBench::EnsureLoaded();
        (void)SrBench::Hardware();
    }));
}

void SrBenchVm::Rebuild()
{
    if (loading_) {
        // 枚举期间 SrBench 的锁被持有，主线程碰它会卡住；先只报 loading。
        emit changed();
        return;
    }

    const SrBench::Progress snap = SrBench::Snapshot();
    const QHash<QString, QHash<QString, SrBench::Sample>> all = SrBench::All();
    hwCache_ = SrBench::Hardware();
    EnsureCatalog();

    running_ = snap.running;
    cancelling_ = snap.cancelling;
    done_ = snap.done;
    total_ = snap.total;
    activeModel_ = snap.activeModel;
    activeHw_ = snap.activeHw;
    hasPending_ = !snap.pending.isEmpty();
    pendingCount_ = snap.pending.size();
    version_ = snap.version;

    // ------------------------------------------------------------ 硬件图例
    hardware_.clear();
    QStringList tags;
    QStringList missing;
    int gpuCount = 0;
    for (const SrEngine::BenchHw &h : hwCache_) {
        if (h.id.startsWith(QLatin1String("gpu")))
            ++gpuCount;
    }
    bool anyAvailable = false;
    for (const SrEngine::BenchHw &h : hwCache_) {
        hardware_.append(QVariantMap{
            {QStringLiteral("id"), h.id},
            {QStringLiteral("shortLabel"), h.shortLabel},
            {QStringLiteral("label"), h.label},
            {QStringLiteral("available"), h.available},
            {QStringLiteral("note"), h.note},
        });
        if (!h.available) {
            missing << QStringLiteral("%1 不可用：%2").arg(h.shortLabel, h.note);
            continue;
        }
        anyAvailable = true;
        // 多块显卡必须点名（GPU0/GPU1 各是哪张卡），否则两列耗时对不上号
        if (gpuCount > 1 && h.id.startsWith(QLatin1String("gpu")))
            tags << QString(h.label).replace(QStringLiteral(" · "), QStringLiteral(" "));
        else
            tags << h.shortLabel;
    }
    if (tags.isEmpty())
        legendText_ = QStringLiteral("没有可用的测试硬件");
    else
        legendText_ = QStringLiteral("测试硬件 %1 · %2×%2 单块")
                          .arg(tags.join(QStringLiteral(" · ")))
                          .arg(kTile);
    if (!missing.isEmpty())
        legendText_ += QStringLiteral("（%1）").arg(missing.join(QStringLiteral("；")));

    // ------------------------------------------------------------ 范围与分组
    groups_.clear();
    QStringList arches;
    for (const SrEngine::ModelInfo &m : catalog_) {
        if (!arches.contains(m.arch))
            arches << m.arch;
    }
    for (const QString &a : arches) {
        int count = 0;
        int installedCount = 0;
        for (const SrEngine::ModelInfo &m : catalog_) {
            if (m.arch != a)
                continue;
            ++count;
            if (m.installed)
                ++installedCount;
        }
        groups_.append(QVariantMap{
            {QStringLiteral("label"), a},
            {QStringLiteral("value"), a},
            {QStringLiteral("count"), count},
            {QStringLiteral("installedCount"), installedCount},
        });
    }
    int installedTotal = 0;
    for (const SrEngine::ModelInfo &m : catalog_) {
        if (m.installed)
            ++installedTotal;
    }
    scopeCounts_ = QVariantMap{
        {QStringLiteral("all"), catalog_.size()},
        {QStringLiteral("installed"), installedTotal},
    };
    canStart_ = !running_ && anyAvailable && !catalog_.isEmpty();

    // ------------------------------------------------------------ 进度文案
    if (snap.running) {
        QString t = QStringLiteral("测试中 %1/%2")
                        .arg(qMin(snap.done + 1, qMax(snap.total, 1)))
                        .arg(snap.total);
        if (!snap.activeModel.isEmpty())
            t += QStringLiteral(" · %1").arg(snap.activeModel);
        if (!snap.activeHw.isEmpty())
            t += QStringLiteral(" · %1").arg(SrBench::HardwareShort(snap.activeHw));
        statusText_ = t;
    } else if (!snap.pending.isEmpty()) {
        statusText_ = snap.lastSummary.isEmpty()
                          ? QStringLiteral("已取消 · 完成 %1/%2").arg(snap.done).arg(snap.total)
                          : snap.lastSummary;
    } else if (!snap.lastSummary.isEmpty()) {
        statusText_ = snap.lastSummary;
    } else {
        statusText_ = QStringLiteral("尚未测速");
    }

    // ------------------------------------------------------------ 结果行
    struct Row {
        QString name;
        QString state;
        double bestMs = 0.0;
        int order = 0;
        QVariantMap map;
    };

    QHash<QString, SrEngine::ModelInfo> infoByName;
    for (const SrEngine::ModelInfo &m : catalog_)
        infoByName.insert(m.name, m);

    QStringList names;
    for (const SrEngine::ModelInfo &m : catalog_)
        names << m.name;
    // 目录里已经没有、但结果里还留着的模型（改名 / 删包）同样要如实显示
    QStringList extra;
    for (auto it = all.constBegin(); it != all.constEnd(); ++it) {
        if (!infoByName.contains(it.key()) && !it.value().isEmpty())
            extra << it.key();
    }
    std::sort(extra.begin(), extra.end());
    names << extra;

    QVector<Row> rows;
    int order = 0;
    for (const QString &name : names) {
        const QHash<QString, SrBench::Sample> res = all.value(name);
        const bool tested = !res.isEmpty();
        const bool active = snap.running && snap.activeModel == name;
        const bool queued = snap.running || snap.pending.contains(name);
        if (!tested && !active && !queued && !requested_.contains(name))
            continue;

        const auto infoIt = infoByName.constFind(name);
        const bool known = infoIt != infoByName.constEnd();

        bool anyOk = false;
        double bestMs = 0.0;
        QString bestHw;
        for (auto it = res.constBegin(); it != res.constEnd(); ++it) {
            if (!it->ok || it->ms <= 0)
                continue;
            if (!anyOk || it->ms < bestMs) {
                bestMs = it->ms;
                bestHw = it.key();
                anyOk = true;
            }
        }

        QVariantList cells;
        for (const SrEngine::BenchHw &h : hwCache_) {
            const auto it = res.constFind(h.id);
            QString state = QStringLiteral("none");
            QString msText;
            QString note;
            if (!h.available) {
                state = QStringLiteral("unavailable");
                note = h.note;
            } else if (it != res.constEnd()) {
                if (it->ok) {
                    state = QStringLiteral("ok");
                    msText = FormatMs(it->ms);
                } else {
                    state = QStringLiteral("failed");
                    note = it->note.isEmpty() ? QStringLiteral("失败") : it->note;
                }
            } else if (active && snap.activeHw == h.id) {
                state = QStringLiteral("testing");
            } else if (active) {
                state = QStringLiteral("queued");
            }
            cells.append(QVariantMap{
                {QStringLiteral("hwId"), h.id},
                {QStringLiteral("shortLabel"), h.shortLabel},
                {QStringLiteral("label"), h.label},
                {QStringLiteral("available"), h.available},
                {QStringLiteral("state"), state},
                {QStringLiteral("msText"), msText},
                {QStringLiteral("note"), note},
                {QStringLiteral("best"), anyOk && h.id == bestHw},
            });
        }

        QString state;
        QString bestText;
        QString note;
        QString summary;
        if (tested && anyOk) {
            state = QStringLiteral("ok");
            bestText = FormatMs(bestMs);
            summary = QStringLiteral("最快 %1 · %2 · tile %3")
                          .arg(SrBench::HardwareShort(bestHw), bestText)
                          .arg(kTile);
        } else if (tested) {
            state = QStringLiteral("failed");
            QStringList notes;
            for (auto it = res.constBegin(); it != res.constEnd(); ++it) {
                if (!it->ok && !it->note.isEmpty() && !notes.contains(it->note))
                    notes << it->note;
            }
            note = notes.join(QStringLiteral("；"));
            summary = note.isEmpty() ? QStringLiteral("全部失败") : note;
        } else if (active) {
            state = QStringLiteral("testing");
            summary = QStringLiteral("测试中…");
        } else if (queued) {
            state = QStringLiteral("queued");
            summary = QStringLiteral("排队中");
        } else {
            state = QStringLiteral("missing");
            if (!known)
                note = QStringLiteral("模型不在当前目录中");
            else if (!infoIt->installed)
                note = QStringLiteral("模型文件未安装，无法测速");
            else
                note = QStringLiteral("没有测到任何结果");
            summary = note;
        }

        QString detail;
        if (known)
            detail = QStringLiteral("%1 · %2× · 降噪 %3 · tile %4")
                         .arg(infoIt->arch)
                         .arg(infoIt->scale)
                         .arg(infoIt->denoise)
                         .arg(kTile);

        Row row;
        row.name = name;
        row.state = state;
        row.bestMs = bestMs;
        row.order = order++;
        row.map = QVariantMap{
            {QStringLiteral("model"), name},
            {QStringLiteral("arch"), known ? infoIt->arch : QString()},
            {QStringLiteral("scale"), known ? infoIt->scale : 0},
            {QStringLiteral("denoise"), known ? infoIt->denoise : 0},
            {QStringLiteral("installed"), known ? infoIt->installed : false},
            {QStringLiteral("tile"), kTile},
            {QStringLiteral("state"), state},
            {QStringLiteral("tested"), tested},
            {QStringLiteral("ok"), anyOk},
            {QStringLiteral("bestMs"), bestMs},
            {QStringLiteral("bestText"), bestText},
            {QStringLiteral("bestHw"), bestHw},
            {QStringLiteral("bestHwLabel"), bestHw.isEmpty() ? QString()
                                                             : SrBench::HardwareShort(bestHw)},
            {QStringLiteral("detail"), detail},
            {QStringLiteral("summary"), summary},
            {QStringLiteral("note"), note},
            {QStringLiteral("cells"), cells},
        };
        rows.push_back(row);
    }

    if (sortFastest_) {
        std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
            const int ra = RankOf(a.state);
            const int rb = RankOf(b.state);
            if (ra != rb)
                return ra < rb;
            if (ra == 0 && a.bestMs != b.bestMs)
                return a.bestMs < b.bestMs;
            return a.order < b.order;
        });
    }

    rows_.clear();
    rows_.reserve(rows.size());
    for (const Row &r : rows)
        rows_.append(r.map);

    emit changed();
}

void SrBenchVm::setSortFastest(bool on)
{
    if (sortFastest_ == on)
        return;
    sortFastest_ = on;
    Rebuild();
}

bool SrBenchVm::start(const QString &scope, const QString &group)
{
    if (loading_) {
        emit toast(QStringLiteral("正在枚举测试硬件，请稍候"), QStringLiteral("text"));
        return false;
    }
    if (SrBench::Snapshot().running) {
        emit toast(QStringLiteral("测速已在进行中"), QStringLiteral("text"));
        return false;
    }
    EnsureCatalog();

    QStringList models;
    for (const SrEngine::ModelInfo &m : catalog_) {
        if (scope == QLatin1String("installed")) {
            if (m.installed)
                models << m.name;
        } else if (scope == QLatin1String("group")) {
            if (!group.isEmpty() && m.arch == group)
                models << m.name;
        } else {
            models << m.name;
        }
    }
    if (models.isEmpty()) {
        emit toast(QStringLiteral("这个范围里没有可测的模型"), QStringLiteral("danger"));
        return false;
    }

    bool anyAvailable = false;
    for (const SrEngine::BenchHw &h : SrBench::Hardware()) {
        if (h.available) {
            anyAvailable = true;
            break;
        }
    }
    if (!anyAvailable) {
        emit toast(QStringLiteral("没有可用的测试硬件"), QStringLiteral("danger"));
        return false;
    }

    if (!SrBench::Start(models)) {
        emit toast(QStringLiteral("测速启动失败（已有任务在跑或没有可用硬件）"),
                   QStringLiteral("danger"));
        return false;
    }
    requested_ = models;
    Rebuild();
    emit toast(QStringLiteral("开始测速：%1 个模型").arg(models.size()), QStringLiteral("text"));
    return true;
}

void SrBenchVm::cancel()
{
    if (loading_ || !SrBench::Snapshot().running)
        return;
    SrBench::Cancel();
    Rebuild();
}

bool SrBenchVm::resume()
{
    if (loading_ || SrBench::Snapshot().running)
        return false;
    if (!SrBench::ResumePending()) {
        emit toast(QStringLiteral("没有未完成的测试"), QStringLiteral("text"));
        return false;
    }
    Rebuild();
    return true;
}

void SrBenchVm::dismissPending()
{
    if (loading_)
        return;
    SrBench::DismissPending();
    Rebuild();
}

bool SrBenchVm::clear()
{
    if (loading_ || SrBench::Snapshot().running) {
        emit toast(QStringLiteral("测速进行中，先停止再清空"), QStringLiteral("danger"));
        return false;
    }
    SrBench::ClearResults();
    requested_.clear();
    Rebuild();
    emit toast(QStringLiteral("已清空测速结果"), QStringLiteral("text"));
    return true;
}

void SrBenchVm::poll()
{
    if (loading_)
        return;
    const SrBench::Progress snap = SrBench::Snapshot();
    if (snap.version == version_ && snap.running == running_)
        return;
    if (running_ && !snap.running)
        catalogDirty_ = true;   // 跑完重新扫一次目录（安装状态可能变过）
    Rebuild();
}
