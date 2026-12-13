#include "vm_settings.h"

#include <QCoreApplication>
#include <QUrl>

#include "app_font.h"
#include "cache_path.h"
#include "download_manager.h"
#include "theme.h"
#include "ui_prefs.h"

SettingsVm &SettingsVm::I()
{
    static SettingsVm vm;
    return vm;
}

SettingsVm::SettingsVm()
{
    connect(&Theme::I(), &Theme::changed, this, &SettingsVm::changed);
    connect(&AppFont::I(), &AppFont::Changed, this, &SettingsVm::changed);
}

QString SettingsVm::themeMode() const { return Theme::I().mode(); }
QString SettingsVm::language() const { return UiPrefs::GetLanguage(); }
QString SettingsVm::accentName() const { return Theme::I().accentName(); }
qreal SettingsVm::fontScale() const { return Theme::I().fontScale(); }
bool SettingsVm::motionEnabled() const { return Theme::I().motionEnabled(); }
bool SettingsVm::systemReducedMotion() const { return Theme::I().systemReducedMotion(); }

void SettingsVm::setThemeMode(const QString &mode) { Theme::I().setMode(mode); }

void SettingsVm::setLanguage(const QString &language)
{
    const QString normalized = UiPrefs::NormalizeLanguage(language);
    if (normalized.isEmpty())
        return;
    if (normalized == UiPrefs::GetLanguage())
        return;
    UiPrefs::SetLanguage(normalized);
    // 写锁被占用/磁盘失败时 SetLanguage 只记日志；回读一次把失败暴露给界面，
    // 不能假装切了语言（下次启动仍是旧值）。
    if (UiPrefs::GetString(QStringLiteral("language")) != normalized) {
        emit toast(QStringLiteral("语言设置保存失败，未修改"), QStringLiteral("danger"));
        return;
    }
    emit languageChanged(normalized);
    emit changed();
}
void SettingsVm::setAccentName(const QString &name) { Theme::I().setAccentName(name); }
void SettingsVm::setFontScale(qreal scale) { Theme::I().setFontScale(scale); }
void SettingsVm::setMotionEnabled(bool on) { Theme::I().setMotionEnabled(on); }

bool SettingsVm::customFont() const { return AppFont::I().UsingCustom(); }
QString SettingsVm::fontFamily() const { return AppFont::I().Cfg().family; }
int SettingsVm::fontWeight() const { return AppFont::I().Cfg().weight; }
int SettingsVm::fontPointSize() const { return AppFont::I().Cfg().pointSize; }
QString SettingsVm::fontStatus() const { return AppFont::I().StatusText(); }
QStringList SettingsVm::fontFamilies() const { return AppFont::Families(); }

void SettingsVm::setCustomFont(bool on)
{
    AppFont::I().SetSource(on ? AppFont::Source::Custom : AppFont::Source::System);
    emit changed();
}

void SettingsVm::setFontFamily(const QString &family)
{
    AppFont::I().SetFamily(family);
    emit changed();
}

void SettingsVm::setFontWeight(int w)
{
    AppFont::I().SetWeight(w);
    emit changed();
}

void SettingsVm::setFontPointSize(int pt)
{
    AppFont::I().SetPointSize(pt);
    emit changed();
}

void SettingsVm::resetFont()
{
    AppFont::I().ResetToSystem();
    emit changed();
}

QString SettingsVm::cacheDir() const { return CachePath::Root(); }
QString SettingsVm::cacheDirDefault() const { return CachePath::DefaultRoot(); }

QString SettingsVm::downloadDir() const { return DownloadManager::Root(); }
QString SettingsVm::downloadDirDefault() const { return DownloadManager::DefaultRoot(); }

QString SettingsVm::version() const { return QCoreApplication::applicationVersion(); }

QString SettingsVm::urlToPath(const QString &url) const
{
    const QUrl u(url);
    return u.isLocalFile() ? u.toLocalFile() : url;
}

bool SettingsVm::setCacheDir(const QString &dir)
{
    if (dir.isEmpty())
        return false;
    if (!CachePath::SetRoot(dir)) {
        emit toast(QStringLiteral("目录不可写，未修改"), QStringLiteral("danger"));
        return false;
    }
    emit changed();
    emit toast(QStringLiteral("缓存目录已更新"), QStringLiteral("success"));
    return true;
}

void SettingsVm::resetCacheDir()
{
    if (!CachePath::SetRoot(CachePath::DefaultRoot())) {
        emit toast(QStringLiteral("恢复默认缓存目录失败，配置未修改"), QStringLiteral("danger"));
        return;
    }
    emit changed();
    emit toast(QStringLiteral("已恢复默认缓存目录"), QStringLiteral("text"));
}

bool SettingsVm::setDownloadDir(const QString &dir)
{
    if (dir.isEmpty())
        return false;
    if (!DownloadManager::SetRoot(dir)) {
        emit toast(QStringLiteral("目录不可写，未修改"), QStringLiteral("danger"));
        return false;
    }
    emit changed();
    emit toast(QStringLiteral("下载目录已更新"), QStringLiteral("success"));
    return true;
}

void SettingsVm::resetDownloadDir()
{
    DownloadManager::SetRoot(DownloadManager::DefaultRoot());
    emit changed();
    emit toast(QStringLiteral("已恢复默认下载目录"), QStringLiteral("text"));
}
