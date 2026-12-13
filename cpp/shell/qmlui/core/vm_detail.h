// 作品详情（QML 单例 Detail）。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

struct JmAlbum;

class DetailVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString albumId READ albumId NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString author READ author NOTIFY changed)
    Q_PROPERTY(QString description READ description NOTIFY changed)
    Q_PROPERTY(QString coverSource READ coverSource NOTIFY changed)
    Q_PROPERTY(QStringList tags READ tags NOTIFY changed)
    // [{id, name}]
    Q_PROPERTY(QVariantList chapters READ chapters NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

public:
    static DetailVm &I();

    QString albumId() const { return albumId_; }
    QString title() const { return title_; }
    QString author() const { return author_; }
    QString description() const { return description_; }
    QString coverSource() const { return coverSource_; }
    QStringList tags() const { return tags_; }
    QVariantList chapters() const { return chapters_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }

    Q_INVOKABLE void open(const QString &albumId);
    // 测试支撑：不经网络注入一条迟到/当前响应。
    Q_INVOKABLE void simulateAlbumReadyForTest(const QString &albumId, const QString &title);
    Q_INVOKABLE void simulateAlbumFailedForTest(const QString &albumId, const QString &err);
    // 测试支撑：不触发任何网络请求，直接注入一条带 N 话的作品（多章节布局 /
    // 滚轮用例用）。open() 会发请求，离线时失败的响应会把注入的数据盖掉。
    Q_INVOKABLE void simulateAlbumChaptersForTest(const QString &albumId, const QString &title,
                                                 int chapterCount);
    // 下载：一次可给多章（详情页「下载全部 / 最新 N 话 / 自选」）
    Q_INVOKABLE void download(const QVariantList &chapters);
    Q_INVOKABLE void downloadAll();
    Q_INVOKABLE void downloadLatest(int count);

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    DetailVm();
    void Wire();
    void HandleAlbumReady(bool ok, const JmAlbum &album, const QString &err);

    QString albumId_;
    QString title_;
    QString author_;
    QString description_;
    QString coverSource_;
    QStringList tags_;
    QVariantList chapters_;
    bool loading_ = false;
    QString error_;
    QString coverUrl_;
};
