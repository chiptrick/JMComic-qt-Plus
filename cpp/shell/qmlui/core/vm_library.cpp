#include "vm_library.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

#include <QtCore/private/qzipreader_p.h>

#include "appcontext.h"
#include "comicmodel.h"
#include "download_manager.h"
#include "historystore.h"
#include "jm_api.h"
#include "localfavoritestore.h"
#include "models.h"

namespace {

bool IsImageFile(const QString &name)
{
    static const QStringList kExts = {QStringLiteral("jpg"), QStringLiteral("jpeg"),
                                      QStringLiteral("png"), QStringLiteral("webp"),
                                      QStringLiteral("bmp"), QStringLiteral("gif")};
    return kExts.contains(QFileInfo(name).suffix().toLower());
}

// 目录里是否直接放着图片（没有子目录时用它决定要不要包一层章节目录）
bool HasImages(const QDir &dir)
{
    const QStringList files = dir.entryList(QDir::Files, QDir::Name);
    for (const QString &f : files) {
        if (IsImageFile(f))
            return true;
    }
    return false;
}

bool HasSubDirs(const QDir &dir)
{
    return !dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name).isEmpty();
}

// 递归复制目录内容；失败返回 false（调用方据此整体报失败，不留半个作品）
bool CopyTree(const QString &src, const QString &dst)
{
    QDir srcDir(src);
    if (!srcDir.exists())
        return false;
    if (!QDir().mkpath(dst))
        return false;
    const QStringList files = srcDir.entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &f : files) {
        if (!QFile::copy(srcDir.filePath(f), QDir(dst).filePath(f)))
            return false;
    }
    const QStringList dirs = srcDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &d : dirs) {
        if (!CopyTree(srcDir.filePath(d), QDir(dst).filePath(d)))
            return false;
    }
    return true;
}

// zip 条目路径必须落在目标目录内：拒绝绝对路径与 ".." 段（zip slip）
bool SafeRelPath(const QString &entry, QString *out)
{
    QString p = entry;
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    while (p.startsWith(QLatin1Char('/')))
        p.remove(0, 1);
    const QStringList parts = p.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QStringList safe;
    for (const QString &part : parts) {
        if (part == QLatin1String(".") )
            continue;
        if (part == QLatin1String(".."))
            return false;
        safe << part;
    }
    if (safe.isEmpty())
        return false;
    *out = safe.join(QLatin1Char('/'));
    return true;
}

// 读取一个条目的字节。QZipReader::fileData 按「条目名」查表，而它内部存的键与
// fileInfoList() 给的 filePath 在非 ASCII 名字上并不一致（实测中文条目名直接
// fileData(filePath) 返回空，按本机 8 位编码回转一次才能命中）。这里依次尝试
// 几种等价写法，取第一个真的读出内容的结果；全都读不出来时返回空，由调用方按
// 「读取失败」处理，绝不静默写出 0 字节的假页。
QByteArray EntryData(QZipReader &reader, const QZipReader::FileInfo &info)
{
    const QByteArray utf8 = info.filePath.toUtf8();
    const QStringList candidates = {
        info.filePath,
        QString::fromLocal8Bit(utf8),
        QString::fromLatin1(utf8),
    };
    for (const QString &name : candidates) {
        const QByteArray data = reader.fileData(name);
        if (!data.isEmpty() || info.size <= 0)
            return data;
    }
    return QByteArray();
}

}  // namespace

LibraryVm &LibraryVm::I()
{
    static LibraryVm vm;
    return vm;
}

LibraryVm::LibraryVm()
{
    favorites_ = new ComicListModel(this);
    watchList_ = new ComicListModel(this);
    Wire();
    RefreshHistory();
    RefreshLocalFavorites();
    connect(&LocalFavoriteStore::I(), &LocalFavoriteStore::changed, this,
            &LibraryVm::RefreshLocalFavorites);
}

void LibraryVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::FavoriteFolderListReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, const QString &fid,
                   const QVector<JmFavoriteFolder> &folders, const QString &err) {
                // folder_list 是账号级的：任何一次 /favorite 响应都能刷新收藏夹列表
                // （登录后预热、收藏成功后校准都会顺带发一次 /favorite）。
                if (ok) {
                    QVariantList list;
                    for (const JmFavoriteFolder &f : folders) {
                        list.append(QVariantMap{
                            {QStringLiteral("id"), f.id},
                            {QStringLiteral("name"), f.name},
                        });
                    }
                    folders_ = list;
                    emit foldersChanged();
                }
                // 迟到响应：不是当前收藏夹的列表直接丢（快速切收藏夹会连发两次）
                if (fid != folderId_)
                    return;
                loading_ = false;
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                favoritesTotal_ = total;
                QVector<Comic> list;
                for (const JmComicItem &it : items)
                    list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                favorites_->setComics(list);
                emit stateChanged();
            });

    connect(api, &JmApi::FavoriteFolderOpReady, this,
            [this](bool ok, const QString &msg, const QString &err) {
                folderBusy_ = false;
                const QString op = pendingOp_;
                pendingOp_.clear();
                emit stateChanged();
                if (!ok) {
                    emit toast(err.isEmpty() ? QStringLiteral("操作失败") : err,
                               QStringLiteral("danger"));
                    return;
                }
                QString text = msg;
                if (text.isEmpty()) {
                    if (op == QLatin1String("add"))
                        text = QStringLiteral("收藏夹已创建");
                    else if (op == QLatin1String("del"))
                        text = QStringLiteral("收藏夹已删除");
                    else if (op == QLatin1String("edit"))
                        text = QStringLiteral("收藏夹已重命名");
                    else
                        text = QStringLiteral("已移动");
                }
                emit toast(text, QStringLiteral("success"));
                // 收藏夹结构/归属变了：重拉当前收藏夹（folder_list 一并刷新）
                ReloadCurrentFolder();
            });

    connect(api, &JmApi::WatchListReady, this,
            [this](bool ok, const QVector<JmComicItem> &items, int total, int page,
                   const QString &err) {
                watchLoading_ = false;
                if (!ok) {
                    watchError_ = err;
                    emit stateChanged();
                    return;
                }
                watchError_.clear();
                watchTotal_ = total;
                watchPage_ = qMax(1, page);
                QVector<Comic> list;
                for (const JmComicItem &it : items)
                    list.append(ComicFromItem(it, AppContext::I().api()->ImageDomain()));
                if (page <= 1)
                    watchList_->setComics(list);
                else
                    watchList_->appendComics(list);
                // 本页一条都没回来时必须判定为到底，否则会对着空页无限翻页
                watchHasMore_ =
                    !items.isEmpty() && (total > 0 ? (watchList_->rowCount() < total) : true);
                emit stateChanged();
            });

    connect(&HistoryStore::I(), &HistoryStore::changed, this, &LibraryVm::RefreshHistory);
}

void LibraryVm::RefreshHistory()
{
    history_.clear();
    const QVector<ReadRecord> items = HistoryStore::I().items();
    for (const ReadRecord &r : items) {
        history_.append(QVariantMap{
            {QStringLiteral("albumId"), r.albumId},
            {QStringLiteral("albumTitle"), r.albumTitle},
            {QStringLiteral("chapterId"), r.chapterId},
            {QStringLiteral("chapterName"), r.chapterName},
            {QStringLiteral("at"), r.at},
        });
    }
    emit historyChanged();
}

void LibraryVm::loadFavorites()
{
    if (!UserSession::User().loggedIn) {
        favorites_->clear();
        favoritesTotal_ = 0;
        // 退出登录后不能再留着上一个账号的收藏夹名（否则点上去必然 401）
        if (!folders_.isEmpty()) {
            folders_.clear();
            emit foldersChanged();
        }
        folderId_ = QStringLiteral("0");
        emit stateChanged();
        return;
    }
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

void LibraryVm::ReloadCurrentFolder()
{
    if (!UserSession::User().loggedIn)
        return;
    loading_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

void LibraryVm::selectFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    const QString next = fid.isEmpty() ? QStringLiteral("0") : fid;
    if (next == folderId_ && loading_)
        return;
    folderId_ = next;
    loading_ = true;
    error_.clear();
    // 换收藏夹必须先清空：否则会短暂显示上一个收藏夹的作品，
    // 用户会以为"移动成功了"其实只是列表还没回来。
    favorites_->clear();
    emit stateChanged();
    if (!UserSession::User().loggedIn) {
        loading_ = false;
        emit stateChanged();
        return;
    }
    AppContext::I().api()->FavoriteFolder(1, folderId_);
}

bool LibraryVm::BeginFolderOp(const QString &op)
{
    if (!UserSession::User().loggedIn) {
        emit toast(QStringLiteral("请先登录"), QStringLiteral("danger"));
        return false;
    }
    // 防连点：一次只允许一个收藏夹写操作在飞
    if (folderBusy_) {
        emit toast(QStringLiteral("上一个操作还没完成"), QStringLiteral("danger"));
        return false;
    }
    folderBusy_ = true;
    pendingOp_ = op;
    ++folderOpRequests_;
    emit stateChanged();
    return true;
}

bool LibraryVm::createFolder(const QString &name)
{
    const QString n = name.trimmed();
    if (n.isEmpty()) {
        emit toast(QStringLiteral("收藏夹名称不能为空"), QStringLiteral("danger"));
        return false;
    }
    if (!BeginFolderOp(QStringLiteral("add")))
        return false;
    AppContext::I().api()->FavoriteFolderAdd(n);
    return true;
}

bool LibraryVm::deleteFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    if (fid.isEmpty()) {
        emit toast(QStringLiteral("缺少收藏夹"), QStringLiteral("danger"));
        return false;
    }
    if (!BeginFolderOp(QStringLiteral("del")))
        return false;
    // 删掉的是当前正在看的收藏夹：结果回来后要落回「全部」，
    // 否则会一直对着一个已经不存在的 folder_id 发请求。
    if (fid == folderId_)
        folderId_ = QStringLiteral("0");
    AppContext::I().api()->FavoriteFolderDelete(fid);
    return true;
}

bool LibraryVm::renameFolder(const QString &folderId, const QString &name)
{
    const QString fid = folderId.trimmed();
    const QString n = name.trimmed();
    if (fid.isEmpty()) {
        emit toast(QStringLiteral("缺少收藏夹"), QStringLiteral("danger"));
        return false;
    }
    if (n.isEmpty()) {
        emit toast(QStringLiteral("收藏夹名称不能为空"), QStringLiteral("danger"));
        return false;
    }
    if (!BeginFolderOp(QStringLiteral("edit")))
        return false;
    AppContext::I().api()->FavoriteFolderRename(fid, n);
    return true;
}

bool LibraryVm::moveToFolder(const QString &albumId, const QString &folderId)
{
    const QString aid = albumId.trimmed();
    if (aid.isEmpty())
        return false;
    if (!BeginFolderOp(QStringLiteral("move")))
        return false;
    AppContext::I().api()->FavoriteFolderMove(aid, folderId.trimmed());
    return true;
}

void LibraryVm::loadWatchList()
{
    if (!UserSession::User().loggedIn) {
        watchList_->clear();
        watchTotal_ = 0;
        watchPage_ = 0;
        watchHasMore_ = false;
        watchLoading_ = false;
        watchError_.clear();
        emit stateChanged();
        return;
    }
    watchLoading_ = true;
    watchError_.clear();
    watchList_->clear();
    watchPage_ = 0;
    watchTotal_ = 0;
    watchHasMore_ = false;
    emit stateChanged();
    AppContext::I().api()->FetchWatchList(1);
}

void LibraryVm::loadMoreWatchList()
{
    if (!UserSession::User().loggedIn || watchLoading_ || !watchHasMore_)
        return;
    watchLoading_ = true;
    emit stateChanged();
    AppContext::I().api()->FetchWatchList(watchPage_ + 1);
}

void LibraryVm::reloadLocal()
{
    local_.clear();
    const QString root = DownloadManager::Root();
    QDir dir(root);
    if (dir.exists()) {
        const QStringList albums = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &album : albums) {
            QDir sub(dir.filePath(album));
            const QStringList chapters =
                sub.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            if (chapters.isEmpty())
                continue;
            local_.append(QVariantMap{
                {QStringLiteral("title"), album},
                {QStringLiteral("dir"), sub.absolutePath()},
                {QStringLiteral("chapters"), chapters},
            });
        }
    }
    emit localChanged();
}

void LibraryVm::clearHistory()
{
    // 真正删除落盘数据（旧层只清控件）
    HistoryStore::I().clear();
}

// ============================================================ 本地收藏

void LibraryVm::RefreshLocalFavorites()
{
    QVariantList folders;
    for (const LocalFavoriteFolder &f : LocalFavoriteStore::I().folders()) {
        folders.append(QVariantMap{
            {QStringLiteral("id"), f.id},
            {QStringLiteral("name"), f.name},
        });
    }
    localFolders_ = folders;

    // 当前收藏夹被删掉后落回「全部」，否则会一直对着一个不存在的收藏夹筛
    if (!localFolderId_.isEmpty()) {
        bool exists = false;
        for (const LocalFavoriteFolder &f : LocalFavoriteStore::I().folders()) {
            if (f.id == localFolderId_) {
                exists = true;
                break;
            }
        }
        if (!exists)
            localFolderId_.clear();
    }

    QVariantList books;
    for (const LocalFavoriteBook &b : LocalFavoriteStore::I().books()) {
        if (!localFolderId_.isEmpty() && b.folderId != localFolderId_)
            continue;
        books.append(QVariantMap{
            {QStringLiteral("id"), b.id},
            {QStringLiteral("title"), b.title},
            {QStringLiteral("author"), b.author},
            {QStringLiteral("coverUrl"), b.coverUrl},
            {QStringLiteral("dir"), b.dir},
            {QStringLiteral("folderId"), b.folderId},
            {QStringLiteral("at"), b.at},
        });
    }
    localFavorites_ = books;
    emit localFavoritesChanged();
    emit stateChanged();
}

bool LibraryVm::addLocalFavorite(const QString &id, const QString &title, const QString &author,
                                 const QString &coverUrl, const QString &dir,
                                 const QString &folderId)
{
    if (id.trimmed().isEmpty()) {
        emit toast(QStringLiteral("缺少作品 ID"), QStringLiteral("danger"));
        return false;
    }
    LocalFavoriteBook b;
    b.id = id.trimmed();
    b.title = title.trimmed();
    b.author = author.trimmed();
    b.coverUrl = coverUrl.trimmed();
    b.dir = dir.trimmed();
    b.folderId = folderId.trimmed();
    LocalFavoriteStore::I().addBook(b);
    emit toast(QStringLiteral("已加入本地收藏"), QStringLiteral("success"));
    return true;
}

bool LibraryVm::removeLocalFavorite(const QString &id)
{
    if (!LocalFavoriteStore::I().removeBook(id.trimmed())) {
        emit toast(QStringLiteral("这本不在本地收藏里"), QStringLiteral("danger"));
        return false;
    }
    emit toast(QStringLiteral("已移出本地收藏"), QStringLiteral("text"));
    return true;
}

bool LibraryVm::createLocalFolder(const QString &name)
{
    if (!LocalFavoriteStore::I().createFolder(name)) {
        emit toast(QStringLiteral("收藏夹名称不能为空或重名"), QStringLiteral("danger"));
        return false;
    }
    emit toast(QStringLiteral("收藏夹已创建"), QStringLiteral("success"));
    return true;
}

bool LibraryVm::deleteLocalFolder(const QString &folderId)
{
    if (!LocalFavoriteStore::I().deleteFolder(folderId.trimmed())) {
        emit toast(QStringLiteral("缺少收藏夹"), QStringLiteral("danger"));
        return false;
    }
    emit toast(QStringLiteral("收藏夹已删除，其中的作品回到「全部」"), QStringLiteral("text"));
    return true;
}

bool LibraryVm::moveLocalFavorite(const QString &id, const QString &folderId)
{
    if (!LocalFavoriteStore::I().moveBook(id.trimmed(), folderId.trimmed())) {
        emit toast(QStringLiteral("这本不在本地收藏里"), QStringLiteral("danger"));
        return false;
    }
    emit toast(QStringLiteral("已移动"), QStringLiteral("success"));
    return true;
}

void LibraryVm::selectLocalFolder(const QString &folderId)
{
    const QString fid = folderId.trimmed();
    if (fid == localFolderId_)
        return;
    localFolderId_ = fid;
    RefreshLocalFavorites();
}

int LibraryVm::moveLocalFavorites(const QStringList &ids, const QString &folderId)
{
    const QString fid = folderId.trimmed();
    int moved = 0;
    for (const QString &id : ids) {
        if (LocalFavoriteStore::I().moveBook(id.trimmed(), fid))
            ++moved;
    }
    if (moved == 0) {
        emit toast(QStringLiteral("没有可移动的收藏"), QStringLiteral("danger"));
        return 0;
    }
    emit toast(QStringLiteral("已移动 %1 本").arg(moved), QStringLiteral("success"));
    return moved;
}

int LibraryVm::removeLocalFavorites(const QStringList &ids)
{
    int removed = 0;
    for (const QString &id : ids) {
        if (LocalFavoriteStore::I().removeBook(id.trimmed()))
            ++removed;
    }
    if (removed == 0) {
        emit toast(QStringLiteral("没有可移除的收藏"), QStringLiteral("danger"));
        return 0;
    }
    emit toast(QStringLiteral("已移出 %1 本").arg(removed), QStringLiteral("text"));
    return removed;
}

// ============================================================ 导入

QString LibraryVm::urlToPath(const QString &url) const
{
    const QUrl u(url);
    return u.isLocalFile() ? u.toLocalFile() : url;
}

bool LibraryVm::importDir(const QString &srcDir)
{
    const QString src = srcDir.trimmed();
    const QDir dir(src);
    if (src.isEmpty() || !dir.exists()) {
        emit toast(QStringLiteral("目录不存在"), QStringLiteral("danger"));
        return false;
    }
    const QString name = dir.dirName();
    if (name.isEmpty()) {
        emit toast(QStringLiteral("无法识别目录名"), QStringLiteral("danger"));
        return false;
    }
    const QString root = DownloadManager::Root();
    const QString dest = QDir(root).filePath(name);
    if (QFileInfo::exists(dest)) {
        // 不覆盖：用户已有的作品目录里可能有下载到一半的章节
        emit toast(QStringLiteral("已存在同名作品「%1」").arg(name), QStringLiteral("danger"));
        return false;
    }
    // 本地库按「作品/章节」两级扫描：源目录只有图片时包一层同名章节目录，
    // 否则导入后这部作品在「本地」页签里根本不会出现。
    const bool wrap = !HasSubDirs(dir) && HasImages(dir);
    const QString target = wrap ? QDir(dest).filePath(name) : dest;
    if (!CopyTree(src, target)) {
        emit toast(QStringLiteral("导入失败：无法复制到下载目录"), QStringLiteral("danger"));
        return false;
    }
    reloadLocal();
    emit toast(QStringLiteral("已导入「%1」").arg(name), QStringLiteral("success"));
    return true;
}

bool LibraryVm::importZip(const QString &zipPath)
{
    const QString path = zipPath.trimmed();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        emit toast(QStringLiteral("文件不存在"), QStringLiteral("danger"));
        return false;
    }
    QZipReader reader(path);
    if (!reader.isReadable()) {
        emit toast(QStringLiteral("无法读取这个 zip"), QStringLiteral("danger"));
        return false;
    }
    // 只接受单级目录名：name 取自 completeBaseName，本身不含目录分隔符；
    // 再显式拒绝 "." / ".." 与分隔符，保证 dest 始终是 DownloadManager::Root()
    // 下的直接受管子目录，导入失败时的 removeRecursively() 不会越出下载根。
    const QString name = QFileInfo(path).completeBaseName();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) {
        emit toast(QStringLiteral("无法识别文件名"), QStringLiteral("danger"));
        return false;
    }
    // dest = <下载根>/<单级作品名>：只可能是受管下载根的直接子目录
    const QString root = DownloadManager::Root();
    const QString dest = QDir(root).filePath(name);
    if (QFileInfo::exists(dest)) {
        emit toast(QStringLiteral("已存在同名作品「%1」").arg(name), QStringLiteral("danger"));
        return false;
    }

    // 先看条目结构：全部在根层且都是图片 → 包一层同名章节目录
    const QList<QZipReader::FileInfo> entries = reader.fileInfoList();
    bool anySubDir = false;
    bool anyFile = false;
    for (const QZipReader::FileInfo &info : entries) {
        if (!info.isFile)
            continue;
        anyFile = true;
        if (info.filePath.contains(QLatin1Char('/')) || info.filePath.contains(QLatin1Char('\\'))) {
            anySubDir = true;
            break;
        }
    }
    // 非 zip 文件 / 空包：QZipReader 对它们仍然 isReadable()=true 且条目数为 0，
    // 不拦住就会「导入成功」一部空作品。
    if (!anyFile) {
        emit toast(QStringLiteral("这个 zip 里没有可导入的文件"), QStringLiteral("danger"));
        return false;
    }
    const QString base = anySubDir ? dest : QDir(dest).filePath(name);

    for (const QZipReader::FileInfo &info : entries) {
        if (!info.isFile)
            continue;
        QString rel;
        if (!SafeRelPath(info.filePath, &rel)) {
            // 路径穿越条目：整包拒绝，不做「跳过继续」——半个作品比不导入更糟
            emit toast(QStringLiteral("zip 内含非法路径，已取消导入"), QStringLiteral("danger"));
            QDir(dest).removeRecursively();
            return false;
        }
        const QString outPath = QDir(base).filePath(rel);
        if (!QDir().mkpath(QFileInfo(outPath).absolutePath())) {
            emit toast(QStringLiteral("导入失败：无法创建目录"), QStringLiteral("danger"));
            QDir(dest).removeRecursively();
            return false;
        }
        const QByteArray data = EntryData(reader, info);
        // 条目声明有内容却读不出字节：按读取失败处理，不能静默写出一个 0 字节的假页
        if (data.isEmpty() && info.size > 0) {
            emit toast(QStringLiteral("导入失败：读取条目失败"), QStringLiteral("danger"));
            QDir(dest).removeRecursively();
            return false;
        }
        QFile out(outPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)
            || out.write(data) != data.size()) {
            emit toast(QStringLiteral("导入失败：写入文件失败"), QStringLiteral("danger"));
            out.close();
            QDir(dest).removeRecursively();
            return false;
        }
    }

    reloadLocal();
    emit toast(QStringLiteral("已导入「%1」").arg(name), QStringLiteral("success"));
    return true;
}

int LibraryVm::importPaths(const QStringList &paths)
{
    int ok = 0;
    for (const QString &raw : paths) {
        const QString p = urlToPath(raw.trimmed());
        if (p.isEmpty())
            continue;
        const QFileInfo fi(p);
        if (fi.isDir()) {
            if (importDir(p))
                ++ok;
        } else if (fi.suffix().compare(QStringLiteral("zip"), Qt::CaseInsensitive) == 0
                   || fi.suffix().compare(QStringLiteral("cbz"), Qt::CaseInsensitive) == 0) {
            if (importZip(p))
                ++ok;
        } else {
            emit toast(QStringLiteral("不支持的文件：%1").arg(fi.fileName()),
                       QStringLiteral("danger"));
        }
    }
    return ok;
}

bool LibraryVm::isLocalFavorite(const QString &id) const
{
    return LocalFavoriteStore::I().contains(id.trimmed());
}

QVariantList LibraryVm::localAlbumDirs(const QString &id) const
{
    QVariantList out;
    const QString aid = id.trimmed();
    if (aid.isEmpty())
        return out;
    // 优先用收藏条目里记的目录；没有就按「下载根/<标题>」扫一次
    QString root;
    for (const LocalFavoriteBook &b : LocalFavoriteStore::I().books()) {
        if (b.id == aid) {
            root = b.dir;
            if (root.isEmpty() && !b.title.isEmpty())
                root = QDir(DownloadManager::Root()).filePath(b.title);
            break;
        }
    }
    if (root.isEmpty())
        return out;
    QDir dir(root);
    if (!dir.exists())
        return out;
    const QStringList chapters = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &c : chapters) {
        out.append(QVariantMap{
            {QStringLiteral("dir"), dir.filePath(c)},
            {QStringLiteral("name"), c},
        });
    }
    return out;
}

void LibraryVm::setCoverWidth(int w)
{
    favorites_->setCoverWidth(w);
    watchList_->setCoverWidth(w);
}
