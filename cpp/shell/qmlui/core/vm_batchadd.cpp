#include "vm_batchadd.h"

#include <QRegularExpression>
#include <QSet>

#include "appcontext.h"
#include "download_manager.h"
#include "jm_api.h"
#include "models.h"

namespace {

QString StateName(int state)
{
    switch (state) {
    case 0: return QStringLiteral("待取信息");
    case 1: return QStringLiteral("取信息中");
    case 2: return QStringLiteral("可下载");
    case 3: return QStringLiteral("失败");
    case 4: return QStringLiteral("没有章节");
    default: return QStringLiteral("未知");
    }
}

}  // namespace

BatchAddVm &BatchAddVm::I()
{
    static BatchAddVm vm;
    return vm;
}

BatchAddVm::BatchAddVm()
{
    Wire();
}

void BatchAddVm::Wire()
{
    JmApi *api = AppContext::I().api();
    if (!api)
        return;

    connect(api, &JmApi::AlbumReady, this,
            [this](bool ok, const JmAlbum &album, const QString &err) {
                // 详情页也在监听同一个信号：必须按 id 精确认领，不能按到达顺序。
                int index = -1;
                for (int i = 0; i < entries_.size(); ++i) {
                    if (entries_.at(i).id == album.id) {
                        index = i;
                        break;
                    }
                }
                if (index < 0)
                    return;
                Entry &e = entries_[index];
                if (!ok) {
                    e.state = 3;
                    e.error = err.isEmpty() ? QStringLiteral("加载失败") : err;
                } else {
                    e.title = album.name;
                    e.coverUrl = album.cover;
                    e.chapterIds.clear();
                    e.chapterNames.clear();
                    for (const JmChapter &c : album.chapters) {
                        if (c.id.isEmpty())
                            continue;
                        e.chapterIds << c.id;
                        e.chapterNames << c.name;
                    }
                    // 与 Python DownloadSomeView.Download 的 epsLen > 0 判定一致：
                    // 没有章节的作品不入队（入队了也只会一直失败）。
                    e.state = e.chapterIds.isEmpty() ? 4 : 2;
                    e.error.clear();
                }
                if (pendingCount() == 0)
                    busy_ = false;
                Rebuild();
                emit stateChanged();
            });
}

QStringList BatchAddVm::ParseIds(const QString &text, int maxCount)
{
    QStringList out;
    if (text.isEmpty() || maxCount <= 0)
        return out;

    // 先按分隔符切 token：换行 / 逗号（半角与全角）/ 空白。
    static const QRegularExpression kSplit(QStringLiteral("[\\s,，、;；]+"));
    const QStringList tokens = text.split(kSplit, Qt::SkipEmptyParts);

    // token 内部仍可能有 `jm123` 之外的杂字符：只认「整段是 jm+数字」或「整段是数字」。
    static const QRegularExpression kJm(QStringLiteral("^[jJ][mM](\\d+)$"));
    static const QRegularExpression kDigits(QStringLiteral("^(\\d+)$"));

    QSet<QString> seen;
    for (const QString &raw : tokens) {
        QString token = raw.trimmed();
        if (token.isEmpty())
            continue;
        // 允许 "JM123:" 这类带尾随标点的粘贴：去掉首尾非字母数字再匹配
        while (!token.isEmpty() && !token.at(0).isLetterOrNumber())
            token.remove(0, 1);
        while (!token.isEmpty() && !token.at(token.size() - 1).isLetterOrNumber())
            token.chop(1);
        if (token.isEmpty())
            continue;

        QRegularExpressionMatch m = kJm.match(token);
        if (!m.hasMatch())
            m = kDigits.match(token);
        if (!m.hasMatch())
            continue;

        // 前导零归一（"007" 与 "7" 是同一个 JM 号），否则去重会漏
        const QString id = QString::number(m.captured(1).toLongLong());
        if (id.isEmpty() || id == QLatin1String("0"))
            continue;
        if (seen.contains(id))
            continue;
        seen.insert(id);
        out << id;
        if (out.size() >= maxCount)
            break;
    }
    return out;
}

QString BatchAddVm::FormatExport(const QVariantList &items, int mode)
{
    const int m = (mode >= 0 && mode <= 3) ? mode : 0;
    QStringList lines;
    for (const QVariant &v : items) {
        const QVariantMap item = v.toMap();
        const QString id = item.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        const QString title = item.value(QStringLiteral("title")).toString();
        // 与 Python ShowOutputJMInfo 的 4 种 mode 逐字对齐
        switch (m) {
        case 1:
            lines << QStringLiteral("jm%1").arg(id);
            break;
        case 2:
            lines << QStringLiteral("%1\t\t%2").arg(id, title);
            break;
        case 3:
            lines << QStringLiteral("jm%1\t\t%2").arg(id, title);
            break;
        default:
            lines << id;
            break;
        }
    }
    return lines.join(QLatin1Char('\n'));
}

int BatchAddVm::readyCount() const
{
    int n = 0;
    for (const Entry &e : entries_) {
        if (e.state == 2)
            ++n;
    }
    return n;
}

int BatchAddVm::pendingCount() const
{
    int n = 0;
    for (const Entry &e : entries_) {
        if (e.state == 0 || e.state == 1)
            ++n;
    }
    return n;
}

int BatchAddVm::addFromText(const QString &text)
{
    const QStringList ids = ParseIds(text);
    if (ids.isEmpty()) {
        emit toast(QStringLiteral("没有识别到 JM 号"), QStringLiteral("danger"));
        return 0;
    }
    int added = 0;
    int dropped = 0;
    for (const QString &id : ids) {
        bool exists = false;
        for (const Entry &e : entries_) {
            if (e.id == id) {
                exists = true;
                break;
            }
        }
        if (exists)
            continue;
        // 上限 1000（含已有条目）：超出部分不导入，并且如实告诉用户被丢了多少，
        // 不能静默截断成「看起来都导入了」。
        if (entries_.size() >= 1000) {
            ++dropped;
            continue;
        }
        Entry e;
        e.id = id;
        entries_.append(e);
        ++added;
    }
    if (added == 0) {
        emit toast(dropped > 0 ? QStringLiteral("列表已满 1000 个，未再导入")
                               : QStringLiteral("这些 JM 号已在列表里"),
                   dropped > 0 ? QStringLiteral("danger") : QStringLiteral("text"));
        return 0;
    }

    Rebuild();
    for (int i = 0; i < entries_.size(); ++i) {
        if (entries_.at(i).state == 0)
            FetchInfo(i);
    }
    if (dropped > 0) {
        emit toast(QStringLiteral("已导入 %1 个，超出上限的 %2 个未导入")
                       .arg(added).arg(dropped),
                   QStringLiteral("danger"));
    } else {
        emit toast(QStringLiteral("已导入 %1 个 JM 号").arg(added), QStringLiteral("success"));
    }
    return added;
}

void BatchAddVm::FetchInfo(int index)
{
    if (index < 0 || index >= entries_.size())
        return;
    Entry &e = entries_[index];
    if (e.state != 0)
        return;
    e.state = 1;
    busy_ = true;
    emit stateChanged();
    AppContext::I().api()->FetchAlbum(e.id);
}

void BatchAddVm::removeAt(int index)
{
    if (index < 0 || index >= entries_.size())
        return;
    entries_.removeAt(index);
    if (pendingCount() == 0)
        busy_ = false;
    Rebuild();
    emit stateChanged();
}

void BatchAddVm::clear()
{
    if (entries_.isEmpty())
        return;
    entries_.clear();
    busy_ = false;
    error_.clear();
    Rebuild();
    emit stateChanged();
}

int BatchAddVm::enqueueAll()
{
    DownloadManager *dm = AppContext::I().downloads();
    if (!dm)
        return 0;
    int queued = 0;
    for (const Entry &e : entries_) {
        if (e.state != 2 || e.chapterIds.isEmpty())
            continue;
        dm->EnqueueChapters(e.id, e.title, e.chapterIds, e.chapterNames, e.coverUrl);
        ++queued;
    }
    if (queued == 0) {
        emit toast(QStringLiteral("没有可下载的作品"), QStringLiteral("danger"));
        return 0;
    }
    emit toast(QStringLiteral("已加入下载队列（%1 部）").arg(queued), QStringLiteral("success"));
    return queued;
}

QString BatchAddVm::exportText(int mode) const
{
    return FormatExport(rows_, mode);
}

void BatchAddVm::Rebuild()
{
    rows_.clear();
    for (const Entry &e : entries_) {
        rows_.append(QVariantMap{
            {QStringLiteral("id"), e.id},
            {QStringLiteral("title"), e.title},
            {QStringLiteral("chapterCount"), int(e.chapterIds.size())},
            {QStringLiteral("state"), e.state},
            {QStringLiteral("stateName"), StateName(e.state)},
            {QStringLiteral("error"), e.error},
        });
    }
    emit changed();
}
