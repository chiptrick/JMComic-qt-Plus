// 下载队列（QML 单例 Downloads）。
//
// 旧层的下载管理只有「全部暂停/继续」+ 逐行操作，没有批量删除；
// 这里支持多选批量操作，并保留逐行操作。DownloadManager::Changed 是高频信号，
// 这里按 200ms 节流刷新（与旧层一致）。
#pragma once

#include <QObject>
#include <QTimer>
#include <QVariantList>

class DownloadsVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY changed)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY changed)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY changed)
    Q_PROPERTY(bool anyActive READ anyActive NOTIFY changed)

public:
    static DownloadsVm &I();

    QVariantList tasks() const { return tasks_; }
    int totalCount() const { return int(tasks_.size()); }
    int activeCount() const { return active_; }
    bool anyActive() const { return active_ > 0; }

    Q_INVOKABLE void pause(const QString &key);
    Q_INVOKABLE void resume(const QString &key);
    Q_INVOKABLE void retry(const QString &key);
    // deleteFiles=true 会删掉磁盘上的图：必须由调用方先弹确认框
    Q_INVOKABLE void remove(const QString &key, bool deleteFiles);
    Q_INVOKABLE void pauseAll();
    Q_INVOKABLE void resumeAll();
    Q_INVOKABLE void removeMany(const QStringList &keys, bool deleteFiles);

signals:
    void changed();
    void toast(QString text, QString tone);

private:
    DownloadsVm();
    void Refresh();

    QVariantList tasks_;
    int active_ = 0;
    QTimer throttle_;
};
