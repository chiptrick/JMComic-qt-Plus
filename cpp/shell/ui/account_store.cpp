#include "account_store.h"

#include <QSettings>

#include "app_paths.h"
#include "config_lock.h"

namespace {

QString Key(const QString &name)
{
    return QString::fromLatin1(name.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                                      | QByteArray::OmitTrailingEquals));
}

QString Unkey(const QString &key)
{
    return QString::fromUtf8(
        QByteArray::fromBase64(key.toLatin1(), QByteArray::Base64UrlEncoding));
}

QString FilePath()
{
    return AppPaths::ConfigFile(QStringLiteral("accounts.ini"));
}

// 账号顺序表：存的是**已编码**的键（调用方保证已过 Key()），这里原样写盘。
// 早先的版本在这里又编码了一次，导致读回来的键解不出账号名、整表被判成废数据。
void WriteKeys(QSettings &s, const QStringList &keys)
{
    s.setValue(QStringLiteral("accounts/names"), keys);
}

}  // namespace

QString AccountStore::Path()
{
    return FilePath();
}

QVector<AccountStore::Account> AccountStore::All()
{
    QVector<Account> out;
    const QString path = FilePath();
    if (path.isEmpty())
        return out;
    QSettings s(path, QSettings::IniFormat);
    const QStringList keys = s.value(QStringLiteral("accounts/names")).toStringList();
    for (const QString &k : keys) {
        const QString name = Unkey(k);
        if (name.isEmpty())
            continue;
        const QString g = QStringLiteral("acc_") + k + QLatin1Char('/');
        Account a;
        a.name = name;
        a.uid = s.value(g + QStringLiteral("uid"), 0).toLongLong();
        a.avs = s.value(g + QStringLiteral("avs")).toString();
        a.title = s.value(g + QStringLiteral("title")).toString();
        a.coins = s.value(g + QStringLiteral("coins"), 0).toInt();
        a.level = s.value(g + QStringLiteral("level"), 0).toInt();
        a.favorites = s.value(g + QStringLiteral("favorites"), 0).toInt();
        a.favoritesMax = s.value(g + QStringLiteral("favoritesMax"), 0).toInt();
        a.exp = s.value(g + QStringLiteral("exp"), 0).toInt();
        a.nextExp = s.value(g + QStringLiteral("nextExp"), 0).toInt();
        if (a.avs.isEmpty())
            continue;   // 没有凭证的条目等于废数据，不展示
        out.append(a);
    }
    return out;
}

bool AccountStore::Exists(const QString &name)
{
    if (name.isEmpty())
        return false;
    const QVector<Account> all = All();
    for (const Account &a : all) {
        if (a.name == name)
            return true;
    }
    return false;
}

AccountStore::Account AccountStore::Get(const QString &name)
{
    const QVector<Account> all = All();
    for (const Account &a : all) {
        if (a.name == name)
            return a;
    }
    return Account();
}

bool AccountStore::Save(const Account &a, QString *err)
{
    const QString name = a.name.trimmed();
    if (name.isEmpty() || a.avs.isEmpty()) {
        if (err)
            *err = QStringLiteral("账号名或凭证为空");
        return false;
    }
    const QString path = FilePath();
    if (path.isEmpty()) {
        if (err)
            *err = QStringLiteral("配置目录不可写");
        return false;
    }
    ConfigLock::Guard guard(path);
    if (!guard.isLocked()) {
        if (err)
            *err = QStringLiteral("配置被占用，稍后再试");
        return false;
    }
    QSettings s(path, QSettings::IniFormat);
    QStringList keys = s.value(QStringLiteral("accounts/names")).toStringList();
    const QString k = Key(name);
    const bool isNew = !keys.contains(k);
    if (isNew && keys.size() >= kMaxAccounts) {
        if (err)
            *err = QStringLiteral("最多保存 %1 个账号，请先删除一个").arg(kMaxAccounts);
        return false;
    }
    if (isNew)
        keys << k;
    WriteKeys(s, keys);
    const QString g = QStringLiteral("acc_") + k + QLatin1Char('/');
    s.setValue(g + QStringLiteral("uid"), a.uid);
    s.setValue(g + QStringLiteral("avs"), a.avs);
    s.setValue(g + QStringLiteral("title"), a.title);
    s.setValue(g + QStringLiteral("coins"), a.coins);
    s.setValue(g + QStringLiteral("level"), a.level);
    s.setValue(g + QStringLiteral("favorites"), a.favorites);
    s.setValue(g + QStringLiteral("favoritesMax"), a.favoritesMax);
    s.setValue(g + QStringLiteral("exp"), a.exp);
    s.setValue(g + QStringLiteral("nextExp"), a.nextExp);
    s.sync();
    if (s.status() != QSettings::NoError) {
        if (err)
            *err = QStringLiteral("写入失败");
        return false;
    }
    return true;
}

bool AccountStore::Remove(const QString &name)
{
    const QString path = FilePath();
    if (path.isEmpty() || name.isEmpty())
        return false;
    ConfigLock::Guard guard(path);
    if (!guard.isLocked())
        return false;
    QSettings s(path, QSettings::IniFormat);
    QStringList keys = s.value(QStringLiteral("accounts/names")).toStringList();
    const QString k = Key(name);
    if (!keys.contains(k))
        return false;
    keys.removeAll(k);
    WriteKeys(s, keys);
    s.remove(QStringLiteral("acc_") + k);
    if (Active() == name)
        s.setValue(QStringLiteral("accounts/active"), QString());
    s.sync();
    return true;
}

QString AccountStore::Active()
{
    const QString path = FilePath();
    if (path.isEmpty())
        return QString();
    QSettings s(path, QSettings::IniFormat);
    return s.value(QStringLiteral("accounts/active")).toString();
}

void AccountStore::SetActive(const QString &name)
{
    const QString path = FilePath();
    if (path.isEmpty())
        return;
    ConfigLock::Guard guard(path);
    if (!guard.isLocked())
        return;
    QSettings s(path, QSettings::IniFormat);
    s.setValue(QStringLiteral("accounts/active"), name);
    s.sync();
}

void AccountStore::Clear()
{
    const QString path = FilePath();
    if (path.isEmpty())
        return;
    ConfigLock::Guard guard(path);
    if (!guard.isLocked())
        return;
    QSettings s(path, QSettings::IniFormat);
    const QStringList keys = s.value(QStringLiteral("accounts/names")).toStringList();
    for (const QString &k : keys)
        s.remove(QStringLiteral("acc_") + k);
    s.remove(QStringLiteral("accounts/names"));
    s.remove(QStringLiteral("accounts/active"));
    s.sync();
}
