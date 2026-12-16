// ConfigLock 的实现已内联到 config_lock.h（见该文件头注释）：
// DataMigrator 等未在 CMake 里列出 config_lock.cpp 的目标也能使用同一把写锁，
// 锁超时常量/锁文件路径/进程内 QMutex 在整个程序里保持唯一。
// 保留本翻译单元只为不改动现有各构建目标的源文件清单。
#include "config_lock.h"
