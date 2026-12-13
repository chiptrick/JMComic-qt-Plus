// Android SAF（Storage Access Framework）目录选择。
//
// 桌面没有 SAF：Supported() 恒 false、PickTree 立即回调失败，界面因此继续走
// 「手填路径 + 建议列表」。Android 上走 ACTION_OPEN_DOCUMENT_TREE，并用
// takePersistableUriPermission 拿到持久授权（重启后仍可读写）。
//
// 注意：树 URI 不能当普通路径用（真实读写要走 ContentResolver）。这里只负责
// 「选目录 + 记下 URI + 展示名」，下载落盘仍走应用专属目录；把 SAF 数据面接进
// 下载/缓存属于另一项改造，不在本次范围内。
#pragma once

#include <QString>

#include <functional>

namespace SafPicker {

bool Supported();
// 已授权的树 URI（ui.ini ui/safTree）与展示名
QString TreeUri();
QString TreeName();
void SetTree(const QString &uri, const QString &name);
void ClearTree();
bool HasTree();

// 纯函数：判断是不是 content:// 树 URI
bool IsTreeUri(const QString &uri);
// 纯函数：从树 URI 里推出可读展示名（取最后一段并做百分号解码）
QString DisplayPath(const QString &uri);

// 打开系统目录选择器；结果通过回调给出（ok=false 表示用户取消或不可用）
void PickTree(const std::function<void(bool ok, const QString &uri, const QString &name)> &cb);

}  // namespace SafPicker
