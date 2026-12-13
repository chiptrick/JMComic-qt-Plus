#include "cache_manager.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

#include "ui_prefs.h"

namespace {

constexpr qint64 kDayMs = 24LL * 60 * 60 * 1000;

}  // namespace

QVector<CacheManager::Entry> CacheManager::Scan(const QString &root)
{
    QVector<Entry> out;
    if (root.isEmpty() || !QFileInfo::exists(root))
        return out;
    QDirIterator it(root, QDir::Files | QDir::NoDotAndDotDot | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo fi(path);
        if (!fi.isFile())
            continue;
        Entry e;
        e.path = path;
        e.size = fi.size();
        e.lastModifiedMs = fi.lastModified().toMSecsSinceEpoch();
        out.append(e);
    }
    return out;
}

qint64 CacheManager::TotalBytes(const QVector<Entry> &entries)
{
    qint64 total = 0;
    for (const Entry &e : entries)
        total += e.size;
    return total;
}

CacheManager::Plan CacheManager::PlanLru(const QVector<Entry> &entries, const Policy &policy,
                                         qint64 nowMs)
{
    Plan plan;
    if (entries.isEmpty())
        return plan;
    if (policy.maxBytes <= 0 && policy.maxDays <= 0)
        return plan;

    QVector<Entry> sorted = entries;
    std::stable_sort(sorted.begin(), sorted.end(), [](const Entry &a, const Entry &b) {
        if (a.lastModifiedMs != b.lastModifiedMs)
            return a.lastModifiedMs < b.lastModifiedMs;
        return a.path < b.path;
    });

    qint64 remaining = TotalBytes(sorted);
    const qint64 cutoff = policy.maxDays > 0 ? nowMs - qint64(policy.maxDays) * kDayMs : 0;
    for (const Entry &e : sorted) {
        bool drop = false;
        if (policy.maxDays > 0 && e.lastModifiedMs < cutoff)
            drop = true;
        else if (policy.maxBytes > 0 && remaining > policy.maxBytes)
            drop = true;
        if (!drop)
            continue;
        plan.paths << e.path;
        plan.bytes += e.size;
        remaining -= e.size;
    }
    return plan;
}

int CacheManager::Apply(const Plan &plan, qint64 *removedBytes)
{
    int removed = 0;
    qint64 bytes = 0;
    for (const QString &p : plan.paths) {
        const qint64 size = QFileInfo(p).size();
        if (QFile::remove(p)) {
            ++removed;
            bytes += size;
        }
    }
    if (removedBytes)
        *removedBytes = bytes;
    return removed;
}

CacheManager::Policy CacheManager::CurrentPolicy()
{
    Policy p;
    const int mb = UiPrefs::GetInt(QStringLiteral("cacheMaxMb"), 0);
    p.maxBytes = mb > 0 ? qint64(mb) * 1024 * 1024 : 0;
    p.maxDays = UiPrefs::GetInt(QStringLiteral("cacheMaxDays"), 0);
    if (p.maxDays < 0)
        p.maxDays = 0;
    return p;
}

void CacheManager::SetPolicy(const Policy &policy)
{
    const qint64 mb = policy.maxBytes > 0 ? policy.maxBytes / (1024 * 1024) : 0;
    UiPrefs::Set(QStringLiteral("cacheMaxMb"), int(mb));
    UiPrefs::Set(QStringLiteral("cacheMaxDays"), qMax(0, policy.maxDays));
}

qint64 CacheManager::Enforce(const QString &root, int *removedFiles)
{
    const QVector<Entry> entries = Scan(root);
    const Plan plan = PlanLru(entries, CurrentPolicy(), QDateTime::currentMSecsSinceEpoch());
    qint64 bytes = 0;
    const int n = Apply(plan, &bytes);
    if (removedFiles)
        *removedFiles = n;
    return bytes;
}

QString CacheManager::FormatSize(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(double(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}
