// 阅读器（QML 单例 Reader）：章节页加载 + 阅读偏好。
//
// 页面层是纯 QML 重写（旧层是 C++ 单视口自绘 ReaderView）。页图加载仍复用
// PageLoader（协议层：/chapter 页表、并发下载、WebP 解码、scramble 还原、落盘）。
//
// 阅读偏好沿用旧层的落盘位置与键名（ui.ini 的 reader/*），升级后不丢设置。
#pragma once

#include <QObject>
#include <QStringList>

class ReaderVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList pages READ pages NOTIFY pagesChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)
    Q_PROPERTY(int done READ done NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString chapterId READ chapterId NOTIFY stateChanged)
    Q_PROPERTY(QString label READ label NOTIFY stateChanged)

    Q_PROPERTY(int mode READ mode WRITE setMode NOTIFY prefsChanged)
    Q_PROPERTY(int zoom READ zoom WRITE setZoom NOTIFY prefsChanged)
    Q_PROPERTY(bool autoSr READ autoSr WRITE setAutoSr NOTIFY prefsChanged)
    Q_PROPERTY(int turnMs READ turnMs WRITE setTurnMs NOTIFY prefsChanged)
    Q_PROPERTY(int scrollStep READ scrollStep WRITE setScrollStep NOTIFY prefsChanged)
    Q_PROPERTY(int scrollMs READ scrollMs WRITE setScrollMs NOTIFY prefsChanged)

public:
    static ReaderVm &I();

    QStringList pages() const { return pages_; }
    int total() const { return total_; }
    int done() const { return done_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    QString chapterId() const { return chapterId_; }
    QString label() const { return label_; }

    int mode() const { return mode_; }
    int zoom() const { return zoom_; }
    bool autoSr() const { return autoSr_; }
    int turnMs() const { return turnMs_; }
    int scrollStep() const { return scrollStep_; }
    int scrollMs() const { return scrollMs_; }

    void setMode(int m);
    void setZoom(int percent);
    void setAutoSr(bool on);
    void setTurnMs(int ms);
    void setScrollStep(int px);
    void setScrollMs(int ms);

    Q_INVOKABLE void open(const QString &chapterId, const QString &label);
    // 本地目录（已下载的章节）：直接扫文件，不走网络
    Q_INVOKABLE void openLocal(const QString &dir);
    // 记录一次阅读：历史页据此显示，清空历史时才真的删数据
    Q_INVOKABLE void recordRead(const QString &albumId, const QString &albumTitle,
                                const QString &chapterId, const QString &chapterName);
    Q_INVOKABLE void close();

signals:
    void pagesChanged();
    void stateChanged();
    void prefsChanged();

private:
    ReaderVm();
    void Wire();
    void LoadPrefs();
    void SavePref(const QString &key, const QVariant &value);

    QStringList pages_;
    int total_ = 0;
    int done_ = 0;
    bool loading_ = false;
    QString error_;
    QString chapterId_;
    QString label_;

    int mode_ = 1;
    int zoom_ = 100;
    bool autoSr_ = false;
    int turnMs_ = 5000;
    int scrollStep_ = 20;
    int scrollMs_ = 100;
};
