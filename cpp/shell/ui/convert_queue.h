// 下载格式转换：独立于下载队列的第二个队列（jpg → png / webp）。
//
// 为什么单独一个队列：下载要抢网络、转换要抢磁盘/CPU，混在一个队列里会互相
// 拖慢；而且转换是「事后处理」，用户可能在下载完成后才想转格式。
//
// 失败回退：任何一步失败（解码失败 / 目标格式不可写 / 目标已存在）都保留原文件，
// 绝不出现「原图没了、新图也没有」的中间态 —— 先写 .part，成功后再原子改名，
// 最后才删原图。
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

class ConvertQueue : public QObject
{
    Q_OBJECT
public:
    enum State { Queued = 0, Running, Done, Failed, Cancelled };

    struct Task {
        QString id;
        QString dir;
        QString toFmt;
        int total = 0;
        int done = 0;
        int failed = 0;
        State state = Queued;
        QString error;
    };

    explicit ConvertQueue(QObject *parent = nullptr);

    // 目标格式白名单（刻意只放 Qt 自带编解码能写、且体积收益明确的两条）
    static QStringList TargetFormats();
    static QStringList SourceSuffixes();
    static bool IsSupportedTarget(const QString &fmt);
    // 当前环境的 QImageWriter 是否真的能写这个格式（缺插件时必须如实失败）
    static bool WriterAvailable(const QString &fmt);
    static QString TargetPath(const QString &src, const QString &toFmt);

    // 入队一个目录；返回任务 id（目录不存在 / 格式不支持 → 空串）
    QString Enqueue(const QString &dir, const QString &toFmt);
    void Cancel(const QString &id);
    void CancelAll();
    void ClearFinished();
    QVector<Task> Tasks() const { return tasks_; }
    bool Busy() const;
    // 同步跑完全部排队任务（测试用；界面走事件循环分片）
    void ProcessAll();

signals:
    void Changed();
    void TaskFinished(const QString &id, bool ok, const QString &message);

private:
    int IndexOf(const QString &id) const;
    bool Prepare(int index);
    void Pump();
    void Step();
    void Finish(int index);
    bool ConvertOne(const QString &src, const QString &toFmt, QString *err);

    QVector<Task> tasks_;
    QTimer timer_;
    QStringList files_;
    int active_ = -1;
    int seq_ = 0;
};
