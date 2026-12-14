// 全局应用状态与账号动作（QML 单例 App）。
#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QVariantList>

class AppVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY userChanged)
    Q_PROPERTY(QString userName READ userName NOTIFY userChanged)
    Q_PROPERTY(QString userTitle READ userTitle NOTIFY userChanged)
    Q_PROPERTY(int coins READ coins NOTIFY userChanged)
    Q_PROPERTY(int level READ level NOTIFY userChanged)
    Q_PROPERTY(int favorites READ favorites NOTIFY userChanged)
    Q_PROPERTY(int favoritesMax READ favoritesMax NOTIFY userChanged)
    Q_PROPERTY(bool signedToday READ signedToday NOTIFY userChanged)
    Q_PROPERTY(QString expiredReason READ expiredReason NOTIFY userChanged)
    Q_PROPERTY(QString proxyName READ proxyName NOTIFY userChanged)
    Q_PROPERTY(QString proxyImgName READ proxyImgName NOTIFY userChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // 观测：启动预热 /setting 是否已经排入队列（回归断言每条启动路径只排一次）。
    Q_PROPERTY(bool startupWarmupQueued READ startupWarmupQueued NOTIFY userChanged)
    // ---- 多账号 ----
    // [{name, title, level, coins, active}]
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY userChanged)
    // ---- 补签 ----
    Q_PROPERTY(int makeupLimit READ makeupLimit NOTIFY userChanged)
    Q_PROPERTY(int makeupUsed READ makeupUsed NOTIFY userChanged)
    // [{day, signed}]（按日升序）
    Q_PROPERTY(QVariantList signRecord READ signRecord NOTIFY userChanged)
    Q_PROPERTY(bool canSignAgain READ canSignAgain NOTIFY userChanged)

public:
    static AppVm &I();

    bool loggedIn() const;
    QString userName() const;
    QString userTitle() const;
    int coins() const;
    int level() const;
    int favorites() const;
    int favoritesMax() const;
    bool signedToday() const;
    QString expiredReason() const;
    QString proxyName() const;
    QString proxyImgName() const;
    bool busy() const { return busy_; }
    // 观测：启动预热 /setting 是否已经排入队列（回归断言每条启动路径只排一次）。
    bool startupWarmupQueued() const { return startupWarmupQueued_; }
    QVariantList accounts() const;
    int makeupLimit() const;
    int makeupUsed() const;
    QVariantList signRecord() const;
    bool canSignAgain() const;

    Q_INVOKABLE void login(const QString &user, const QString &password);
    Q_INVOKABLE void logout();
    Q_INVOKABLE void sign();
    Q_INVOKABLE void refreshDaily();
    // 补签：自动挑最早一个未签且不晚于今天的日子
    Q_INVOKABLE void signAgain();
    // 多账号：切换 / 删除（切换会写回 session.ini 并重新拉签到信息）
    Q_INVOKABLE bool switchAccount(const QString &name);
    Q_INVOKABLE bool removeAccount(const QString &name);
    // 启动预热 /setting：必须等首屏请求入队后再调用（见 Main.qml 的 Qt.callLater）。
    Q_INVOKABLE void startupWarmup();
    void SetStartupWarmupEnabled(bool on) { startupWarmupEnabled_ = on; }

signals:
    void userChanged();
    void busyChanged();
    void toast(QString text, QString tone);
    void loginFailed(QString error);
    void loginSucceeded();

private:
    AppVm();
    void Wire();

    bool busy_ = false;
    bool startupWarmupQueued_ = false;
    bool startupWarmupEnabled_ = true;
    // 补签额度与签到记录：由 /daily 的 DailyDetailReady 带回后缓存在这里
    // （界面读属性时不再去问内核，测试也能直接喂信号驱动）
    int makeupLimit_ = 0;
    int makeupUsed_ = 0;
    QMap<int, bool> signRecord_;
};
