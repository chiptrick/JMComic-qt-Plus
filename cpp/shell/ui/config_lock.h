// ui.ini 写锁：多个进程/线程同时写同一份配置时的最小互斥。
//
// 为什么需要：设置页、字体、分流、搜索记录、缓存目录各自用 QSettings 打开
// ui.ini 读取-修改-同步；两个实例（或回归/多开）同时保存时，后写的一方会把
// 前一方刚写入的键整段覆盖回去（QSettings 是整文件重写），表现为"设置随机丢失"。
//
// 约定：
//   * 只锁写操作。读操作（Get/Items/Load）不加锁，避免启动时读配置被写锁拖住。
//   * 锁文件固定为 <ui.ini>.cfgwrite.lock（避开 QSettings 自用的 .lock）；tryLock(1000ms)。
//   * 同进程内再用公平互斥串行化线程，QLockFile 负责跨进程。
//   * 拿不到锁时调用方必须直接返回失败/不改文件，并由这里 qWarning；
//     绝不能"先写再看状态"。
//   * Guard 析构自动解锁；进程崩溃留下的锁由 QLockFile 按 PID 判定为陈旧后回收。
//
// 实现放在头文件里（内联）：锁的超时常量、锁文件路径与进程内互斥只有一份，
// 这样不链接 config_lock.cpp 的目标（如 host_test_data_migrator）也能直接复用，
// 不会出现两套各自为政的"写锁"。
#pragma once

#include <QLockFile>
#include <QString>
#include <QtGlobal>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace ConfigLock {

namespace detail {

constexpr int kLockTimeoutMs = 1000;
// 与 QLockFile 默认值一致：正常进程持锁时间远小于它；崩溃进程的锁由
// "PID 是否还在运行"判定，不依赖这个超时。
constexpr int kStaleLockMs = 30000;

// 同进程写锁：带超时的公平（FIFO）互斥。
// 为什么不用 QMutex::tryLock(timeout) 或"睡眠轮询"：
//   * 实测 Qt 6.12/Windows 的 QMutex::tryLock(timeout) 在另一线程"释放后立刻
//     重新加锁"的紧循环里会丢失唤醒/被插队，等到超时返回 false，把本可成功的
//     写白白丢掉（既有两线程写压测因此偶发 lockedOut）；
//   * 单纯 sleep 轮询也会被立即重抢的线程饿死。
// 这里给每个等待者发一个递增票号，只有队首且锁空闲时才能拿到锁；释放后
// 新来的写者必须排在已有等待者后面，等待者在超时内一定能拿到锁。
// 同线程重入则等满超时后返回 false（不会自锁）。
class ThreadLock
{
public:
    bool TryAcquire(int timeoutMs)
    {
        const auto self = std::this_thread::get_id();
        const auto timeout = std::chrono::milliseconds(timeoutMs);
        std::unique_lock<std::mutex> lk(mutex_);
        if (locked_ && owner_ == self) {
            // 同线程重入：自己不会释放，等满超时后返回失败（与旧行为一致）
            cv_.wait_for(lk, timeout, [this] { return !locked_; });
            if (locked_)
                return false;
        }
        if (!locked_ && waiters_.empty()) {
            locked_ = true;
            owner_ = self;
            return true;
        }
        const std::uint64_t ticket = nextTicket_++;
        waiters_.insert(ticket);
        const bool acquired = cv_.wait_for(lk, timeout, [this, ticket] {
            return !locked_ && !waiters_.empty() && *waiters_.begin() == ticket;
        });
        if (!acquired || locked_) {
            waiters_.erase(ticket);
            // 队首超时离开后要让新的队首立刻有机会检查（锁若是空闲的）
            cv_.notify_all();
            return false;
        }
        waiters_.erase(ticket);
        locked_ = true;
        owner_ = self;
        return true;
    }

    void Release()
    {
        std::lock_guard<std::mutex> lk(mutex_);
        locked_ = false;
        owner_ = std::thread::id();
        cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool locked_ = false;
    std::set<std::uint64_t> waiters_;   // 按票号排序的等待队列（队首 = begin）
    std::uint64_t nextTicket_ = 0;
    std::thread::id owner_;
};

// inline 函数里的静态局部变量在整个程序里只有一个实例，所有包含本头的
// 翻译单元共享同一把进程内互斥。
inline ThreadLock &ProcessLock()
{
    static ThreadLock lock;
    return lock;
}

}  // namespace detail

class Guard
{
public:
    // iniPath 为空（配置目录不可用）时视为未加锁，并给出警告。
    explicit Guard(const QString &iniPath)
    {
        if (iniPath.isEmpty()) {
            qWarning("config-lock: 配置路径不可用，本次写入已跳过");
            return;
        }
        threadHeld_ = detail::ProcessLock().TryAcquire(detail::kLockTimeoutMs);
        if (!threadHeld_) {
            qWarning("config-lock: 同进程写锁被占用，本次不修改 %s", qPrintable(iniPath));
            return;
        }

        auto lock = std::make_unique<QLockFile>(LockPathFor(iniPath));
        lock->setStaleLockTime(detail::kStaleLockMs);
        if (!lock->tryLock(detail::kLockTimeoutMs)) {
            if (lock->error() == QLockFile::LockFailedError) {
                qWarning("config-lock: 写入锁被占用（等待 %dms 超时），本次不修改 %s",
                         detail::kLockTimeoutMs, qPrintable(iniPath));
            } else {
                qWarning("config-lock: 获取写入锁失败 error=%d path=%s",
                         int(lock->error()), qPrintable(iniPath));
            }
            // 线程锁由析构函数按 threadHeld_ 释放
            return;
        }
        lock_ = std::move(lock);
    }

    ~Guard()
    {
        // 先释放 QLockFile 再解线程锁：反过来会让同进程的下一个写者在锁文件
        // 还没删除时就去抢锁，白等一个超时。
        lock_.reset();
        if (threadHeld_) {
            threadHeld_ = false;
            detail::ProcessLock().Release();
        }
    }

    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;

    bool isLocked() const { return lock_ != nullptr; }

    // <iniPath>.cfgwrite.lock：诊断与测试用。
    static QString LockPathFor(const QString &iniPath)
    {
        return iniPath + QStringLiteral(".cfgwrite.lock");
    }

private:
    std::unique_ptr<QLockFile> lock_;
    bool threadHeld_ = false;
};

}  // namespace ConfigLock
