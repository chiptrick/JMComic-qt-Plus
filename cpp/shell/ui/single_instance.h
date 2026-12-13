// 单实例：第二个进程启动时唤醒已有窗口，自己直接退出。
//
// 服务名带上配置目录的哈希 —— 不同配置目录（测试隔离 / 多开调试）互不干扰，
// 不会出现「测试进程把用户的正式窗口顶出来」。
#pragma once

#include <QString>

#include <functional>

namespace SingleInstance {

QString ServerName();

// 能连上已有实例并把「显示窗口」消息送过去 → true（调用方应立即退出进程）
bool TryActivateExisting(int timeoutMs = 800, QString *err = nullptr);
// 成为主实例：后续连接到达时回调 onShow。失败返回 false 且 err 有原因
bool StartServer(const std::function<void()> &onShow, QString *err = nullptr);
void Stop();
bool Running();

}  // namespace SingleInstance
