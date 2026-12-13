// 下载队列（QML 单例 Downloads）。
//
// 旧层的下载管理只有「全部暂停/继续」+ 逐行操作，没有批量删除；
// 这里支持多选批量操作，并保留逐行操作。DownloadManager::Changed 是高频信号，
// 这里按 200ms 节流刷新（与旧层一致）。
//
// 第二个队列：格式转换（ConvertQueue）。下载完成后按设置自动入队，
// 也可以对单个任务手动入队 —— 两者互不阻塞。
#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

class ConvertQueue;

class DownloadsVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY changed)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY changed)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY changed)
    Q_PROPERTY(bool anyActive READ anyActive NOTIFY changed)
    // ---- 转换队列 ----
    Q_PROPERTY(QVariantList convertTasks READ convertTasks NOTIFY changed)
    Q_PROPERTY(QString convertFormat READ convertFormat WRITE setConvertFormat NOTIFY changed)
    Q_PROPERTY(bool converting READ converting NOTIFY changed)

public:
    static DownloadsVm &I();

    QVariantList tasks() const { return tasks_; }
    int totalCount() const { return int(tasks_.size()); }
    int activeCount() const { return active_; }
    bool anyActive() const { return active_ > 0; }
    QVariantList convertTasks() const { return convertTasks_; }
    QString convertFormat() const;
    void setConvertFormat(const QString &fmt);
    bool converting() const;

    Q_INVOKABLE void pause(const QString &key);
    Q_INVOKABLE void resume(const QString &key);
    Q_INVOKABLE void retry(const QString &key);
    // deleteFiles=true 会删掉磁盘上的图：必须由调用方先弹确认框
    Q_INVOKABLE void remove(const QString &key, bool deleteFiles);
    Q_INVOKABLE void pauseAll();
    Q_INVOKABLE void resumeAll();
    Q_INVOKABLE void removeMany(const QStringList &keys, bool deleteFiles);
    // 复制漫画 ID 到剪贴板
    Q_INVOKABLE void copyAlbumId(const QString &key);
    // 打开任务所在目录
    Q_INVOKABLE bool openDir(const QString &key);
    // 导入到本地库：已在下载根里的只登记成本地收藏，根外的整本复制进来
    Q_INVOKABLE bool importToLibrary(const QString &key);
    // 手动把一个任务的目录送进转换队列（fmt 空 = 用当前设置）
    Q_INVOKABLE QString enqueueConvert(const QString &key, const QString &fmt = QString());
    Q_INVOKABLE void cancelConvert(const QString &id);
    Q_INVOKABLE void clearFinishedConverts();

signals:
    void changed();
    void toast(QString text, QString tone);

private:
    DownloadsVm();
    void Refresh();
    void RefreshConvert();

    QVariantList tasks_;
    QVariantList convertTasks_;
    int active_ = 0;
    QTimer throttle_;
    ConvertQueue *convert_ = nullptr;
};
