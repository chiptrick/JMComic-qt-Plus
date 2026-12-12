#include "ui_prefs.h"

#include <QMetaType>
#include <QLocale>
#include <QSettings>
#include <QStringList>

#include "app_paths.h"
#include "config_lock.h"
#include "data_migrator.h"

namespace UiPrefs {

QVariant Get(const QString &key, const QVariant &def)
{
    const QString path = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (path.isEmpty())
        return def;
    QSettings s(path, QSettings::IniFormat);
    return s.value(QStringLiteral("ui/") + key, def);
}

int GetInt(const QString &key, int def)
{
    bool ok = false;
    const int v = Get(key).toInt(&ok);
    return ok ? v : def;
}

bool GetBool(const QString &key, bool def)
{
    const QVariant v = Get(key);
    if (!v.isValid())
        return def;
    if (v.userType() == QMetaType::Bool)
        return v.toBool();
    // 只接受明确的布尔写法；"not-a-bool" 这类脏值必须回退默认值，而不是被
    // QVariant(QString).toBool() 当成 true。
    const QString s = v.toString().trimmed().toLower();
    if (s == QStringLiteral("true") || s == QStringLiteral("1"))
        return true;
    if (s == QStringLiteral("false") || s == QStringLiteral("0"))
        return false;
    return def;
}

QString GetString(const QString &key, const QString &def)
{
    const QVariant v = Get(key);
    return v.isValid() ? v.toString() : def;
}

QString NormalizeLanguage(const QString &language)
{
    const QString lang = language.trimmed();
    if (lang.compare(QStringLiteral("en_US"), Qt::CaseInsensitive) == 0
        || lang.compare(QStringLiteral("en"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("en_US");
    if (lang.compare(QStringLiteral("zh_CN"), Qt::CaseInsensitive) == 0
        || lang.compare(QStringLiteral("zh"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("zh_CN");
    return QString();
}

QString DefaultLanguage()
{
    const QString system = QLocale::system().name();
    if (system.startsWith(QStringLiteral("en"), Qt::CaseInsensitive))
        return QStringLiteral("en_US");
    // 只有 zh_CN 一套中文 catalog；其他中文变体也回退到 zh_CN。
    return QStringLiteral("zh_CN");
}

QString GetLanguage()
{
    const QString raw = GetString(QStringLiteral("language")).trimmed();
    if (raw.isEmpty())
        return DefaultLanguage();
    // 兼容旧版把 language 存成整数（0=中文，1=英文）的 ui.ini。
    bool numeric = false;
    const int legacy = raw.toInt(&numeric);
    if (numeric)
        return legacy == 1 ? QStringLiteral("en_US") : QStringLiteral("zh_CN");
    const QString normalized = NormalizeLanguage(raw);
    return normalized.isEmpty() ? DefaultLanguage() : normalized;
}

void SetLanguage(const QString &language)
{
    const QString normalized = NormalizeLanguage(language);
    Set(QStringLiteral("language"),
        normalized.isEmpty() ? DefaultLanguage() : normalized);
}

void Set(const QString &key, const QVariant &value)
{
    const QString path = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (path.isEmpty()) {
        qWarning("ui-prefs: 没有可写的配置目录，%s 未落库", qPrintable(key));
        return;
    }
    // 写 ui.ini 必须串行：拿不到锁就放弃本次写入（ConfigLock 内部已 qWarning），
    // 绝不能在锁外继续 setValue/sync，否则会把别的进程刚写的键覆盖回去。
    ConfigLock::Guard guard(path);
    if (!guard.isLocked())
        return;
    QSettings s(path, QSettings::IniFormat);
    s.setValue(QStringLiteral("ui/") + key, value);
    s.sync();
    if (s.status() == QSettings::NoError)
        DataMigrator::RollingBackup(path);   // 写成功才滚动备份
    else
        qWarning("ui-prefs: 写入失败 status=%d key=%s", int(s.status()), qPrintable(key));
}

QString Report()
{
    QStringList parts;
    parts << QStringLiteral("theme=%1").arg(GetString(QStringLiteral("theme"), QStringLiteral("-")));
    parts << QStringLiteral("language=%1").arg(GetLanguage());
    parts << QStringLiteral("autoStart=%1").arg(int(GetBool(QStringLiteral("autoStart"), true)));
    parts << QStringLiteral("readDirection=%1").arg(GetInt(QStringLiteral("readDirection"), 1));
    parts << QStringLiteral("brightness=%1").arg(GetInt(QStringLiteral("brightness"), 0));
    parts << QStringLiteral("autoNext=%1").arg(int(GetBool(QStringLiteral("autoNext"), false)));
    parts << QStringLiteral("netTimeout=%1").arg(GetInt(QStringLiteral("netTimeout"), 1));
    parts << QStringLiteral("netConcurrency=%1").arg(GetInt(QStringLiteral("netConcurrency"), 1));
    parts << QStringLiteral("srModel=%1").arg(GetInt(QStringLiteral("srModel"), 0));
    parts << QStringLiteral("srNpu=%1").arg(int(GetBool(QStringLiteral("srNpu"), true)));
    return parts.join(QLatin1Char(' '));
}

}  // namespace UiPrefs