// 卡片上的动作（QML 单例 ComicActions）。
//
// 旧层的卡片长按「加入收藏 / 下载」是假动作：只 emit 一个字符串弹 Toast，
// 不发任何请求（comic_view.cpp:619 → 接收端只 Toast）。这里必须是真的：
// 收藏走 JmApi::FavoriteAdd，结果按服务端响应提示，并带防连点。
#pragma once

#include <QObject>
#include <QSet>
#include <QString>

class ComicActions : public QObject
{
    Q_OBJECT
public:
    static ComicActions &I();

    // folderId 非空且不等于 "0"：收藏成功后移入指定收藏夹
    Q_INVOKABLE void addFavorite(const QString &albumId,
                                 const QString &folderId = QString());
    // 最小观测：真正调用 JmApi::FavoriteAdd 的次数（防连点断言用，只读）。
    Q_INVOKABLE int addRequestCountForTest() const { return addRequests_; }
    Q_INVOKABLE void resetRequestCountForTest() { addRequests_ = 0; }

signals:
    void toast(QString text, QString tone);
    void loginRequired();

private:
    ComicActions();
    QSet<QString> pending_;
    int addRequests_ = 0;
};
