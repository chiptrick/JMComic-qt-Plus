#include "historystore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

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
    const QByteArray raw = f.readAll();
    f.close();
    if (raw.trimmed().isEmpty())
        return;   // 空文件 = 新装机，不是损坏
    QJsonParseError perr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &perr);
    if (perr.error != QJsonParseError::NoError || !doc.isArray()) {
        // 损坏文件不能静默当空数组：保留现场，下一次 add() 才不会把用户历史
        // 直接覆盖掉（D18）。
        const QString corrupt = p + QStringLiteral(".corrupt-")
            + QString::number(QDateTime::currentMSecsSinceEpoch());
        if (QFile::rename(p, corrupt))
            qWarning("history: 损坏文件已隔离 %s", qPrintable(corrupt));
        else
            qWarning("history: 损坏文件隔离失败（保留原文件）%s", qPrintable(p));
        return;
    }
    const QJsonArray arr = doc.array();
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
    // QSaveFile：写临时文件 + fsync + 原子改名，写一半被杀不会留下损坏的
    // history.json。
    QSaveFile f(p);
    if (!f.open(QIODevice::WriteOnly))
        return;
    const QByteArray body = QJsonDocument(arr).toJson(QJsonDocument::Compact);
    if (f.write(body) != body.size()) {
        f.cancelWriting();
        qWarning("history: 写入失败 %s", qPrintable(p));
        return;
    }
    if (!f.commit())
        qWarning("history: 提交失败 %s", qPrintable(p));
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
