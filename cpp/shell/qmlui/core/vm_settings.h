// 设置（QML 单例 Settings）。
//
// 只暴露**真正生效**的项。旧层有 6 个只写不读的装饰控件（语言 / 开机自启 /
// 亮度 / 自动翻页 / 超时 / 并发数）与一个没有 connect 的代理下拉——这里不出现，
// 不做「改了没反应」的界面。
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class SettingsVm : public QObject
{
    Q_OBJECT
    // 外观
    Q_PROPERTY(QString themeMode READ themeMode WRITE setThemeMode NOTIFY changed)
    Q_PROPERTY(QString accentName READ accentName WRITE setAccentName NOTIFY changed)
    Q_PROPERTY(qreal fontScale READ fontScale WRITE setFontScale NOTIFY changed)
    Q_PROPERTY(bool motionEnabled READ motionEnabled WRITE setMotionEnabled NOTIFY changed)
    Q_PROPERTY(bool systemReducedMotion READ systemReducedMotion NOTIFY changed)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    // 字体
    Q_PROPERTY(bool customFont READ customFont WRITE setCustomFont NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY changed)
    Q_PROPERTY(int fontWeight READ fontWeight WRITE setFontWeight NOTIFY changed)
    Q_PROPERTY(int fontPointSize READ fontPointSize WRITE setFontPointSize NOTIFY changed)
    Q_PROPERTY(QString fontStatus READ fontStatus NOTIFY changed)
    Q_PROPERTY(QStringList fontFamilies READ fontFamilies NOTIFY changed)
    // 目录
    Q_PROPERTY(QString cacheDir READ cacheDir NOTIFY changed)
    Q_PROPERTY(QString cacheDirDefault READ cacheDirDefault NOTIFY changed)
    Q_PROPERTY(QString downloadDir READ downloadDir NOTIFY changed)
    Q_PROPERTY(QString downloadDirDefault READ downloadDirDefault NOTIFY changed)
    Q_PROPERTY(QString version READ version CONSTANT)
    // ---- 屏蔽词（Python ForbidWords + 三粒度开关）----
    Q_PROPERTY(QString hideWordsText READ hideWordsText NOTIFY changed)
    Q_PROPERTY(bool hideCategory READ hideCategory WRITE setHideCategory NOTIFY changed)
    Q_PROPERTY(bool hideTag READ hideTag WRITE setHideTag NOTIFY changed)
    Q_PROPERTY(bool hideTitle READ hideTitle WRITE setHideTitle NOTIFY changed)
    // ---- 缓存管理 ----
    Q_PROPERTY(int cacheMaxMb READ cacheMaxMb WRITE setCacheMaxMb NOTIFY changed)
    Q_PROPERTY(int cacheMaxDays READ cacheMaxDays WRITE setCacheMaxDays NOTIFY changed)
    Q_PROPERTY(QString cacheUsage READ cacheUsage NOTIFY cacheUsageChanged)
    Q_PROPERTY(int cacheFiles READ cacheFiles NOTIFY cacheUsageChanged)
    // ---- 保存路径模板 ----
    Q_PROPERTY(QString savePathFormat READ savePathFormat NOTIFY changed)
    Q_PROPERTY(QString fileNameFormat READ fileNameFormat NOTIFY changed)
    // ---- 日志 ----
    Q_PROPERTY(QString logLevel READ logLevel WRITE setLogLevel NOTIFY changed)
    Q_PROPERTY(QString logPath READ logPath NOTIFY changed)
    // ---- 列表外观（Python CoverSize / TitleLine / NotCategoryShow / CategorySize）----
    Q_PROPERTY(int coverSize READ coverSize WRITE setCoverSize NOTIFY changed)
    Q_PROPERTY(int titleLines READ titleLines WRITE setTitleLines NOTIFY changed)
    Q_PROPERTY(bool showCategory READ showCategory WRITE setShowCategory NOTIFY changed)
    Q_PROPERTY(int categorySize READ categorySize WRITE setCategorySize NOTIFY changed)
    // ---- 窗口 / 托盘 ----
    Q_PROPERTY(bool frameless READ frameless WRITE setFrameless NOTIFY changed)
    Q_PROPERTY(bool trayEnabled READ trayEnabled WRITE setTrayEnabled NOTIFY changed)
    // ---- UA 池 ----
    Q_PROPERTY(QString uaMode READ uaMode WRITE setUaMode NOTIFY changed)
    Q_PROPERTY(QString uaPoolText READ uaPoolText NOTIFY changed)
    // ---- 更新通道 ----
    Q_PROPERTY(QString updateChannel READ updateChannel WRITE setUpdateChannel NOTIFY changed)

public:
    static SettingsVm &I();

    QString themeMode() const;
    QString accentName() const;
    qreal fontScale() const;
    bool motionEnabled() const;
    bool systemReducedMotion() const;
    QString language() const;
    void setThemeMode(const QString &mode);
    void setAccentName(const QString &name);
    void setFontScale(qreal scale);
    void setMotionEnabled(bool on);
    void setLanguage(const QString &language);

    bool customFont() const;
    QString fontFamily() const;
    int fontWeight() const;
    int fontPointSize() const;
    QString fontStatus() const;
    QStringList fontFamilies() const;
    void setCustomFont(bool on);
    void setFontFamily(const QString &family);
    void setFontWeight(int w);
    void setFontPointSize(int pt);

    QString cacheDir() const;
    QString cacheDirDefault() const;
    QString downloadDir() const;
    QString downloadDirDefault() const;
    QString version() const;

    // 屏蔽词
    QString hideWordsText() const;
    bool hideCategory() const;
    bool hideTag() const;
    bool hideTitle() const;
    void setHideCategory(bool on);
    void setHideTag(bool on);
    void setHideTitle(bool on);

    // 缓存管理
    int cacheMaxMb() const;
    int cacheMaxDays() const;
    QString cacheUsage() const;
    int cacheFiles() const;
    void setCacheMaxMb(int mb);
    void setCacheMaxDays(int days);

    // 保存路径模板
    QString savePathFormat() const;
    QString fileNameFormat() const;

    // 日志
    QString logLevel() const;
    QString logPath() const;
    void setLogLevel(const QString &level);

    // 列表外观
    int coverSize() const;
    int titleLines() const;
    bool showCategory() const;
    int categorySize() const;
    void setCoverSize(int px);
    void setTitleLines(int lines);
    void setShowCategory(bool on);
    void setCategorySize(int px);

    // 窗口 / 托盘
    bool frameless() const;
    bool trayEnabled() const;
    void setFrameless(bool on);
    void setTrayEnabled(bool on);

    // UA 池
    QString uaMode() const;
    QString uaPoolText() const;
    void setUaMode(const QString &mode);

    // 更新通道：stable / beta
    QString updateChannel() const;
    void setUpdateChannel(const QString &channel);

    // 目录修改会动磁盘数据：调用方必须先弹确认框
    Q_INVOKABLE bool setCacheDir(const QString &dir);
    Q_INVOKABLE void resetCacheDir();
    Q_INVOKABLE bool setDownloadDir(const QString &dir);
    Q_INVOKABLE void resetDownloadDir();
    // FolderDialog 给的是 "file:///C:/..."；转成本地路径后交给 set*Dir。
    // 已经是本地路径时原样返回（手填路径走同一条入口）。
    Q_INVOKABLE QString urlToPath(const QString &url) const;
    Q_INVOKABLE void resetFont();

    // 屏蔽词：text 用换行/逗号分隔
    Q_INVOKABLE void saveHideWords(const QString &text);
    Q_INVOKABLE void resetHideWords();
    // 缓存：重新统计占用 / 立即按策略清理（返回删除的文件数）
    Q_INVOKABLE void refreshCacheUsage();
    Q_INVOKABLE int cleanCache();
    // 保存路径模板：非法模板返回 false，磁盘上的旧值不变
    Q_INVOKABLE bool setSavePathFormat(const QString &tpl);
    Q_INVOKABLE bool setFileNameFormat(const QString &tpl);
    Q_INVOKABLE void resetPathTemplates();
    Q_INVOKABLE QString previewSavePath(const QString &album, const QString &author,
                                         const QString &chapter);
    // 日志窗口
    Q_INVOKABLE QStringList tailLogs(int maxLines = 200);
    Q_INVOKABLE void clearLogs();
    // UA 池：text 用换行分隔
    Q_INVOKABLE bool saveUaPool(const QString &text);
    // Android SAF 目录选择（桌面恒不支持，界面据此不显示按钮）
    Q_INVOKABLE bool safSupported() const;
    Q_INVOKABLE QString safTreeName() const;
    Q_INVOKABLE void pickSafTree();
    Q_INVOKABLE void clearSafTree();
    // Android：用系统 SAF 选择器选缓存/下载目录并映射为本机路径；
    // 选中后发出 safDirPicked(kind, path)，由设置页弹确认框后再落盘。
    Q_INVOKABLE void pickCacheDirSaf();
    Q_INVOKABLE void pickDownloadDirSaf();

signals:
    void changed();
    void languageChanged(const QString &language);
    void cacheUsageChanged();
    void toast(QString text, QString tone);
    void safDirPicked(const QString &kind, const QString &path);

private:
    SettingsVm();
    void ApplyUpdateChannel();
    // 占用统计要扫盘：只在脏的时候重算，避免 QML 每次求值都递归一遍缓存目录
    void EnsureCacheUsage() const;
    void PickDirSaf(const QString &kind);

    mutable QString cacheUsage_;
    mutable int cacheFiles_ = 0;
    mutable bool cacheDirty_ = true;
};
