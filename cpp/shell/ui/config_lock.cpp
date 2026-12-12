#include "config_lock.h"

#include <QLockFile>
#include <QMutex>
#include <QVariant>

namespace ConfigLock {

namespace {

QMutex g_mutex;

constexpr int kLockTimeoutMs = 1000;
// 与 QLockFile 默认值一致：正常进程持锁时间远小于它；崩溃进程的锁由
// "PID 是否还在运行"判定，不依赖这个超时。
constexpr int kStaleLockMs = 30000;

}  // namespace

QString Guard::LockPathFor(const QString &iniPath)
{
    return iniPath + QStringLiteral(".cfgwrite.lock");
}

Guard::Guard(const QString &iniPath)
{
    if (iniPath.isEmpty()) {
        qWarning("config-lock: 配置路径不可用，本次写入已跳过");
        return;
    }
    threadHeld_ = g_mutex.tryLock(kLockTimeoutMs);
    if (!threadHeld_) {
        qWarning("config-lock: 同进程写锁被占用，本次不修改 %s", qPrintable(iniPath));
        return;
    }

    auto lock = std::make_unique<QLockFile>(LockPathFor(iniPath));
    lock->setStaleLockTime(kStaleLockMs);
    if (!lock->tryLock(kLockTimeoutMs)) {
        if (lock->error() == QLockFile::LockFailedError) {
            qWarning("config-lock: 写入锁被占用（等待 %dms 超时），本次不修改 %s",
                     kLockTimeoutMs, qPrintable(iniPath));
        } else {
            qWarning("config-lock: 获取写入锁失败 error=%d path=%s",
                     int(lock->error()), qPrintable(iniPath));
        }
        return;
    }
    lock_ = std::move(lock);
}

Guard::~Guard()
{
    if (threadHeld_) {
        threadHeld_ = false;
        g_mutex.unlock();
    }
}

}  // namespace ConfigLock