// 网络存储（QML 单例 Nas）：节点增删、校验与探测 + WebDAV 浏览与下载。
//
// 能力边界如实表达：只有 WebDAV 节点能"浏览"（PROPFIND Depth:1）与"下载"（GET）；
// 本地目录与 SMB 共享只做可用性校验，界面上给说明文字而不是点不动的按钮。
//
// 线程约定（参考 vm_sr.cpp）：NasStore::ListDir / Download 是同步阻塞的，
// 这里统一丢给 QtConcurrent 工作线程，结果用 QFutureWatcher::finished（queued）
// 回主线程再改模型；下载进度在工作线程里产生，用 QMetaObject::invokeMethod
// （QueuedConnection）搬回主线程刷新进度条。取消靠 std::atomic_bool 传给内核，
// 内核在 readyRead 与 200ms 轮询里都会检查，卡住时也能立刻收手。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

#include <atomic>

#include "nas_store.h"

class NasVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY changed)
    Q_PROPERTY(QStringList types READ types CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

    // WebDAV 浏览会话
    Q_PROPERTY(bool browsing READ browsing NOTIFY browseChanged)
    Q_PROPERTY(QString browseNodeName READ browseNodeName NOTIFY browseChanged)
    Q_PROPERTY(QString browseUrl READ browseUrl NOTIFY browseChanged)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY browseChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY browseChanged)
    Q_PROPERTY(QString listError READ listError NOTIFY browseChanged)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY browseChanged)

    // 下载（一次一个；失败/取消后可重试）
    Q_PROPERTY(QString downloadDir READ downloadDir CONSTANT)
    Q_PROPERTY(bool transferring READ transferring NOTIFY transferChanged)
    Q_PROPERTY(QString transferState READ transferState NOTIFY transferChanged)
    Q_PROPERTY(QString transferName READ transferName NOTIFY transferChanged)
    Q_PROPERTY(QString transferPath READ transferPath NOTIFY transferChanged)
    Q_PROPERTY(QString transferError READ transferError NOTIFY transferChanged)
    Q_PROPERTY(QString transferText READ transferText NOTIFY transferChanged)
    Q_PROPERTY(int transferPercent READ transferPercent NOTIFY transferChanged)
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY transferChanged)

public:
    static NasVm &I();

    QVariantList nodes() const { return nodes_; }
    QStringList types() const;
    bool busy() const { return busy_; }
    QString error() const { return error_; }

    bool browsing() const { return browsing_; }
    QString browseNodeName() const { return browseNode_.name; }
    QString browseUrl() const { return browseUrl_; }
    bool canGoUp() const;
    bool listing() const { return listing_; }
    QString listError() const { return listError_; }
    QVariantList entries() const { return entries_; }

    QString downloadDir() const;
    bool transferring() const { return transferring_; }
    QString transferState() const { return transferState_; }
    QString transferName() const { return transferName_; }
    QString transferPath() const { return transferPath_; }
    QString transferError() const { return transferError_; }
    QString transferText() const;
    int transferPercent() const;
    bool canRetry() const;

    Q_INVOKABLE void reload();
    Q_INVOKABLE bool add(const QString &name, const QString &type, const QString &target,
                         const QString &user, const QString &pass);
    Q_INVOKABLE bool remove(const QString &id);
    Q_INVOKABLE void probe(const QString &id);

    // ---- 浏览 ----
    Q_INVOKABLE void openNode(const QString &id);
    Q_INVOKABLE void closeBrowse();
    Q_INVOKABLE void refreshDir();
    Q_INVOKABLE void goUp();
    Q_INVOKABLE void openEntry(int index);

    // ---- 下载 ----
    Q_INVOKABLE bool localExists(const QString &name);
    Q_INVOKABLE void download(const QString &name, const QString &url, qint64 size,
                              bool overwrite);
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void retryDownload();

signals:
    void changed();
    void stateChanged();
    void browseChanged();
    void transferChanged();
    void toast(QString text, QString tone);

private:
    NasVm();
    void Rebuild();
    void RebuildEntries();
    void List();
    void StartDownload(const QString &file, const QString &url, qint64 size,
                       const QString &dest);

    QVariantList nodes_;
    bool busy_ = false;
    QString error_;

    // 浏览会话
    NasNode browseNode_;
    bool browsing_ = false;
    bool listing_ = false;
    QString browseUrl_;
    QString listError_;
    QVector<NasEntry> entryVec_;
    QVariantList entries_;
    int listSeq_ = 0;

    // 下载
    std::atomic<bool> cancel_{false};
    bool transferring_ = false;
    QString transferState_ = QStringLiteral("idle");
    QString transferName_;
    QString transferPath_;
    QString transferError_;
    qint64 transferDone_ = 0;
    qint64 transferTotal_ = 0;
    QString lastName_;
    QString lastUrl_;
    qint64 lastSize_ = -1;
};
