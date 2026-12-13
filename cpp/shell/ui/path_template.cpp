#include "path_template.h"

#include <QRegularExpression>
#include <QSet>

namespace {

constexpr int kMaxSegment = 60;
constexpr int kMaxTemplate = 120;

const char *kKnown[] = {"album", "albumId", "author", "chapter", "chapterId", "index"};

bool IsKnown(const QString &key)
{
    for (const char *k : kKnown) {
        if (key == QLatin1String(k))
            return true;
    }
    return false;
}

// {index} / {index:N}
bool ParseIndexKey(const QString &key, int *width)
{
    if (!key.startsWith(QLatin1String("index")))
        return false;
    const QString rest = key.mid(5);
    if (rest.isEmpty()) {
        *width = 5;
        return true;
    }
    if (!rest.startsWith(QLatin1Char(':')))
        return false;
    bool ok = false;
    const int n = rest.mid(1).toInt(&ok);
    if (!ok || n < 1 || n > 8)
        return false;
    *width = n;
    return true;
}

// 扫描模板里的占位符；unknown 收集不认识的键。
void ScanPlaceholders(const QString &tpl, QStringList *unknown)
{
    int i = 0;
    while (i < tpl.size()) {
        const int open = tpl.indexOf(QLatin1Char('{'), i);
        if (open < 0)
            break;
        const int close = tpl.indexOf(QLatin1Char('}'), open + 1);
        if (close < 0)
            break;
        const QString key = tpl.mid(open + 1, close - open - 1).trimmed();
        int width = 0;
        if (!IsKnown(key) && !ParseIndexKey(key, &width) && unknown)
            *unknown << key;
        i = close + 1;
    }
}

}  // namespace

QString PathTemplate::DefaultDirTemplate()
{
    return QStringLiteral("{album}/{chapter}");
}

QString PathTemplate::DefaultFileTemplate()
{
    return QStringLiteral("{index}");
}

QStringList PathTemplate::Placeholders()
{
    QStringList out;
    for (const char *k : kKnown)
        out << QLatin1String("{") + QLatin1String(k) + QLatin1String("}");
    return out;
}

QString PathTemplate::SanitizeSegment(const QString &segment)
{
    QString out = segment.trimmed();
    for (QChar &c : out) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('_') && c != QLatin1Char('-')
            && c != QLatin1Char(' ') && c != QLatin1Char('.'))
            c = QLatin1Char('_');
    }
    // Windows 不允许以点或空格结尾的目录名；首尾都清一遍更稳。
    while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' ')))
        out.chop(1);
    while (out.startsWith(QLatin1Char('.')) || out.startsWith(QLatin1Char(' ')))
        out.remove(0, 1);
    if (out.size() > kMaxSegment)
        out = out.left(kMaxSegment);
    return out;
}

QString PathTemplate::RenderSegment(const QString &tpl, const Vars &v)
{
    QString out;
    int i = 0;
    while (i < tpl.size()) {
        const int open = tpl.indexOf(QLatin1Char('{'), i);
        if (open < 0) {
            out += tpl.mid(i);
            break;
        }
        out += tpl.mid(i, open - i);
        const int close = tpl.indexOf(QLatin1Char('}'), open + 1);
        if (close < 0) {
            out += tpl.mid(open);
            break;
        }
        const QString key = tpl.mid(open + 1, close - open - 1).trimmed();
        int width = 0;
        if (ParseIndexKey(key, &width)) {
            out += QStringLiteral("%1").arg(qMax(0, v.index), width, 10, QLatin1Char('0'));
        } else if (key == QLatin1String("album")) {
            out += v.album;
        } else if (key == QLatin1String("albumId")) {
            out += v.albumId;
        } else if (key == QLatin1String("author")) {
            out += v.author;
        } else if (key == QLatin1String("chapter")) {
            out += v.chapter;
        } else if (key == QLatin1String("chapterId")) {
            out += v.chapterId;
        } else {
            // 未知占位符：原样留下，交给 SanitizeSegment 把花括号洗成 '_'
            out += tpl.mid(open, close - open + 1);
        }
        i = close + 1;
    }
    return SanitizeSegment(out);
}

bool PathTemplate::Validate(const QString &tpl, QString *err)
{
    const QString t = tpl.trimmed();
    if (t.isEmpty()) {
        if (err)
            *err = QStringLiteral("模板不能为空");
        return false;
    }
    if (t.size() > kMaxTemplate) {
        if (err)
            *err = QStringLiteral("模板过长（上限 %1 字符）").arg(kMaxTemplate);
        return false;
    }
    if (t.startsWith(QLatin1Char('/')) || t.startsWith(QLatin1Char('\\'))
        || QRegularExpression(QStringLiteral("^[A-Za-z]:")).match(t).hasMatch()) {
        if (err)
            *err = QStringLiteral("模板必须是相对路径，不能是绝对路径");
        return false;
    }
    const QStringList segs = t.split(QRegularExpression(QStringLiteral("[/\\\\]")),
                                     Qt::SkipEmptyParts);
    for (const QString &s : segs) {
        if (s.trimmed() == QLatin1String("..")) {
            if (err)
                *err = QStringLiteral("模板不允许出现 .. 段");
            return false;
        }
    }
    QStringList unknown;
    ScanPlaceholders(t, &unknown);
    if (!unknown.isEmpty()) {
        if (err)
            *err = QStringLiteral("未知占位符：%1").arg(unknown.join(QStringLiteral("、")));
        return false;
    }
    return true;
}

QString PathTemplate::RenderDir(const QString &tpl, const Vars &v)
{
    if (!Validate(tpl, nullptr))
        return QString();
    const QStringList segs = tpl.trimmed().split(QRegularExpression(QStringLiteral("[/\\\\]")),
                                                 Qt::SkipEmptyParts);
    QStringList out;
    for (const QString &s : segs) {
        const QString rendered = RenderSegment(s, v);
        if (rendered.isEmpty() || rendered == QLatin1String("."))
            continue;
        out << rendered;
    }
    return out.join(QLatin1Char('/'));
}

QString PathTemplate::RenderFileName(const QString &tpl, const Vars &v)
{
    if (!Validate(tpl, nullptr))
        return QString();
    return RenderSegment(tpl.trimmed(), v);
}
