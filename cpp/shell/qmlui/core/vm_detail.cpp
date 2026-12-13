#include "vm_detail.h"

#include "appcontext.h"
#include "download_manager.h"
#include "jm_api.h"
#include "models.h"

namespace {

QString b64(const QString &s)
{
    return QString::fromLatin1(
        s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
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
}

void DetailVm::HandleAlbumReady(bool ok, const JmAlbum &album, const QString &err)
{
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
        for (const JmChapter &c : album.chapters) {
            chapters_.append(QVariantMap{
                {QStringLiteral("id"), c.id},
                {QStringLiteral("name"), c.name},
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
                                            int chapterCount)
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
        c.name = QStringLiteral("第 %1 话").arg(i + 1);
        album.chapters.append(c);
    }
    albumId_ = albumId;
    HandleAlbumReady(true, album, QString());
}

void DetailVm::open(const QString &albumId)
{
    if (albumId.isEmpty())
        return;
    albumId_ = albumId;
    title_.clear();
    author_.clear();
    description_.clear();
    coverSource_.clear();
    tags_.clear();
    chapters_.clear();
    error_.clear();
    loading_ = true;
    emit changed();
    emit stateChanged();
    AppContext::I().api()->FetchAlbum(albumId);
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
        names << m.value(QStringLiteral("name")).toString();
    }
    if (ids.isEmpty())
        return;
    AppContext::I().downloads()->EnqueueChapters(albumId_, title_, ids, names, coverUrl_);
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
