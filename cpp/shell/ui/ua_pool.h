// User-Agent 池：多账号 / 多 UA 轮换，降低单一 UA 被风控的概率。
//
// 默认模式 fixed 且池里只有一条 UA —— 与改造前逐字节一致（不改变线上行为）；
// round = 轮询、random = 随机。池为空时永远回退默认 UA。
#pragma once

#include <QString>
#include <QStringList>

namespace UaPool {

QString DefaultUa();
QStringList Defaults();

QStringList Pool();
void SetPool(const QStringList &uas);

QString Mode();   // fixed | round | random
bool IsValidMode(const QString &mode);
void SetMode(const QString &mode);

// 取下一条 UA（fixed 恒返回第一条；池空返回默认）
QString Next();
// 把轮询游标复位（测试用；切换模式时也调用）
void Reset();

}  // namespace UaPool
