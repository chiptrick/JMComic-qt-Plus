// 系统托盘：最小可用（显示主窗口 / 退出），图标用代码画，不依赖图片资源。
//
// Android 没有托盘：整个实现退化成空壳（Supported() 恒 false），CMake 里也
// 只在非 Android 目标链接 Qt Widgets（QSystemTrayIcon 属于 Widgets 模块）。
#pragma once

#include <QObject>
#include <QPixmap>
#include <QString>

#include <functional>

namespace TrayIcon {

bool Supported();
// 装上托盘图标与菜单。onShow = 激活/点「显示主窗口」；onQuit = 点「退出」
bool Setup(const QString &toolTip, const std::function<void()> &onShow,
           const std::function<void()> &onQuit);
void Shutdown();
bool IsSetup();
void ShowMessage(const QString &title, const QString &text);
// 纯函数：生成一个 32×32 的应用图标（不依赖任何资源文件）
QPixmap MakePixmap(int size = 32);

}  // namespace TrayIcon
