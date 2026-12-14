// 批量超分（QML 单例 BatchSr）：对本地目录里的图片逐张超分。
//
// 与阅读器超分的区别：阅读器是「单张、跟着翻页」，这里是「一批、后台跑、
// 可以暂停 / 取消 / 重试」。因此：
//   * SrEngine::UpscaleEx 是同步阻塞的，每一张都放 QtConcurrent 工作线程，
//     结果用 QFutureWatcher::finished（queued）回主线程再改列表；
//   * 一次只跑一张：ORT 会话虽线程安全，但并发两页只会互相拖慢；
//   * 暂停 / 取消都靠 std::atomic_bool 传给 UpscaleEx，让正在跑的那张尽快
//     收手（UpscaleEx 会在 tile 之间检查），该张回到「待处理」而不是「失败」。
//
// 超分是否可用只用 SrEngine::CanAttempt（只查文件、不建会话，GUI 线程安全）；
// Available()/Status() 会同步建会话、可能卡数秒，绝不在这里调。
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include <atomic>

// 单张图的作业结果（工作线程产出，主线程消费）
struct BatchSrJob {
    bool ok = false;
    bool canceled = false;
    bool skipped = false;  // 输出已存在且开启了「跳过已存在」
    QString error;
    QString dst;           // 实际写出的文件（改过扩展名时与源不同名）
    QString note;          // 成功时的补充说明
    double ms = 0.0;
};

class BatchSrVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString inputDir READ inputDir NOTIFY changed)
    Q_PROPERTY(QString outputDir READ outputDir NOTIFY changed)
    Q_PROPERTY(QString defaultOutputDir READ defaultOutputDir NOTIFY changed)
    Q_PROPERTY(QString defaultDir READ defaultDir NOTIFY changed)
    Q_PROPERTY(QStringList dirSuggestions READ dirSuggestions NOTIFY changed)
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY changed)
    Q_PROPERTY(int doneCount READ doneCount NOTIFY changed)
    Q_PROPERTY(int failedCount READ failedCount NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY stateChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool skipExisting READ skipExisting WRITE setSkipExisting NOTIFY stateChanged)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY progressChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY progressChanged)
    Q_PROPERTY(int currentPercent READ currentPercent NOTIFY progressChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(bool canAttempt READ canAttempt NOTIFY availabilityChanged)
    Q_PROPERTY(QString unavailableReason READ unavailableReason NOTIFY availabilityChanged)
    Q_PROPERTY(QString modelName READ modelName NOTIFY availabilityChanged)
    Q_PROPERTY(int scale READ scale NOTIFY availabilityChanged)
    Q_PROPERTY(QString status READ status NOTIFY availabilityChanged)

public:
    static BatchSrVm &I();

    QString inputDir() const { return inputDir_; }
    QString outputDir() const { return outputDir_; }
    QString defaultOutputDir() const;
    QString defaultDir() const;
    QStringList dirSuggestions() const { return dirSuggestions_; }
    QVariantList items() const { return rows_; }
    int totalCount() const { return int(items_.size()); }
    int doneCount() const { return done_; }
    int failedCount() const { return failed_; }
    bool running() const { return running_; }
    bool paused() const { return paused_; }
    bool busy() const { return busy_; }
    bool skipExisting() const { return skipExisting_; }
    int currentIndex() const { return currentIndex_; }
    QString currentName() const;
    int currentPercent() const { return currentPercent_; }
    QString error() const { return error_; }
    bool canAttempt() const { return canAttempt_; }
    QString unavailableReason() const { return unavailableReason_; }
    QString modelName() const { return modelName_; }
    int scale() const { return scale_; }
    QString status() const { return status_; }

    void setSkipExisting(bool on);

    // 重新探测超分是否可用（只走 CanAttempt / LightStatus，GUI 线程安全）
    Q_INVOKABLE void refreshAvailability();
    // 列出已下载目录里含图片的子目录（给没有目录选择器的平台用）
    Q_INVOKABLE void loadDirSuggestions();

    // 目录：dir 是本地路径；*Url 接受 FolderDialog 给的 "file:///..." 并转成路径
    Q_INVOKABLE bool setInputDir(const QString &dir);
    Q_INVOKABLE bool setInputDirUrl(const QString &url);
    Q_INVOKABLE bool setOutputDir(const QString &dir);
    Q_INVOKABLE bool setOutputDirUrl(const QString &url);
    Q_INVOKABLE void useDefaultOutputDir();
    Q_INVOKABLE bool scan();
    // 导入单张 / 多张本地图片（FileDialog 给的是 file:// URL；addPaths 收本地路径）。
    // 与目录扫描共用同一份列表：重复路径、非图片、不存在的文件都会被跳过。
    // 返回实际新增的条数。
    Q_INVOKABLE int addFiles(const QStringList &urls);
    Q_INVOKABLE int addPaths(const QStringList &paths);

    Q_INVOKABLE void start();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clear();
    Q_INVOKABLE void retry(int index);
    Q_INVOKABLE void retryFailed();
    // 离开页面时把推理资源还给系统（SrEngine::ReleaseForIdle）
    Q_INVOKABLE void releaseIdle();

signals:
    void changed();
    void stateChanged();
    void progressChanged();
    void availabilityChanged();
    void toast(QString text, QString tone);

private:
    enum State { Pending = 0, Running = 1, Done = 2, Failed = 3 };

    struct Item {
        QString name;
        QString src;
        QString dst;
        // 输出文件名：空 = 按源文件名推导；导入的图片与已有条目重名时给唯一名，
        // 否则两张同名图会互相覆盖结果。
        QString outName;
        int state = Pending;
        QString error;
        QString note;
        double ms = 0.0;
    };

    BatchSrVm();
    void LoadPrefs();
    void SavePrefs() const;
    void Rebuild();
    void Pump();
    void OnJobDone(int index, const BatchSrJob &job);
    bool OutputOverlapsSources(const QString &dir) const;
    BatchSrJob RunOne(const QString &src, const QString &outDir, const QString &model,
                      const QString &outName);

    QVector<Item> items_;
    QVariantList rows_;
    QStringList dirSuggestions_;
    QString inputDir_;
    QString outputDir_;
    bool outputCustom_ = false;
    bool skipExisting_ = false;
    int done_ = 0;
    int failed_ = 0;
    bool running_ = false;
    bool paused_ = false;
    bool busy_ = false;
    int currentIndex_ = -1;
    int currentPercent_ = 0;
    QString error_;
    bool canAttempt_ = false;
    QString unavailableReason_;
    QString modelName_;
    int scale_ = 2;
    QString status_;
    // 正在跑的那张图的取消标志；暂停 / 取消时置位
    std::atomic_bool cancel_{false};
};
