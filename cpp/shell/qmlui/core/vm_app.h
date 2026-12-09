// 全局应用状态与账号动作（QML 单例 App）。
#pragma once

#include <QObject>
#include <QString>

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

    Q_INVOKABLE void login(const QString &user, const QString &password);
    Q_INVOKABLE void logout();
    Q_INVOKABLE void sign();
    Q_INVOKABLE void refreshDaily();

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
};
