#include "comicinfo.h"

#include <QDir>
#include <QSaveFile>

namespace {

void AppendText(QString &out, const char *tag, const QString &value)
{
    if (value.isEmpty())
        return;
    out += QLatin1String("  <");
    out += QLatin1String(tag);
    out += QLatin1String(">");
    out += ComicInfo::Escape(value);
    out += QLatin1String("</");
    out += QLatin1String(tag);
    out += QLatin1String(">\n");
}

}  // namespace

QString ComicInfo::Escape(const QString &text)
{
    QString out;
    out.reserve(text.size() + 8);
    for (const QChar c : text) {
        // XML 1.0 合法字符：#x9 / #xA / #xD / #x20-#xD7FF / #xE000-#xFFFD
        const ushort u = c.unicode();
        const bool valid = u == 0x09 || u == 0x0A || u == 0x0D
                           || (u >= 0x20 && u <= 0xD7FF) || (u >= 0xE000 && u <= 0xFFFD);
        if (!valid)
            continue;
        switch (u) {
        case '&':  out += QLatin1String("&amp;");  break;
        case '<':  out += QLatin1String("&lt;");   break;
        case '>':  out += QLatin1String("&gt;");   break;
        case '"':  out += QLatin1String("&quot;"); break;
        case '\'': out += QLatin1String("&apos;"); break;
        default:   out += c;                        break;
        }
    }
    return out;
}

QString ComicInfo::Build(const Data &d)
{
    QString out;
    out += QLatin1String("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
    out += QLatin1String("<ComicInfo xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\""
                         " xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\">\n");
    AppendText(out, "Title", d.title);
    AppendText(out, "Series", d.series);
    if (d.number > 0)
        AppendText(out, "Number", QString::number(d.number));
    AppendText(out, "Writer", d.writer);
    if (!d.tags.isEmpty())
        AppendText(out, "Tags", d.tags.join(QStringLiteral(", ")));
    AppendText(out, "Summary", d.summary);
    if (d.pageCount > 0)
        AppendText(out, "PageCount", QString::number(d.pageCount));
    AppendText(out, "Web", d.web);
    out += QLatin1String("</ComicInfo>\n");
    return out;
}

bool ComicInfo::Write(const QString &dir, const Data &d, QString *err)
{
    if (dir.isEmpty()) {
        if (err)
            *err = QStringLiteral("目录为空");
        return false;
    }
    if (!QDir().mkpath(dir)) {
        if (err)
            *err = QStringLiteral("无法创建目录：%1").arg(dir);
        return false;
    }
    const QString path = QDir(dir).filePath(QStringLiteral("ComicInfo.xml"));
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        if (err)
            *err = QStringLiteral("无法写入：%1").arg(path);
        return false;
    }
    const QByteArray xml = Build(d).toUtf8();
    if (f.write(xml) != xml.size()) {
        f.cancelWriting();
        if (err)
            *err = QStringLiteral("写入失败：%1").arg(path);
        return false;
    }
    if (!f.commit()) {
        if (err)
            *err = QStringLiteral("提交失败：%1").arg(path);
        return false;
    }
    return true;
}
