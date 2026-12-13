// 诊断日志出口。
//
// 为什么需要它：
//   * Windows 构建是 WIN32 子系统，没有控制台，qWarning/stderr 全部丢失；
//   * Android 上 stderr 也不进 logcat，但 Qt 默认的 qWarning 会被转到 logcat；
// 所以：Android 保持 Qt 默认（logcat 可见），桌面安装一个写文件的 handler，
// 同时保留 stderr（有控制台时能直接看）。
//
// 日志等级（对齐 Python Setting.LogIndex 的 warn / info / debug）：
//   warn  —— 只留 warning / critical / fatal（默认，与 Python 默认值一致）；
//   info  —— 加上 qInfo；
//   debug —— 全量。
// 低于当前等级的消息直接丢弃：不写文件、不进环形缓冲。
#pragma once

#include <QString>
#include <QStringList>

namespace JmLog {

void Init();
QString Path();

// 0 = warn，1 = info，2 = debug；越界值夹紧
void SetLevel(int level);
int Level();
void SetLevelByName(const QString &name);   // "warn" / "info" / "debug"
QString LevelName();                        // 当前等级名

// 进程内环形缓冲（最多 500 行），帮助页的实时日志窗口用
QStringList Tail(int maxLines = 200);
void ClearTail();

}  // namespace JmLog
