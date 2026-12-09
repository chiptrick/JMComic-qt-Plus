#include "historystore.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "app_paths.h"

namespace {
constexpr int kMaxRecords = 200;
}

HistoryStore &HistoryStore::I()
{
    static HistoryStore s;
    return s;
}

QString HistoryStore::path() const
{
    const QString dir = AppPaths::DataDir();
    if (dir.isEmpty())
        return {};
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("history.json"));
}

void HistoryStore::load()
{
    items_.clear();
    const QString p = path();
    if (p.isEmpty())
        return;
    QFile f(p);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        ReadRecord r;
        r.albumId = o.value(QStringLiteral("albumId")).toString();
        r.albumTitle = o.value(QStringLiteral("albumTitle")).toString();
        r.chapterId = o.value(QStringLiteral("chapterId")).toString();
        r.chapterName = o.value(QStringLiteral("chapterName")).toString();
        r.at = qint64(o.value(QStringLiteral("at")).toDouble());
        if (!r.chapterId.isEmpty())
            items_.append(r);
    }
}

void HistoryStore::save() const
{
    const QString p = path();
    if (p.isEmpty())
        return;
    QJsonArray arr;
    for (const ReadRecord &r : items_) {
        arr.append(QJsonObject{
            {QStringLiteral("albumId"), r.albumId},
            {QStringLiteral("albumTitle"), r.albumTitle},
            {QStringLiteral("chapterId"), r.chapterId},
            {QStringLiteral("chapterName"), r.chapterName},
            {QStringLiteral("at"), double(r.at)},
        });
    }
    // 先写临时文件再改名：避免写一半被杀导致历史文件损坏
    const QString tmp = p + QStringLiteral(".tmp");
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    f.close();
    QFile::remove(p);
    QFile::rename(tmp, p);
}

void HistoryStore::add(const ReadRecord &r)
{
    if (r.chapterId.isEmpty())
        return;
    // 同一章节只留最新一条，置顶
    for (int i = 0; i < items_.size(); ++i) {
        if (items_.at(i).chapterId == r.chapterId) {
            items_.removeAt(i);
            break;
        }
    }
    items_.prepend(r);
    while (items_.size() > kMaxRecords)
        items_.removeLast();
    save();
    emit changed();
}

void HistoryStore::clear()
{
    if (items_.isEmpty())
        return;
    items_.clear();
    save();
    emit changed();
}
