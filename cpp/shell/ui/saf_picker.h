// Android SAF（Storage Access Framework）目录选择。
//
// 桌面没有 SAF：Supported() 恒 false、PickTree 立即回调失败，界面因此继续走
// 「手填路径 + 建议列表」。Android 上走 ACTION_OPEN_DOCUMENT_TREE，并用
// takePersistableUriPermission 拿到持久授权（重启后仍可读写）。
//
// 注意：树 URI 不能当普通路径用（真实读写要走 ContentResolver）。这里既支持
// 记录授权，也支持把 SAF 树映射为本机绝对路径供设置页缓存/下载目录直接落盘
// （Android 11+ 写共享存储会按需申请「所有文件访问权限」）。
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
// 纯函数：把 SAF 树 documentId（如 "primary:Download/foo"）映射为本机路径；
// primaryRoot 由调用方给出（Android 上是 Environment.getExternalStorageDirectory()）。
// 非本机共享存储提供商 / 含非法路径时返回空串。
QString TreeDocIdToLocalPath(const QString &docId, const QString &primaryRoot);

// Android：SAF 树 URI -> 本机文件系统路径（供设置页缓存/下载目录直接落盘）
QString LocalPathForTree(const QString &uri);
// Android：是否已授予「所有文件访问权限」（Android 11+ 写共享存储所需）
bool HasAllFilesAccess();
// 请求「所有文件访问权限」：已授予直接回调 true；否则跳系统授权页，返回后回调结果
void RequestAllFilesAccess(const std::function<void(bool granted)> &cb);

// 打开系统目录选择器；结果通过回调给出（ok=false 表示用户取消或不可用）
void PickTree(const std::function<void(bool ok, const QString &uri, const QString &name)> &cb);

// Android：选择可写目录并转换为本机绝对路径。回调 (ok, path, displayName, error)。
// 若目标目录在共享存储上会按需先请求“所有文件访问权限”，用户拒绝/不支持时给出原因。
void PickWritableDirectory(
    const std::function<void(bool ok, const QString &path, const QString &name,
                             const QString &error)> &cb);

}  // namespace SafPicker
