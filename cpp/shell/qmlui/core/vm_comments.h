// 作品评论（QML 单例 Comments）。
//
// 已接入（接口真实存在，与 Python 版逐字对齐）：
//   * 列表   GET  /forum?mode=manhua&aid=<id>&page&lang      （JmApi::FetchComments）
//   * 全站   GET  /forum?mode=<all|manhua|chat>&page&lang     （JmApi::FetchForum，不带 aid）
//   * 发送   POST /comment  aid + comment                    （JmApi::SendComment）
//   * 回复   POST /comment  aid + comment + comment_id       （同上，replyTo 分支）
//
// 子评论独立页：服务端**没有**「按父评论拉子评论」的接口（Python 版
// sub_comment_view 也只是把父评论里已经带回来的 replys 列表渲染出来），
// 因此这里不造请求，而是从已加载的评论里按 id 取出父评论与它的回复。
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
#include <QVariantMap>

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

    // ---- 全站评论（/forum 不带 aid）----
    Q_PROPERTY(QVariantList forumComments READ forumComments NOTIFY forumChanged)
    Q_PROPERTY(QString forumMode READ forumMode NOTIFY forumStateChanged)
    Q_PROPERTY(int forumTotal READ forumTotal NOTIFY forumStateChanged)
    Q_PROPERTY(int forumPage READ forumPage NOTIFY forumStateChanged)
    Q_PROPERTY(bool forumLoading READ forumLoading NOTIFY forumStateChanged)
    Q_PROPERTY(bool forumLoadingMore READ forumLoadingMore NOTIFY forumStateChanged)
    Q_PROPERTY(bool forumHasMore READ forumHasMore NOTIFY forumStateChanged)
    Q_PROPERTY(QString forumError READ forumError NOTIFY forumStateChanged)

    // ---- 子评论独立页（父评论 + 它的回复）----
    Q_PROPERTY(QString subCommentId READ subCommentId NOTIFY subChanged)
    Q_PROPERTY(QVariantMap subParent READ subParent NOTIFY subChanged)
    Q_PROPERTY(QVariantList subReplies READ subReplies NOTIFY subChanged)
    Q_PROPERTY(QString subError READ subError NOTIFY subChanged)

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

    QVariantList forumComments() const { return forumComments_; }
    QString forumMode() const { return forumMode_; }
    int forumTotal() const { return forumTotal_; }
    int forumPage() const { return forumPage_; }
    bool forumLoading() const { return forumLoading_; }
    bool forumLoadingMore() const { return forumLoadingMore_; }
    bool forumHasMore() const { return forumHasMore_; }
    QString forumError() const { return forumError_; }

    QString subCommentId() const { return subCommentId_; }
    QVariantMap subParent() const { return subParent_; }
    QVariantList subReplies() const { return subReplies_; }
    QString subError() const { return subError_; }

    Q_INVOKABLE void load(const QString &albumId, int page = 1);
    // 滚到底时加载下一页（没有更多 / 正在加载时是空操作）
    Q_INVOKABLE void loadMore();
    // 顶层评论
    Q_INVOKABLE bool send(const QString &text);
    // 回复某条评论（commentId = 父评论 CID）
    Q_INVOKABLE bool sendReply(const QString &text, const QString &commentId);
    Q_INVOKABLE void setReplyTarget(const QString &commentId, const QString &user);
    Q_INVOKABLE void clearReplyTarget();

    // 全站评论：mode 取 all / manhua / chat（与 Python 的 readMode 列表一致）
    Q_INVOKABLE void loadForum(const QString &mode = QStringLiteral("all"), int page = 1);
    Q_INVOKABLE void loadMoreForum();

    // 子评论独立页：按父评论 id 从已加载的评论里取；找不到时 subError 非空
    Q_INVOKABLE bool loadSub(const QString &commentId);
    Q_INVOKABLE void clearSub();
    // 在子评论页里回复父评论：aid 取父评论自己的 albumId（全站评论里的父评论
    // 属于别的作品，不能用当前作品页的 albumId_）。
    Q_INVOKABLE bool sendSubReply(const QString &text);

signals:
    void changed();
    void stateChanged();
    void forumChanged();
    void forumStateChanged();
    void subChanged();
    void toast(QString text, QString tone);

private:
    CommentsVm();
    bool Send(const QString &text, const QString &replyTo, const QString &albumId);
    // 在已加载的作品评论 / 全站评论里按 id 定位父评论；找到返回 true
    bool ResolveSub();
    // 把一条评论的回复列表转成 QML 可用的 QVariantList
    static QVariantList ReplyList(const QVariantMap &parent);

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

    QVariantList forumComments_;
    QString forumMode_ = QStringLiteral("all");
    int forumTotal_ = 0;
    int forumPage_ = 0;
    bool forumLoading_ = false;
    bool forumLoadingMore_ = false;
    bool forumHasMore_ = false;
    QString forumError_;

    QString subCommentId_;
    QVariantMap subParent_;
    QVariantList subReplies_;
    QString subError_;
    // 子评论页的父评论来自全站评论（true）还是作品评论（false）
    bool subFromForum_ = false;
};
