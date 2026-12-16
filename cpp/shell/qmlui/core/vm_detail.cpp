#include "vm_detail.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include "appcontext.h"
#include "cache_path.h"
#include "download_manager.h"
#include "hidewords.h"
#include "jm_api.h"
#include "models.h"

namespace {

QString b64(const QString &s)
{
    return QString::fromLatin1(
        s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

// 与 page_loader.cpp 的 SafeName 同规则（页缓存目录名是这么算出来的）
QString SafeDir(const QString &s)
{
    QString out = s.trimmed();
    if (out.isEmpty())
        return QStringLiteral("untitled");
    for (QChar &c : out) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('_') && c != QLatin1Char('-')
            && c != QLatin1Char(' ') && c != QLatin1Char('.'))
            c = QLatin1Char('_');
    }
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' ')))
        out.chop(1);
    if (out.isEmpty())
        return QStringLiteral("untitled");
    if (out.size() > 60)
        out = out.left(60);
    return out;
}

int RemoveTree(const QString &dir)
{
    int removed = 0;
    QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if (QFile::remove(it.next()))
            ++removed;
    }
    // 文件删完再收空目录（只删空目录，删不掉的留着）
    QDirIterator dirs(dir, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    QStringList subdirs;
    while (dirs.hasNext())
        subdirs << dirs.next();
    for (int i = subdirs.size() - 1; i >= 0; --i)
        QDir().rmdir(subdirs.at(i));
    QDir().rmdir(dir);
    return removed;
}

}  // namespace

DetailVm &DetailVm::I()
{
    static DetailVm vm;
    return vm;
}

DetailVm::DetailVm() { Wire(); }

void DetailVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::AlbumReady, this,
            [this](bool ok, const JmAlbum &album, const QString &err) {
        HandleAlbumReady(ok, album, err);
    });

    connect(api, &JmApi::BuyReady, this,
            [this](bool ok, const QString &message, const QString &err) {
                buying_ = false;
                emit stateChanged();
                if (!ok) {
                    emit toast(err.isEmpty() ? QStringLiteral("购买失败") : err,
                               QStringLiteral("danger"));
                    return;
                }
                purchased_ = true;
                emit changed();
                emit toast(message.isEmpty() ? QStringLiteral("购买成功") : message,
                           QStringLiteral("success"));
            });
}

void DetailVm::HandleAlbumReady(bool ok, const JmAlbum &album, const QString &err)
{
        // 测试夹具模式：丢弃真实网络响应（含迟到的死端口失败），只接受
        // Regression::deliverAlbumPayloadForTest 的同步注入（inTestDelivery_）。
        if (suppressNetwork_ && !inTestDelivery_)
            return;
        // 快速切作品时，旧请求的错误/成功都可能晚到；album.id 由内核回填，
        // 不匹配当前目标就整条丢弃。
        if (album.id != albumId_)
            return;
        loading_ = false;
        if (!ok) {
            error_ = err;
            emit stateChanged();
            return;
        }
        error_.clear();
        albumId_ = album.id.isEmpty() ? albumId_ : album.id;
        title_ = album.name;
        author_ = album.author;
        description_ = album.description;
        tags_ = album.tags;
        likes_ = album.likes;
        views_ = album.views;
        commentTotal_ = album.commentTotal;
        price_ = album.price;
        purchased_ = album.purchased;
        liked_ = album.liked;
        seriesId_ = album.seriesId;
        works_ = album.works;
        actors_ = album.actors;
        {
            // 屏蔽词：详情页与列表用同一套判定，命中时默认盖一层「已屏蔽」
            Comic probe;
            probe.id = albumId_;
            probe.title = title_;
            probe.author = author_;
            probe.tags = tags_;
            hidden_ = HideWords::IsHidden(probe);
        }

        const QString imgDomain = AppContext::I().api()->ImageDomain();
        QString cover = album.cover;
        if (!cover.startsWith(QLatin1String("http"))) {
            while (cover.startsWith(QLatin1Char('/')))
                cover.remove(0, 1);
            cover = QStringLiteral("https://%1/%2").arg(imgDomain, cover);
        }
        coverUrl_ = cover;
        coverSource_ = QStringLiteral("image://covers/") + b64(albumId_) + QLatin1Char('.')
                       + b64(cover) + QLatin1Char('.') + b64(title_) + QLatin1Char('.')
                       + QStringLiteral("240.320.0");

        chapters_.clear();
        for (int i = 0; i < album.chapters.size(); ++i) {
            const JmChapter &c = album.chapters.at(i);
            chapters_.append(QVariantMap{
                {QStringLiteral("id"), c.id},
                {QStringLiteral("name"), c.name},
                // 显示名必须走 ComicFacts::ChapterTitle：接口的 name 常常是空串，
                // 直接拿它渲染会让章节卡片一片空白（回归缺陷）。
                {QStringLiteral("title"), ComicFacts::ChapterTitle(i, c.name)},
            });
        }
        // 列表接口不返回章节数：这里把真实值记住，卡片按 id 刷新成「N 话」
        ComicFacts::RememberChapters(albumId_, int(album.chapters.size()));

        emit changed();
        emit stateChanged();
}

void DetailVm::simulateAlbumReadyForTest(const QString &albumId, const QString &title)
{
    JmAlbum album;
    album.id = albumId;
    album.name = title;
    HandleAlbumReady(true, album, QString());
}

void DetailVm::simulateAlbumFailedForTest(const QString &albumId, const QString &err)
{
    JmAlbum album;
    album.id = albumId;
    HandleAlbumReady(false, album, err);
}

void DetailVm::simulateAlbumChaptersForTest(const QString &albumId, const QString &title,
                                            int chapterCount, const QString &namePattern)
{
    JmAlbum album;
    album.id = albumId;
    album.name = title;
    album.author = QStringLiteral("回归测试作者");
    // 简介故意写长：详情页必须因此可滚动，滚轮用例才能验证「滚网格不连带滚页面」。
    QString desc = QStringLiteral("回归测试简介：用于多章节布局与滚轮用例的合成数据。");
    for (int i = 0; i < 30; ++i)
        desc += QStringLiteral("\n第 %1 行：合成简介文本，用于把页面撑到可滚动高度。").arg(i + 1);
    album.description = desc;
    album.tags = {QStringLiteral("回归"), QStringLiteral("多章节")};
    const int n = qMax(0, chapterCount);
    for (int i = 0; i < n; ++i) {
        JmChapter c;
        c.id = QStringLiteral("%1-ch%2").arg(albumId).arg(i + 1);
        // 默认（namePattern 为空）复现接口最常见的形态：series[].name 是空串。
        c.name = namePattern.contains(QLatin1String("%1")) ? namePattern.arg(i + 1)
                                                           : namePattern;
        album.chapters.append(c);
    }
    albumId_ = albumId;
    HandleAlbumReady(true, album, QString());
}

void DetailVm::ResetForOpen(const QString &albumId)
{
    albumId_ = albumId;
    title_.clear();
    author_.clear();
    description_.clear();
    coverSource_.clear();
    tags_.clear();
    chapters_.clear();
    error_.clear();
    likes_ = 0;
    views_ = 0;
    commentTotal_ = 0;
    price_ = 0;
    purchased_ = false;
    // 换作品必须把点赞态与所属本子 ID 一起清掉：否则旧作品的「已赞」与
    // seriesId 会残留到新作品加载完成之前（页面会显示错误的点赞态）。
    liked_ = false;
    seriesId_.clear();
    works_.clear();
    actors_.clear();
    hidden_ = false;
    revealed_ = false;
    buying_ = false;
    loading_ = true;
    emit changed();
    emit stateChanged();
}

void DetailVm::open(const QString &albumId)
{
    if (albumId.isEmpty())
        return;
    ResetForOpen(albumId);
    ++openRequests_;
    AppContext::I().api()->FetchAlbum(albumId);
}

void DetailVm::openForFixtureTest(const QString &albumId)
{
    if (albumId.isEmpty())
        return;
    ResetForOpen(albumId);
}

void DetailVm::reveal()
{
    if (!hidden_ || revealed_)
        return;
    revealed_ = true;
    emit changed();
}

void DetailVm::buy()
{
    if (albumId_.isEmpty() || buying_)
        return;
    buying_ = true;
    emit stateChanged();
    ++buyRequests_;
    AppContext::I().api()->BuyAlbum(albumId_);
}

int DetailVm::clearCache()
{
    const QString base = QDir(CachePath::PageDir()).filePath(QStringLiteral("v2"));
    QDir root(base);
    if (!root.exists()) {
        emit toast(QStringLiteral("本作品没有页缓存"), QStringLiteral("text"));
        return 0;
    }
    const QStringList subs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    int removed = 0;
    for (const QVariant &v : chapters_) {
        const QString id = v.toMap().value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        const QString safe = SafeDir(id);
        for (const QString &sub : subs) {
            if (sub != id && sub != safe)
                continue;
            removed += RemoveTree(root.filePath(sub));
        }
    }
    emit toast(removed > 0 ? QStringLiteral("已清理 %1 个缓存文件").arg(removed)
                           : QStringLiteral("本作品没有页缓存"),
               removed > 0 ? QStringLiteral("success") : QStringLiteral("text"));
    return removed;
}

void DetailVm::download(const QVariantList &chapters)
{
    if (chapters.isEmpty() || albumId_.isEmpty())
        return;
    QStringList ids;
    QStringList names;
    for (const QVariant &v : chapters) {
        const QVariantMap m = v.toMap();
        const QString id = m.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        ids << id;
        // 下载任务名用显示名：接口 name 为空时任务名也会是空的，下载列表就认不出来了。
        const QString title = m.value(QStringLiteral("title")).toString();
        names << (title.isEmpty() ? m.value(QStringLiteral("name")).toString() : title);
    }
    if (ids.isEmpty())
        return;
    AppContext::I().downloads()->EnqueueChapters(albumId_, title_, ids, names, coverUrl_, author_,
                                                 tags_);
    emit toast(QStringLiteral("已加入下载队列（%1 话）").arg(ids.size()), QStringLiteral("success"));
}

void DetailVm::downloadAll()
{
    download(chapters_);
}

void DetailVm::downloadLatest(int count)
{
    if (chapters_.isEmpty() || count <= 0)
        return;
    // 章节按接口顺序给出，最新的在末尾
    const int n = qMin(count, int(chapters_.size()));
    download(chapters_.mid(chapters_.size() - n));
}
