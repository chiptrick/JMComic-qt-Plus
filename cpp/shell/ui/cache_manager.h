// 缓存管理：容量上限 / 天数上限 / LRU 清理 / 占用统计。
//
// 口径：
//   * maxDays > 0：最后修改时间早于「现在 - maxDays」的文件先删；
//   * maxBytes > 0：剩下的按最后修改时间从旧到新删，直到总占用不超过上限；
//   * 两项都为 0 = 不清理（只统计占用）。
// 只删文件、不删目录：目录里可能还有别的进程在写，删空目录收益极小。
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace CacheManager {

struct Entry {
    QString path;
    qint64 size = 0;
    qint64 lastModifiedMs = 0;
};

struct Policy {
    qint64 maxBytes = 0;   // 0 = 不限
    int maxDays = 0;       // 0 = 不限
};

struct Plan {
    QStringList paths;
    qint64 bytes = 0;
};

// 递归扫描 root 下的普通文件（root 不存在时返回空）
QVector<Entry> Scan(const QString &root);
qint64 TotalBytes(const QVector<Entry> &entries);
// 纯函数：给定条目与策略，算出该删哪些（LRU：最久未修改的先删）
Plan PlanLru(const QVector<Entry> &entries, const Policy &policy, qint64 nowMs);
// 执行删除，返回真正删掉的文件数
int Apply(const Plan &plan, qint64 *removedBytes = nullptr);

Policy CurrentPolicy();
void SetPolicy(const Policy &policy);
// 扫描 + 规划 + 执行；返回删除字节数
qint64 Enforce(const QString &root, int *removedFiles = nullptr);

QString FormatSize(qint64 bytes);

}  // namespace CacheManager
