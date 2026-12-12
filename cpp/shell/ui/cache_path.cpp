#include "cache_path.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

#include "app_paths.h"
#include "config_lock.h"
#include "data_migrator.h"

namespace {

QString EnvRoot()
{
    return qEnvironmentVariable("JM_CACHE_DIR").trimmed();
}

QString ConfiguredRoot()
{
    QSettings s(CachePath::ConfigFile(), QSettings::IniFormat);
    return s.value(QStringLiteral("cache/root")).toString().trimmed();
}

// 返回 true 表示目录可用（存在或已创建）
bool EnsureDir(const QString &path)
{
    if (path.isEmpty())
        return false;
    if (QDir(path).exists())
        return true;
    return QDir().mkpath(path);
}

}  // namespace

namespace CachePath {

QString UiIniPath()
{
    // 与 session.ini 同目录，统一由 AppPaths 解析（Android 上不再退回只读的 appdir）。
    static const QString path = [] {
        AppPaths::MigrateLegacyFile(QStringLiteral("ui.ini"));
        return AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    }();
    return path;
}

QString ConfigFile()
{
    return UiIniPath();
}

QString DefaultRoot()
{
    return AppPaths::CacheDir();
}

QString Root()
{
    const QString env = EnvRoot();
    if (!env.isEmpty()) {
        EnsureDir(env);
        return env;
    }
    const QString cfg = ConfiguredRoot();
    if (!cfg.isEmpty() && EnsureDir(cfg))
        return cfg;
    const QString def = DefaultRoot();
    EnsureDir(def);
    return def;
}

bool IsCustom()
{
    if (!EnvRoot().isEmpty())
        return true;
    const QString cfg = ConfiguredRoot();
    return !cfg.isEmpty();
}

bool SetRoot(const QString &path)
{
    const QString clean = path.trimmed();
    const QString cfg = ConfigFile();
    // 写 ui.ini 必须串行：拿不到锁就返回失败（ConfigLock 内部已 qWarning），
    // 绝不碰文件——包括"恢复默认"这条会 remove 键的分支。
    ConfigLock::Guard guard(cfg);
    if (!guard.isLocked())
        return false;

    if (clean.isEmpty()) {
        QSettings s(cfg, QSettings::IniFormat);
        s.remove(QStringLiteral("cache/root"));
        s.sync();
        if (s.status() != QSettings::NoError) {
            qWarning("cache-path: 清除失败 status=%d", int(s.status()));
            return false;
        }
        DataMigrator::RollingBackup(cfg);
        qInfo("cache-path: reset to default %s", qPrintable(DefaultRoot()));
        return EnsureDir(DefaultRoot());
    }
    // 设置入口必须实测可写（只读挂载/无权限时 exists() 会假阳性）。
    if (!AppPaths::IsWritable(clean)) {
        qWarning("cache-path: not writable %s", qPrintable(clean));
        return false;
    }
    QSettings s(cfg, QSettings::IniFormat);
    s.setValue(QStringLiteral("cache/root"), QDir::cleanPath(clean));
    s.sync();
    if (s.status() != QSettings::NoError) {
        qWarning("cache-path: 写入失败 status=%d", int(s.status()));
        return false;
    }
    DataMigrator::RollingBackup(cfg);
    qInfo("cache-path: set %s", qPrintable(clean));
    return true;
}
QString CoverDir()
{
    const QString dir = QDir(Root()).filePath(QStringLiteral("covers"));
    EnsureDir(dir);
    return dir;
}

QString PageDir()
{
    const QString dir = QDir(Root()).filePath(QStringLiteral("pages"));
    EnsureDir(dir);
    return dir;
}

QString StatusLine()
{
    return QStringLiteral("cache-path: root=%1 custom=%2 covers=%3 pages=%4")
        .arg(Root())
        .arg(int(IsCustom()))
        .arg(CoverDir())
        .arg(PageDir());
}

}  // namespace CachePath
