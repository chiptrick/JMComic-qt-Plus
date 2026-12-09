// 会话落库：把"已登录"状态写进用户配置目录，下次启动自动恢复。
//
// 存 UI 展示字段（用户名 / 称号 / J Coins / 等级 / 收藏数 / 屏蔽词）与真实登录
// 拿到的 AVS cookie；**不存密码**。AVS 是服务端下发的会话凭证，等价于登录态，
// 所以这个文件本身要按敏感文件对待（当前明文 INI，见 docs 里的风险说明）。
//
// 位置与 ui.ini 同目录（QStandardPaths::AppConfigLocation），Windows 上是
// %APPDATA%/JMComic/JMComic/session.ini，测试用 APPDATA 隔离。
#pragma once

#include <QString>

namespace SessionStore {

// 读取并应用到 UserSession::Ref()；文件不存在时保持未登录。
void Load();

// 把当前 UserSession::Ref() 写回磁盘（登录成功后调用）。
void Save();

// 清除会话（AVS / uid / 账号展示字段）并把内存状态重置为未登录。
// 本地偏好（屏蔽词、分流展示名）不受影响：Clear 只清账号相关字段，
// 然后照常写回 session.ini（loggedIn=false）。
// 只在用户**主动退出登录**时调用；服务端 401 请用 MarkExpired()。
void Clear();

// 服务端明确拒绝会话（401）：把登录态标记为失效，但**保留 AVS/uid**。
//
// 为什么不复用 Clear()：401 不等于用户想退出。节点拦截、服务端风控、设备
// 时钟偏差都会让鉴权接口回 401，此时把 AVS 从 session.ini 删掉，等于把一次
// 临时故障升级成"必须重新登录"。保留凭证后，下次启动若能恢复就直接恢复；
// 账号/UI 侧仍然立即显示为未登录，不会出现"看着像登录但操作全失败"。
void MarkExpired(const QString &reason);

// 恢复成功（或用户重新登录成功）后清掉失效标记，避免侧栏一直显示"已失效"。
void ClearExpiredFlag();

// 归因/自检用：当前实际使用的 session.ini 路径（空串 = 配置目录不可写）。
QString Path();

}  // namespace SessionStore
