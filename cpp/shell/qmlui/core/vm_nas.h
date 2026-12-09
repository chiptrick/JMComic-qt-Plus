// 网络存储（QML 单例 Nas）：节点增删、校验与探测。
//
// 旧层的 WebDAV 浏览/下载未实现，页面上还留着「本期只支持校验」这种开发期文案。
// 这里如实表达能力边界：只做校验与探测，不做浏览。
#pragma once

#include <QObject>
#include <QVariantList>

class NasVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY changed)
    Q_PROPERTY(QStringList types READ types CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

public:
    static NasVm &I();

    QVariantList nodes() const { return nodes_; }
    QStringList types() const;
    bool busy() const { return busy_; }
    QString error() const { return error_; }

    Q_INVOKABLE void reload();
    Q_INVOKABLE bool add(const QString &name, const QString &type, const QString &target,
                         const QString &user, const QString &pass);
    Q_INVOKABLE bool remove(const QString &id);
    Q_INVOKABLE void probe(const QString &id);

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    NasVm();
    void Rebuild();

    QVariantList nodes_;
    bool busy_ = false;
    QString error_;
};
