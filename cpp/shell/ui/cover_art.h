// 占位封面：按标题哈希生成稳定配色的渐变块 + 首字，避免无网络时出现一排灰块。
//
// 从 ui_kit.h / ui_kit.cpp 抽到内核侧：CoverCache（内核）需要它，而内核不能
// 反向依赖 Widgets 页面层的工具头。
#pragma once

#include <QPixmap>
#include <QSize>
#include <QString>

namespace CoverArt {

QPixmap Render(const QString &title, const QSize &size, int seed);

}  // namespace CoverArt
