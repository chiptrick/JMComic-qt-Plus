// 关于与更新检查（QML 单例 About）。
#pragma once

#include <QObject>

class AboutVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(bool hasUpdate READ hasUpdate NOTIFY stateChanged)
    Q_PROPERTY(QString newVersion READ newVersion NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString changelog READ changelog NOTIFY stateChanged)
    Q_PROPERTY(QString selfTest READ selfTest CONSTANT)

public:
    static AboutVm &I();

    QString version() const;
    bool checking() const { return checking_; }
    bool hasUpdate() const { return hasUpdate_; }
    QString newVersion() const { return newVersion_; }
    QString error() const { return error_; }
    QString changelog() const { return changelog_; }
    QString selfTest() const;

    Q_INVOKABLE void checkUpdate();

signals:
    void stateChanged();

private:
    AboutVm();

    bool checking_ = false;
    bool hasUpdate_ = false;
    QString newVersion_;
    QString error_;
    QString changelog_;
};
