// 作品评论（QML 单例 Comments）。
//
// 已接入（接口真实存在，与 Python 版逐字对齐）：
//   * 列表   GET  /forum?mode=manhua&aid=<id>&page&lang      （JmApi::FetchComments）
//   * 发送   POST /comment  aid + comment                    （JmApi::SendComment）
//   * 回复   POST /comment  aid + comment + comment_id       （同上，replyTo 分支）
//
// 明确未接入（Python 版 src/server/req.py 里**没有**对应请求，不是漏做）：
//   * 评论点赞 —— req.py 只有 GetCommentReq2 / GetMyCommentReq2 / SendCommentReq2，
//     没有任何 like/praise 接口；旧 widget 的 starButton 只是本地图标切换。
//   * 删除自己的评论 —— 同样没有接口（component/widget/comment_item_widget.py 的
//     KillComment 只是把 id 抛给一个从未被赋值的 KillBack 回调）。
// 因此界面上不出现这两个入口：一个点了没反应的按钮比没有按钮更糟。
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
    Q_PROPERTY(int page READ page NOTIFY stateChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)
    // 回复目标：replyToId 为空 = 直接评论作品；非空 = 回复那条评论
    Q_PROPERTY(QString replyToId READ replyToId NOTIFY stateChanged)
    Q_PROPERTY(QString replyToUser READ replyToUser NOTIFY stateChanged)

public:
    static CommentsVm &I();

    QVariantList comments() const { return comments_; }
    QString albumId() const { return albumId_; }
    bool loading() const { return loading_; }
    bool sending() const { return sending_; }
    QString error() const { return error_; }
    int total() const { return total_; }
    int page() const { return page_; }
    bool loadingMore() const { return loadingMore_; }
    bool hasMore() const { return hasMore_; }
    QString replyToId() const { return replyToId_; }
    QString replyToUser() const { return replyToUser_; }

    Q_INVOKABLE void load(const QString &albumId, int page = 1);
    // 滚到底时加载下一页（没有更多 / 正在加载时是空操作）
    Q_INVOKABLE void loadMore();
    // 顶层评论
    Q_INVOKABLE bool send(const QString &text);
    // 回复某条评论（commentId = 父评论 CID）
    Q_INVOKABLE bool sendReply(const QString &text, const QString &commentId);
    Q_INVOKABLE void setReplyTarget(const QString &commentId, const QString &user);
    Q_INVOKABLE void clearReplyTarget();

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    CommentsVm();
    bool Send(const QString &text, const QString &replyTo);

    QVariantList comments_;
    QString albumId_;
    bool loading_ = false;
    bool sending_ = false;
    QString error_;
    int total_ = 0;
    int page_ = 0;
    bool loadingMore_ = false;
    bool hasMore_ = false;
    QString replyToId_;
    QString replyToUser_;
};
