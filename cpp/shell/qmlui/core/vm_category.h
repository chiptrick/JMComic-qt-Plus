// 分类与排行（QML 单例 Category）：每周必看（/serialization）+ 题材入口。
#pragma once

#include <QObject>

class ComicListModel;

class CategoryVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ComicListModel *weekly READ weekly CONSTANT)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int day READ day NOTIFY stateChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)

public:
    static CategoryVm &I();

    ComicListModel *weekly() const { return weekly_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    int day() const { return day_; }
    int total() const { return total_; }

    // day: 0 = 全部，1..7 = 周一..周日
    Q_INVOKABLE void loadWeekly(int day);
    Q_INVOKABLE void setCoverWidth(int w);

signals:
    void stateChanged();

private:
    CategoryVm();

    ComicListModel *weekly_ = nullptr;
    bool loading_ = false;
    QString error_;
    int day_ = 0;
    int total_ = 0;
};
