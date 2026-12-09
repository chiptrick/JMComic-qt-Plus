// 本地阅读记录：真实落盘，旧层的「清空历史」只清控件不删数据（缺陷）。
#pragma once

#include <QObject>
#include <QString>
#include <QVector>

struct ReadRecord {
    QString albumId;
    QString albumTitle;
    QString chapterId;
    QString chapterName;
    qint64 at = 0;   // 秒
};

class HistoryStore : public QObject
{
    Q_OBJECT
public:
    static HistoryStore &I();

    QVector<ReadRecord> items() const { return items_; }
    void add(const ReadRecord &r);
    void clear();
    void load();
    void save() const;

signals:
    void changed();

private:
    HistoryStore() { load(); }
    QString path() const;

    QVector<ReadRecord> items_;
};
