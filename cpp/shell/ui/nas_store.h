// 网络存储（NAS）节点：本地目录 / WebDAV / SMB 共享的注册表 + 可用性校验 + WebDAV 浏览/下载。
//
// 与 Python 的对应关系：
//   * python/src/view/nas/nas_db.py        —— 节点表（sqlite）；这里落地到 ui.ini 的
//                                              [nas] nodes（JSON 数组），不引数据库；
//   * python/src/view/nas/nas_add_view.py  —— 添加节点表单字段（名称/类型/地址/账号）；
//   * python/src/task/upload_webdav.py     —— WebDAV 上传/探测；这里做**探测 + 浏览 + 下载**。
//
// 能力边界（必须如实标注，不能假装支持）：
//   * local —— 目录是否存在且可读；**不做浏览**（本模块只管网络存储）；
//   * webdav —— PROPFIND (Depth:0) 校验可达性与认证；PROPFIND (Depth:1) + XML 解析
//               列目录；GET 流式下载（临时文件 + 原子改名）。**不做上传（PUT）**。
//   * smb —— 只校验"路径形态 + 系统是否已挂载"（Windows 的 \\host\share）。
//             SMB 协议栈（握手/NTLM/签名）不在本项目范围内，也不会为它写一个
//             半成品——用户需先在系统里映射网络驱动器。界面上如实说明，不留死按钮。
//
// 线程约定：
//   * Probe() 异步（NodeHttp），回调一定在主线程；
//   * ListDir() / Download() 是**同步阻塞**的（内部 QNetworkAccessManager + 局部事件循环），
//     必须在工作线程里调用（QtConcurrent），进度/取消回调因此也在工作线程触发，
//     调用方负责用 queued 连接把进度搬回主线程。参考 sr_plugin.cpp 的同一套写法。
//
// 密码保存策略：与 session.ini 一致，明文存 ui.ini（已在该文件头注明风险）。
// 不存密码则每次校验/浏览都要重输；这里选择"可保存"，但界面上明确标注。
#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

#include <functional>

struct NasNode
{
    QString id;       // "nas-<ms>-<seq>"，仅本地唯一
    QString name;     // 显示名
    QString type;     // local / webdav / smb
    QString target;   // 本地路径 / https://host/dav/ / \\host\share
    QString user;
    QString pass;
    // ---- 运行时（不落盘）----
    bool ok = false;
    QString status;   // "未校验" / "可用" / "失败：..."
    qint64 checkedMs = 0;
};

// WebDAV 目录项（PROPFIND Depth:1 的一条 <response>）
struct NasEntry
{
    QString name;      // 显示名（已解码；目录不带结尾 '/'）
    QString url;       // 绝对地址（目录以 '/' 结尾）
    bool isDir = false;
    qint64 size = -1;  // 未知为 -1（目录恒为 -1）
    QString modified;  // getlastmodified 原文（可能为空）
};

namespace NasStore {

QStringList Types();                       // local / webdav / smb
QString TypeLabel(const QString &type);    // 本地目录 / WebDAV / SMB 共享
QString TypeGlyphHint(const QString &type);// 行首角标字符（表格用）

QVector<NasNode> Load();
bool Save(const QVector<NasNode> &nodes, QString *error);

// 静态校验：字段完整性（不做网络/文件访问）
bool Validate(NasNode *node, QString *error);

// 可用性校验（异步，回调一定在主线程）：
//   local/smb -> QFileInfo 是否可见；
//   webdav    -> PROPFIND Depth:0，207/200 视为可用，401/403 报认证失败。
void Probe(const NasNode &node, const std::function<void(const NasNode &)> &done);

// 回归/自检：构造一个 WebDAV 探测请求（不发送），返回 method / url / 关键头
QString DescribeProbe(const NasNode &node);

// 回归：节点表的增/校验/持久化/删全链路（用临时目录，结束后还原原配置）。
// 返回多行 ASCII 报告，每行以 "nas-store:" 开头。
QString SelfTest();

// ------------------------------------------------------------------ 浏览 / 下载
// 只有 webdav 支持浏览与下载；local/smb 返回 false，界面据此不画"浏览"按钮。
bool SupportsBrowse(const QString &type);
// 不支持浏览时的如实说明文案（支持时返回空串）。
QString BrowseHint(const QString &type);

// 节点根地址（规范化成以 '/' 结尾）；非 webdav 节点返回空串。
QString RootUrl(const NasNode &node);
// 上级目录地址；已是站点根或地址非法时返回空串。
// 调用方必须再确认结果仍在 RootUrl() 之下（ListDir 内部也会校验一次）。
QString ParentUrl(const QString &url);

// 解析 PROPFIND 207 响应体（纯函数，不触网；SelfTest 用它做离线回归）。
// baseUrl 用于把相对 href 解析成绝对地址；selfUrl 是被列的那个目录，会被跳过。
bool ParsePropfind(const QByteArray &xml, const QString &baseUrl, const QString &selfUrl,
                   QVector<NasEntry> *entries, QString *error);

// 同步：PROPFIND Depth:1 列目录。**必须在工作线程调用**。
// ok=false 时 error 是可读文案（认证失败/路径不存在/服务器不支持……），不甩状态码。
bool ListDir(const NasNode &node, const QString &url, QVector<NasEntry> *entries,
             QString *error);

// 同步：GET 流式下载到 destPath（QSaveFile 临时文件 + 原子改名）。**必须在工作线程调用**。
// progress(done, total) 与 cancel() 都在工作线程被调用；total 未知时传已收字节数。
// expectedSize > 0 时做落盘尺寸校验。失败时 destPath 不会被写坏（临时文件已丢弃）。
bool Download(const NasNode &node, const QString &url, const QString &destPath,
              qint64 expectedSize, const std::function<void(qint64, qint64)> &progress,
              const std::function<bool()> &cancel, QString *error);

// 默认下载目录（AppPaths::DataDir()/nas，已 mkpath）；不可用时返回空串。
QString DownloadDir();
// 远端文件名 → 安全的本地文件名（去路径分隔符 / 控制字符 / Windows 保留名）。
QString SafeFileName(const QString &name);

// HTTP 状态码 → 可读文案（不把裸状态码甩给用户）。
QString DescribeStatus(int status);

}  // namespace NasStore
