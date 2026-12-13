#include "localfavoritestore.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "app_paths.h"

LocalFavoriteStore &LocalFavoriteStore::I()
{
    static LocalFavoriteStore s;
    return s;
}

QString LocalFavoriteStore::path() const
{
    const QString dir = AppPaths::DataDir();
    if (dir.isEmpty())
        return {};
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("local_favorites.json"));
}

bool LocalFavoriteStore::contains(const QString &id) const
{
    const QString key = id.trimmed();
    if (key.isEmpty())
        return false;
    for (const LocalFavoriteBook &b : books_) {
        if (b.id == key)
            return true;
    }
    return false;
}

QString LocalFavoriteStore::NextFolderId()
{
    // 单调递增、永不复用：计数器落盘，进程重启后也不会把已删的 id 再发出去。
    const QString id = QString::number(nextFolderId_);
    ++nextFolderId_;
    return id;
}

void LocalFavoriteStore::load()
{
    books_.clear();
    folders_.clear();
    nextFolderId_ = 1;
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
    if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
        // 损坏文件不能静默当空：保留现场，否则下次写入会直接覆盖掉用户的收藏。
        const QString corrupt = p + QStringLiteral(".corrupt-")
            + QString::number(QDateTime::currentMSecsSinceEpoch());
        if (QFile::rename(p, corrupt))
            qWarning("localfav: 损坏文件已隔离 %s", qPrintable(corrupt));
        return;
    }
    const QJsonObject o = doc.object();
    // 计数器：缺字段（老版本文件）时按「现存最大 id + 1」兜底，保证不与现有 id 冲突
    nextFolderId_ = qint64(o.value(QStringLiteral("nextFolderId")).toDouble(1));
    if (nextFolderId_ < 1)
        nextFolderId_ = 1;
    for (const QJsonValue &v : o.value(QStringLiteral("folders")).toArray()) {
        const QJsonObject fo = v.toObject();
        LocalFavoriteFolder folder;
        folder.id = fo.value(QStringLiteral("id")).toString();
        folder.name = fo.value(QStringLiteral("name")).toString();
        if (!folder.id.isEmpty() && !folder.name.isEmpty()) {
            folders_.append(folder);
            bool ok = false;
            const qint64 v2 = folder.id.toLongLong(&ok);
            if (ok && v2 >= nextFolderId_)
                nextFolderId_ = v2 + 1;
        }
    }
    for (const QJsonValue &v : o.value(QStringLiteral("books")).toArray()) {
        const QJsonObject bo = v.toObject();
        LocalFavoriteBook b;
        b.id = bo.value(QStringLiteral("id")).toString();
        b.title = bo.value(QStringLiteral("title")).toString();
        b.author = bo.value(QStringLiteral("author")).toString();
        b.coverUrl = bo.value(QStringLiteral("coverUrl")).toString();
        b.dir = bo.value(QStringLiteral("dir")).toString();
        b.folderId = bo.value(QStringLiteral("folderId")).toString();
        b.at = qint64(bo.value(QStringLiteral("at")).toDouble());
        if (!b.id.isEmpty())
            books_.append(b);
    }
}

void LocalFavoriteStore::save() const
{
    const QString p = path();
    if (p.isEmpty())
        return;
    QJsonArray folderArr;
    for (const LocalFavoriteFolder &f : folders_) {
        folderArr.append(QJsonObject{
            {QStringLiteral("id"), f.id},
            {QStringLiteral("name"), f.name},
        });
    }
    QJsonArray bookArr;
    for (const LocalFavoriteBook &b : books_) {
        bookArr.append(QJsonObject{
            {QStringLiteral("id"), b.id},
            {QStringLiteral("title"), b.title},
            {QStringLiteral("author"), b.author},
            {QStringLiteral("coverUrl"), b.coverUrl},
            {QStringLiteral("dir"), b.dir},
            {QStringLiteral("folderId"), b.folderId},
            {QStringLiteral("at"), double(b.at)},
        });
    }
    QJsonObject root{
        {QStringLiteral("folders"), folderArr},
        {QStringLiteral("books"), bookArr},
        {QStringLiteral("nextFolderId"), double(nextFolderId_)},
    };
    QSaveFile f(p);
    if (!f.open(QIODevice::WriteOnly))
        return;
    const QByteArray body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (f.write(body) != body.size()) {
        f.cancelWriting();
        qWarning("localfav: 写入失败 %s", qPrintable(p));
        return;
    }
    if (!f.commit())
        qWarning("localfav: 提交失败 %s", qPrintable(p));
}

void LocalFavoriteStore::addBook(const LocalFavoriteBook &book)
{
    // 纯空白 id 必须按「没有 id」处理：否则会写进一条永远匹配不上的幽灵记录
    // （contains/removeBook 都按 trim 后的值找，它却带着空格存着）。
    const QString id = book.id.trimmed();
    if (id.isEmpty())
        return;
    for (int i = 0; i < books_.size(); ++i) {
        if (books_.at(i).id != id)
            continue;
        // 已收藏：更新信息（标题/目录可能变了），保留原归属与加入时间
        LocalFavoriteBook merged = book;
        merged.id = id;
        if (merged.folderId.isEmpty())
            merged.folderId = books_.at(i).folderId;
        if (merged.at == 0)
            merged.at = books_.at(i).at;
        if (merged.dir.isEmpty())
            merged.dir = books_.at(i).dir;
        if (merged.coverUrl.isEmpty())
            merged.coverUrl = books_.at(i).coverUrl;
        if (merged.title.isEmpty())
            merged.title = books_.at(i).title;
        if (merged.author.isEmpty())
            merged.author = books_.at(i).author;
        books_[i] = merged;
        save();
        emit changed();
        return;
    }
    LocalFavoriteBook b = book;
    b.id = id;
    if (b.at == 0)
        b.at = QDateTime::currentSecsSinceEpoch();
    books_.prepend(b);
    save();
    emit changed();
}

bool LocalFavoriteStore::removeBook(const QString &id)
{
    const QString key = id.trimmed();
    if (key.isEmpty())
        return false;
    for (int i = 0; i < books_.size(); ++i) {
        if (books_.at(i).id != key)
            continue;
        books_.removeAt(i);
        save();
        emit changed();
        return true;
    }
    return false;
}

bool LocalFavoriteStore::createFolder(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty())
        return false;
    for (const LocalFavoriteFolder &f : folders_) {
        if (f.name == n)
            return false;   // 重名：不允许建两个同名收藏夹
    }
    LocalFavoriteFolder f;
    f.id = NextFolderId();
    f.name = n;
    folders_.append(f);
    save();
    emit changed();
    return true;
}

bool LocalFavoriteStore::deleteFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    if (fid.isEmpty())
        return false;
    int idx = -1;
    for (int i = 0; i < folders_.size(); ++i) {
        if (folders_.at(i).id == fid) {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return false;
    folders_.removeAt(idx);
    // 里面的书归回未归类，不能跟着收藏夹一起丢
    for (LocalFavoriteBook &b : books_) {
        if (b.folderId == fid)
            b.folderId.clear();
    }
    save();
    emit changed();
    return true;
}

bool LocalFavoriteStore::moveBook(const QString &id, const QString &folderId)
{
    const QString key = id.trimmed();
    if (key.isEmpty())
        return false;
    for (LocalFavoriteBook &b : books_) {
        if (b.id != key)
            continue;
        b.folderId = folderId.trimmed();
        save();
        emit changed();
        return true;
    }
    return false;
}
