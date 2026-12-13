// 我的评论（QML 单例 MyComments）：本人发过的评论。
//
// 接口：GET /forum?mode=undefined&uid=<uid>&page=N&lang=cn（JmApi::FetchMyComments，
// 与 Python GetMyCommentReq2 对齐）。之前内核已有但全仓零调用，界面补上。
//
// 与作品评论页（CommentsVm）的区别：这里的条目带 albumId / albumName，
// 点击可以回到对应作品；作品评论页没有这两个字段（它就在那部作品里）。
#pragma once

#include <QObject>
#include <QVariantList>

#include "jm_api.h"

class MyCommentsVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList comments READ comments NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)
    Q_PROPERTY(int page READ page NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)

public:
    static MyCommentsVm &I();

    QVariantList comments() const { return comments_; }
    bool loading() const { return loading_; }
    bool loadingMore() const { return loadingMore_; }
    QString error() const { return error_; }
    int total() const { return total_; }
    int page() const { return page_; }
    bool hasMore() const { return hasMore_; }

    Q_INVOKABLE void load();
    Q_INVOKABLE void loadMore();

signals:
    void changed();
    void stateChanged();

private:
    MyCommentsVm();
    void Handle(bool ok, const QVector<JmComment> &items, int total, int page,
                const QString &err);
    void Fetch(int page);

    QVariantList comments_;
    bool loading_ = false;
    bool loadingMore_ = false;
    QString error_;
    int total_ = 0;
    int page_ = 0;
    bool hasMore_ = false;
    // 迟到响应丢弃：快速重进页面时只有最后一次请求有效
    int generation_ = 0;
};
