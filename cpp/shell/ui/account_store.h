// 多账号：把多个已登录账号的凭证存起来，支持切换与删除。
//
// 与 SessionStore 的分工：session.ini 仍然只存「当前账号」（旧逻辑、其它模块
// 都在读它）；这里额外存一份账号表，切账号时把选中的那条写回 session.ini。
//
// 上限 5 个（对齐 Python 版 Setting.MultiNum 的默认值）：满了之后新账号存不进去，
// 必须先删掉一个 —— 静默挤掉旧账号等于丢凭证。
#pragma once

#include <QString>
#include <QVector>

namespace AccountStore {

struct Account {
    QString name;          // 用户名（唯一键）
    qint64 uid = 0;
    QString avs;           // 会话凭证
    QString title;
    int coins = 0;
    int level = 0;
    int favorites = 0;
    int favoritesMax = 0;
    int exp = 0;
    int nextExp = 0;
};

constexpr int kMaxAccounts = 5;

QVector<Account> All();
bool Exists(const QString &name);
Account Get(const QString &name);
// upsert（同名覆盖）。已满且是新账号时返回 false，err 说明原因
bool Save(const Account &a, QString *err = nullptr);
bool Remove(const QString &name);
QString Active();
void SetActive(const QString &name);
void Clear();
QString Path();

}  // namespace AccountStore
