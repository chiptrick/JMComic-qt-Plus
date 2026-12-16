#include "vm_settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QUrl>

#include "app_font.h"
#include "appcontext.h"
#include "cache_manager.h"
#include "cache_path.h"
#include "download_manager.h"
#include "hidewords.h"
#include "path_template.h"
#include "saf_picker.h"
#include "theme.h"
#include "ua_pool.h"
#include "ui_log.h"
#include "ui_prefs.h"
#include "update_checker.h"

namespace {

// 列表外观的取值范围（夹紧而不是拒绝：界面上是滑块，拖到头不该报错）
constexpr int kCoverMin = 96;
constexpr int kCoverMax = 240;
constexpr int kTitleLinesMax = 4;   // 0 = 不显示标题，1..3 = 行数，4 = 不限
constexpr int kCategoryFontMin = 9;
constexpr int kCategoryFontMax = 16;

QStringList SplitLines(const QString &text)
{
    return text.split(QRegularExpression(QStringLiteral("[\r\n,，]+")), Qt::SkipEmptyParts);
}

}  // namespace

SettingsVm &SettingsVm::I()
{
    static SettingsVm vm;
    return vm;
}

SettingsVm::SettingsVm()
{
    connect(&Theme::I(), &Theme::changed, this, &SettingsVm::changed);
    connect(&AppFont::I(), &AppFont::Changed, this, &SettingsVm::changed);
    // 启动即按设置落地日志等级与更新通道：只写在 setter 里的话，
    // 冷启动仍然会用默认值，等于「改了没反应」。
    JmLog::SetLevelByName(logLevel());
    ApplyUpdateChannel();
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

// ------------------------------------------------------------ 屏蔽词
QString SettingsVm::hideWordsText() const
{
    return HideWords::Words().join(QLatin1Char('\n'));
}

bool SettingsVm::hideCategory() const { return HideWords::CategoryEnabled(); }
bool SettingsVm::hideTag() const { return HideWords::TagEnabled(); }
bool SettingsVm::hideTitle() const { return HideWords::TitleEnabled(); }

void SettingsVm::setHideCategory(bool on)
{
    HideWords::SetCategoryEnabled(on);
    emit changed();
}

void SettingsVm::setHideTag(bool on)
{
    HideWords::SetTagEnabled(on);
    emit changed();
}

void SettingsVm::setHideTitle(bool on)
{
    HideWords::SetTitleEnabled(on);
    emit changed();
}

void SettingsVm::saveHideWords(const QString &text)
{
    HideWords::SetWords(SplitLines(text));
    emit changed();
    emit toast(QStringLiteral("屏蔽词已保存（%1 个）").arg(HideWords::Words().size()),
               QStringLiteral("success"));
}

void SettingsVm::resetHideWords()
{
    HideWords::SetWords(QStringList());
    emit changed();
    emit toast(QStringLiteral("屏蔽词已清空"), QStringLiteral("text"));
}

// ------------------------------------------------------------ 缓存管理
int SettingsVm::cacheMaxMb() const
{
    return int(CacheManager::CurrentPolicy().maxBytes / (1024 * 1024));
}

int SettingsVm::cacheMaxDays() const { return CacheManager::CurrentPolicy().maxDays; }

void SettingsVm::EnsureCacheUsage() const
{
    if (!cacheDirty_)
        return;
    const QVector<CacheManager::Entry> entries = CacheManager::Scan(CachePath::Root());
    cacheUsage_ = CacheManager::FormatSize(CacheManager::TotalBytes(entries));
    cacheFiles_ = int(entries.size());
    cacheDirty_ = false;
}

QString SettingsVm::cacheUsage() const
{
    EnsureCacheUsage();
    return cacheUsage_;
}

int SettingsVm::cacheFiles() const
{
    EnsureCacheUsage();
    return cacheFiles_;
}

void SettingsVm::setCacheMaxMb(int mb)
{
    CacheManager::Policy p = CacheManager::CurrentPolicy();
    p.maxBytes = qMax(0, mb) * qint64(1024) * 1024;
    CacheManager::SetPolicy(p);
    emit changed();
}

void SettingsVm::setCacheMaxDays(int days)
{
    CacheManager::Policy p = CacheManager::CurrentPolicy();
    p.maxDays = qMax(0, days);
    CacheManager::SetPolicy(p);
    emit changed();
}

void SettingsVm::refreshCacheUsage()
{
    cacheDirty_ = true;
    EnsureCacheUsage();
    emit cacheUsageChanged();
}

int SettingsVm::cleanCache()
{
    int removed = 0;
    const qint64 bytes = CacheManager::Enforce(CachePath::Root(), &removed);
    cacheDirty_ = true;
    EnsureCacheUsage();
    emit cacheUsageChanged();
    emit toast(removed > 0
                   ? QStringLiteral("已清理 %1 个文件（%2）").arg(removed)
                         .arg(CacheManager::FormatSize(bytes))
                   : QStringLiteral("没有需要清理的缓存"),
               removed > 0 ? QStringLiteral("success") : QStringLiteral("text"));
    return removed;
}

// ------------------------------------------------------------ 保存路径模板
QString SettingsVm::savePathFormat() const { return DownloadManager::DirTemplate(); }
QString SettingsVm::fileNameFormat() const { return DownloadManager::FileTemplate(); }

bool SettingsVm::setSavePathFormat(const QString &tpl)
{
    QString err;
    if (!PathTemplate::Validate(tpl, &err)) {
        emit toast(err, QStringLiteral("danger"));
        return false;
    }
    if (!DownloadManager::SetDirTemplate(tpl)) {
        emit toast(QStringLiteral("保存路径模板写入失败"), QStringLiteral("danger"));
        return false;
    }
    emit changed();
    emit toast(QStringLiteral("保存路径模板已更新"), QStringLiteral("success"));
    return true;
}

bool SettingsVm::setFileNameFormat(const QString &tpl)
{
    QString err;
    if (!PathTemplate::Validate(tpl, &err)) {
        emit toast(err, QStringLiteral("danger"));
        return false;
    }
    if (!DownloadManager::SetFileTemplate(tpl)) {
        emit toast(QStringLiteral("文件名模板写入失败"), QStringLiteral("danger"));
        return false;
    }
    emit changed();
    emit toast(QStringLiteral("文件名模板已更新"), QStringLiteral("success"));
    return true;
}

void SettingsVm::resetPathTemplates()
{
    DownloadManager::SetDirTemplate(QString());
    DownloadManager::SetFileTemplate(QString());
    emit changed();
    emit toast(QStringLiteral("已恢复默认路径模板"), QStringLiteral("text"));
}

QString SettingsVm::previewSavePath(const QString &album, const QString &author,
                                    const QString &chapter)
{
    PathTemplate::Vars v;
    v.album = album;
    v.author = author;
    v.chapter = chapter;
    v.albumId = QStringLiteral("123456");
    v.chapterId = QStringLiteral("654321");
    v.index = 1;
    QString dir = PathTemplate::RenderDir(savePathFormat(), v);
    if (dir.isEmpty())
        dir = PathTemplate::RenderDir(PathTemplate::DefaultDirTemplate(), v);
    QString file = PathTemplate::RenderFileName(fileNameFormat(), v);
    if (file.isEmpty())
        file = QStringLiteral("00001");
    return QDir(downloadDir()).filePath(dir + QLatin1Char('/') + file + QStringLiteral(".jpg"));
}

// ------------------------------------------------------------ 日志
QString SettingsVm::logLevel() const
{
    const QString v = UiPrefs::GetString(QStringLiteral("logLevel")).trimmed().toLower();
    if (v == QLatin1String("debug") || v == QLatin1String("info"))
        return v;
    return QStringLiteral("warn");
}

QString SettingsVm::logPath() const { return JmLog::Path(); }

void SettingsVm::setLogLevel(const QString &level)
{
    const QString v = level.trimmed().toLower();
    if (v != QLatin1String("warn") && v != QLatin1String("info")
        && v != QLatin1String("debug"))
        return;
    UiPrefs::Set(QStringLiteral("logLevel"), v);
    JmLog::SetLevelByName(v);
    emit changed();
}

QStringList SettingsVm::tailLogs(int maxLines)
{
    return JmLog::Tail(maxLines);
}

void SettingsVm::clearLogs()
{
    JmLog::ClearTail();
    emit changed();
}

// ------------------------------------------------------------ 列表外观
int SettingsVm::coverSize() const
{
    return qBound(kCoverMin, UiPrefs::GetInt(QStringLiteral("coverSize"), 120), kCoverMax);
}

int SettingsVm::titleLines() const
{
    return qBound(0, UiPrefs::GetInt(QStringLiteral("titleLines"), 2), kTitleLinesMax);
}

bool SettingsVm::showCategory() const
{
    return UiPrefs::GetBool(QStringLiteral("showCategory"), true);
}

int SettingsVm::categorySize() const
{
    return qBound(kCategoryFontMin, UiPrefs::GetInt(QStringLiteral("categorySize"), 11),
                  kCategoryFontMax);
}

void SettingsVm::setCoverSize(int px)
{
    UiPrefs::Set(QStringLiteral("coverSize"), qBound(kCoverMin, px, kCoverMax));
    emit changed();
}

void SettingsVm::setTitleLines(int lines)
{
    UiPrefs::Set(QStringLiteral("titleLines"), qBound(0, lines, kTitleLinesMax));
    emit changed();
}

void SettingsVm::setShowCategory(bool on)
{
    UiPrefs::Set(QStringLiteral("showCategory"), on);
    emit changed();
}

void SettingsVm::setCategorySize(int px)
{
    UiPrefs::Set(QStringLiteral("categorySize"),
                 qBound(kCategoryFontMin, px, kCategoryFontMax));
    emit changed();
}

// ------------------------------------------------------------ 窗口 / 托盘
bool SettingsVm::frameless() const
{
#ifdef Q_OS_ANDROID
    return false;   // Android 没有桌面窗口装饰/系统托盘
#else
    return UiPrefs::GetBool(QStringLiteral("frameless"), false);
#endif
}

bool SettingsVm::trayEnabled() const
{
#ifdef Q_OS_ANDROID
    return false;
#else
    return UiPrefs::GetBool(QStringLiteral("trayEnabled"), false);
#endif
}

void SettingsVm::setFrameless(bool on)
{
#ifdef Q_OS_ANDROID
    Q_UNUSED(on);
    emit toast(QStringLiteral("Android 不支持无边框标题栏"), QStringLiteral("text"));
#else
    UiPrefs::Set(QStringLiteral("frameless"), on);
    emit changed();
    // 无边框会换掉窗口装饰：必须重启才能真正生效，界面上要说清楚
    emit toast(QStringLiteral("无边框标题栏将在重启后生效"), QStringLiteral("text"));
#endif
}

void SettingsVm::setTrayEnabled(bool on)
{
#ifdef Q_OS_ANDROID
    Q_UNUSED(on);
    emit toast(QStringLiteral("Android 不支持系统托盘"), QStringLiteral("text"));
#else
    UiPrefs::Set(QStringLiteral("trayEnabled"), on);
    emit changed();
    emit toast(on ? QStringLiteral("托盘图标将在重启后出现")
                  : QStringLiteral("托盘图标将在重启后移除"),
               QStringLiteral("text"));
#endif
}

// ------------------------------------------------------------ UA 池
QString SettingsVm::uaMode() const { return UaPool::Mode(); }

QString SettingsVm::uaPoolText() const
{
    return UaPool::Pool().join(QLatin1Char('\n'));
}

void SettingsVm::setUaMode(const QString &mode)
{
    if (!UaPool::IsValidMode(mode.trimmed().toLower()))
        return;
    UaPool::SetMode(mode);
    emit changed();
}

bool SettingsVm::saveUaPool(const QString &text)
{
    UaPool::SetPool(SplitLines(text));
    emit changed();
    emit toast(QStringLiteral("UA 池已保存（%1 条）").arg(UaPool::Pool().size()),
               QStringLiteral("success"));
    return true;
}

// ------------------------------------------------------------ 更新通道
QString SettingsVm::updateChannel() const
{
    return UiPrefs::GetString(QStringLiteral("updateChannel")).trimmed().toLower()
                   == QLatin1String("beta")
               ? QStringLiteral("beta")
               : QStringLiteral("stable");
}

void SettingsVm::setUpdateChannel(const QString &channel)
{
    const QString v = channel.trimmed().toLower() == QLatin1String("beta")
                          ? QStringLiteral("beta")
                          : QStringLiteral("stable");
    UiPrefs::Set(QStringLiteral("updateChannel"), v);
    ApplyUpdateChannel();
    emit changed();
}

void SettingsVm::ApplyUpdateChannel()
{
    if (UpdateChecker *uc = AppContext::I().updates())
        uc->SetPreRelease(updateChannel() == QLatin1String("beta"));
}

// ------------------------------------------------------------ 目录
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
    cacheDirty_ = true;
    emit changed();
    emit cacheUsageChanged();
    emit toast(QStringLiteral("缓存目录已更新"), QStringLiteral("success"));
    return true;
}

void SettingsVm::resetCacheDir()
{
    if (!CachePath::SetRoot(CachePath::DefaultRoot())) {
        emit toast(QStringLiteral("恢复默认缓存目录失败，配置未修改"), QStringLiteral("danger"));
        return;
    }
    cacheDirty_ = true;
    emit changed();
    emit cacheUsageChanged();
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

// ------------------------------------------------------------ Android SAF
bool SettingsVm::safSupported() const { return SafPicker::Supported(); }

QString SettingsVm::safTreeName() const { return SafPicker::TreeName(); }

void SettingsVm::pickSafTree()
{
    SafPicker::PickTree([this](bool ok, const QString &uri, const QString &name) {
        if (!ok) {
            emit toast(QStringLiteral("未选择目录"), QStringLiteral("text"));
            return;
        }
        SafPicker::SetTree(uri, name);
        emit changed();
        emit toast(QStringLiteral("已授权目录：%1").arg(SafPicker::TreeName()),
                   QStringLiteral("success"));
    });
}

void SettingsVm::clearSafTree()
{
    SafPicker::ClearTree();
    emit changed();
    emit toast(QStringLiteral("已取消目录授权"), QStringLiteral("text"));
}

void SettingsVm::PickDirSaf(const QString &kind)
{
    if (!SafPicker::Supported()) {
        emit toast(QStringLiteral("当前平台不支持 SAF 目录选择"), QStringLiteral("danger"));
        return;
    }
    SafPicker::PickWritableDirectory(
        [this, kind](bool ok, const QString &path, const QString &name, const QString &err) {
            Q_UNUSED(name)
            if (!ok) {
                emit toast(err.isEmpty() ? QStringLiteral("未选择目录") : err,
                           err == QStringLiteral("未选择目录") ? QStringLiteral("text")
                                                              : QStringLiteral("danger"));
                return;
            }
            emit safDirPicked(kind, path);
        });
}

void SettingsVm::pickCacheDirSaf()
{
    PickDirSaf(QStringLiteral("cache"));
}

void SettingsVm::pickDownloadDirSaf()
{
    PickDirSaf(QStringLiteral("download"));
}
