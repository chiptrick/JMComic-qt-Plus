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
    // ---- 扩展信息（/album 的 likes / total_views / comment_total / price / purchased）----
    Q_PROPERTY(int likes READ likes NOTIFY changed)
    Q_PROPERTY(int views READ views NOTIFY changed)
    Q_PROPERTY(int commentTotal READ commentTotal NOTIFY changed)
    Q_PROPERTY(int price READ price NOTIFY changed)
    Q_PROPERTY(bool purchased READ purchased NOTIFY changed)
    // 上游 2.7.15：album.liked / series_id（点赞态、所属本子 ID）
    Q_PROPERTY(bool liked READ liked NOTIFY changed)
    Q_PROPERTY(QString seriesId READ seriesId NOTIFY changed)
    Q_PROPERTY(QStringList works READ works NOTIFY changed)
    Q_PROPERTY(QStringList actors READ actors NOTIFY changed)
    // ---- 屏蔽词命中：详情页默认盖一层「已屏蔽」，点「仍然查看」才放行 ----
    Q_PROPERTY(bool hidden READ hidden NOTIFY changed)
    Q_PROPERTY(bool revealed READ revealed NOTIFY changed)
    Q_PROPERTY(bool buying READ buying NOTIFY stateChanged)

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
    int likes() const { return likes_; }
    int views() const { return views_; }
    int commentTotal() const { return commentTotal_; }
    int price() const { return price_; }
    bool purchased() const { return purchased_; }
    bool liked() const { return liked_; }
    QString seriesId() const { return seriesId_; }
    QStringList works() const { return works_; }
    QStringList actors() const { return actors_; }
    bool hidden() const { return hidden_; }
    bool revealed() const { return revealed_; }
    bool buying() const { return buying_; }

    Q_INVOKABLE void open(const QString &albumId);
    // 测试支撑：与 open() 同一套状态清理/加载态，但不发 FetchAlbum 网络请求；
    // 离线夹具用例用它避免死端口请求的迟到失败覆盖夹具写回（桌面/Android 时序一致）。
    Q_INVOKABLE void openForFixtureTest(const QString &albumId);
    // 测试支撑：为 true 时丢弃非测试注入的 AlbumReady（真实网络响应），用于
    // 「真实 open 进入加载态后再注入夹具」类用例消除平台时序差异。
    Q_INVOKABLE void suppressNetworkAlbumReadyForTest(bool on) { suppressNetwork_ = on; }
    void BeginTestAlbumReady() { inTestDelivery_ = true; }
    void EndTestAlbumReady() { inTestDelivery_ = false; }
    // 最小观测：open() 真正调用 JmApi::FetchAlbum 的次数（重试入口断言用，只读）。
    Q_INVOKABLE int openRequestCountForTest() const { return openRequests_; }
    Q_INVOKABLE void resetOpenRequestCountForTest() { openRequests_ = 0; }
    // 测试支撑：不经网络注入一条迟到/当前响应（走真实 HandleAlbumReady）。
    Q_INVOKABLE void simulateAlbumReadyForTest(const QString &albumId, const QString &title);
    // 测试支撑：经 HandleAlbumReady 的失败分支注入错误（D-09 详情失败态回归用）。
    Q_INVOKABLE void simulateAlbumFailedForTest(const QString &albumId, const QString &err);
    // 测试支撑：不触发任何网络请求，直接注入一条带 N 话的作品（多章节布局 /
    // 滚轮用例用）。open() 会发请求，离线时失败的响应会把注入的数据盖掉。
    // namePattern 为空 = 接口常见的「name 为空串」形态；含 %1 时按序号替换。
    Q_INVOKABLE void simulateAlbumChaptersForTest(const QString &albumId, const QString &title,
                                                 int chapterCount,
                                                 const QString &namePattern = QString());
    // 说明：扩展字段（likes / views / commentTotal / price / purchased）不再提供
    // setter 测试缝——回归用 JSON 夹具经 JmApi::ParseAlbumPayload + AlbumReady 信号
    // 走真实 HandleAlbumReady 链路（见 Regression::deliverAlbumPayloadForTest）。
    // 下载：一次可给多章（详情页「下载全部 / 最新 N 话 / 自选」）
    Q_INVOKABLE void download(const QVariantList &chapters);
    Q_INVOKABLE void downloadAll();
    Q_INVOKABLE void downloadLatest(int count);
    // 屏蔽词命中后用户选择「仍然查看」
    Q_INVOKABLE void reveal();
    // 用 Jcoin 购买本作品（POST /coin_buy_comics）
    Q_INVOKABLE void buy();
    // 最小观测：真正调用 JmApi::BuyAlbum 的次数（购买防连点断言用，只读）。
    Q_INVOKABLE int buyRequestCountForTest() const { return buyRequests_; }
    Q_INVOKABLE void resetBuyRequestCountForTest() { buyRequests_ = 0; }
    // 清理本作品全部章节的页缓存，返回删除的文件数
    Q_INVOKABLE int clearCache();

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    DetailVm();
    void Wire();
    void ResetForOpen(const QString &albumId);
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
    int likes_ = 0;
    int views_ = 0;
    int commentTotal_ = 0;
    int price_ = 0;
    bool purchased_ = false;
    bool liked_ = false;
    QString seriesId_;
    QStringList works_;
    QStringList actors_;
    bool hidden_ = false;
    bool revealed_ = false;
    bool buying_ = false;
    int buyRequests_ = 0;
    int openRequests_ = 0;
    bool suppressNetwork_ = false;
    bool inTestDelivery_ = false;
};
