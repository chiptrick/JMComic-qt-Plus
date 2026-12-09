// 作品评论（QML 单例 Comments）。
#pragma once

#include <QObject>
#include <QVariantList>

class CommentsVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList comments READ comments NOTIFY changed)
    Q_PROPERTY(QString albumId READ albumId NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool sending READ sending NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)

public:
    static CommentsVm &I();

    QVariantList comments() const { return comments_; }
    QString albumId() const { return albumId_; }
    bool loading() const { return loading_; }
    bool sending() const { return sending_; }
    QString error() const { return error_; }
    int total() const { return total_; }

    Q_INVOKABLE void load(const QString &albumId, int page = 1);
    Q_INVOKABLE bool send(const QString &text);

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    CommentsVm();

    QVariantList comments_;
    QString albumId_;
    bool loading_ = false;
    bool sending_ = false;
    QString error_;
    int total_ = 0;
};
