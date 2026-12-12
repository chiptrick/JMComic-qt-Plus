// ui.ini 写锁：多个进程/线程同时写同一份配置时的最小互斥。
//
// 为什么需要：设置页、字体、分流、搜索记录、缓存目录各自用 QSettings 打开
// ui.ini 读取-修改-同步；两个实例（或回归/多开）同时保存时，后写的一方会把
// 前一方刚写入的键整段覆盖回去（QSettings 是整文件重写），表现为"设置随机丢失"。
//
// 约定：
//   * 只锁写操作。读操作（Get/Items/Load）不加锁，避免启动时读配置被写锁拖住。
//   * 锁文件固定为 <ui.ini>.cfgwrite.lock（避开 QSettings 自用的 .lock）；tryLock(1000ms)。
//   * 同进程内再用 QMutex 串行化线程，QLockFile 负责跨进程。
//   * 拿不到锁时调用方必须直接返回失败/不改文件，并由这里 qWarning；
//     绝不能"先写再看状态"。
//   * Guard 析构自动解锁；进程崩溃留下的锁由 QLockFile 按 PID 判定为陈旧后回收。
#pragma once

#include <QString>

#include <memory>

class QLockFile;

namespace ConfigLock {

class Guard
{
public:
    // iniPath 为空（配置目录不可用）时视为未加锁，并给出警告。
    explicit Guard(const QString &iniPath);
    ~Guard();

    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;

    bool isLocked() const { return lock_ != nullptr; }

    // <iniPath>.lock：诊断与测试用。
    static QString LockPathFor(const QString &iniPath);

private:
    std::unique_ptr<QLockFile> lock_;
    bool threadHeld_ = false;
};

}  // namespace ConfigLock