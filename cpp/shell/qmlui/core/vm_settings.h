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

    // 目录修改会动磁盘数据：调用方必须先弹确认框
    Q_INVOKABLE bool setCacheDir(const QString &dir);
    Q_INVOKABLE void resetCacheDir();
    Q_INVOKABLE bool setDownloadDir(const QString &dir);
    Q_INVOKABLE void resetDownloadDir();
    // FolderDialog 给的是 "file:///C:/..."；转成本地路径后交给 set*Dir。
    // 已经是本地路径时原样返回（手填路径走同一条入口）。
    Q_INVOKABLE QString urlToPath(const QString &url) const;
    Q_INVOKABLE void resetFont();

signals:
    void changed();
    void languageChanged(const QString &language);
    void toast(QString text, QString tone);

private:
    SettingsVm();
};
