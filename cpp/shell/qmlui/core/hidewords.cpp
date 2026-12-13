#include "hidewords.h"

#include <QRegularExpression>
#include <QSet>

#include "models.h"
#include "ui_prefs.h"

namespace {

struct State {
    bool loaded = false;
    QStringList words;      // 展示用原始词表（已 trim、去空、去重）
    QStringList normalized; // 比对用（NFKC + 小写）
    bool byCategory = true;
    bool byTag = false;
    bool byTitle = false;
};

State &S()
{
    static State s;
    return s;
}

void EnsureLoaded()
{
    if (!S().loaded)
        HideWords::Reload();
}

void RebuildNormalized()
{
    S().normalized = HideWords::NormalizeWords(S().words);
}

}  // namespace

QString HideWords::Normalize(const QString &text)
{
    // NFKC：全角字母数字/标点归一到半角（"ＡＢＣ" → "ABC"、"１２３" → "123"）。
    return text.trimmed().normalized(QString::NormalizationForm_KC).toLower();
}

QStringList HideWords::NormalizeWords(const QStringList &words)
{
    QStringList out;
    QSet<QString> seen;
    for (const QString &w : words) {
        const QString n = Normalize(w);
        if (n.isEmpty() || seen.contains(n))
            continue;
        seen.insert(n);
        out << n;
    }
    return out;
}

QStringList HideWords::SplitFields(const QString &text)
{
    static const QRegularExpression sep(QStringLiteral("[,，]"));
    QStringList out;
    const QStringList parts = text.split(sep, Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        const QString n = Normalize(p);
        if (!n.isEmpty())
            out << n;
    }
    return out;
}

bool HideWords::HasWord(const QStringList &normalizedWords, const QString &text, bool substring)
{
    const QString n = Normalize(text);
    if (n.isEmpty())
        return false;
    for (const QString &w : normalizedWords) {
        if (w.isEmpty())
            continue;
        if (substring ? n.contains(w) : (n == w))
            return true;
    }
    return false;
}

bool HideWords::IsHiddenText(const QString &title, const QStringList &tags, const QString &category,
                             const QStringList &normalizedWords, bool byTitle, bool byTag,
                             bool byCategory)
{
    if (normalizedWords.isEmpty())
        return false;
    if (byCategory && !category.isEmpty()) {
        for (const QString &f : SplitFields(category)) {
            if (normalizedWords.contains(f))
                return true;
        }
    }
    if (byTag) {
        for (const QString &t : tags) {
            for (const QString &f : SplitFields(t)) {
                if (normalizedWords.contains(f))
                    return true;
            }
        }
    }
    if (byTitle && HasWord(normalizedWords, title, true))
        return true;
    return false;
}

QStringList HideWords::Words()
{
    EnsureLoaded();
    return S().words;
}

void HideWords::SetWords(const QStringList &words)
{
    EnsureLoaded();
    QStringList out;
    QSet<QString> seen;
    for (const QString &w : words) {
        const QString t = w.trimmed();
        if (t.isEmpty())
            continue;
        const QString key = Normalize(t);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        out << t;
    }
    S().words = out;
    RebuildNormalized();
    UiPrefs::Set(QStringLiteral("hideWords"), out);
}

bool HideWords::CategoryEnabled()
{
    EnsureLoaded();
    return S().byCategory;
}

void HideWords::SetCategoryEnabled(bool on)
{
    EnsureLoaded();
    S().byCategory = on;
    UiPrefs::Set(QStringLiteral("hideCategory"), on);
}

bool HideWords::TagEnabled()
{
    EnsureLoaded();
    return S().byTag;
}

void HideWords::SetTagEnabled(bool on)
{
    EnsureLoaded();
    S().byTag = on;
    UiPrefs::Set(QStringLiteral("hideTag"), on);
}

bool HideWords::TitleEnabled()
{
    EnsureLoaded();
    return S().byTitle;
}

void HideWords::SetTitleEnabled(bool on)
{
    EnsureLoaded();
    S().byTitle = on;
    UiPrefs::Set(QStringLiteral("hideTitle"), on);
}

void HideWords::Reload()
{
    State &s = S();
    s.loaded = true;
    s.words = UiPrefs::Get(QStringLiteral("hideWords")).toStringList();
    // 读进来的值可能带空行/重复：统一走一遍清洗，避免脏 ini 让判定与展示不一致。
    QStringList clean;
    QSet<QString> seen;
    for (const QString &w : s.words) {
        const QString t = w.trimmed();
        if (t.isEmpty())
            continue;
        const QString key = Normalize(t);
        if (seen.contains(key))
            continue;
        seen.insert(key);
        clean << t;
    }
    s.words = clean;
    RebuildNormalized();
    s.byCategory = UiPrefs::GetBool(QStringLiteral("hideCategory"), true);
    s.byTag = UiPrefs::GetBool(QStringLiteral("hideTag"), false);
    s.byTitle = UiPrefs::GetBool(QStringLiteral("hideTitle"), false);
}

bool HideWords::IsHidden(const Comic &c)
{
    EnsureLoaded();
    return IsHiddenText(c.title, c.tags, c.category, S().normalized, S().byTitle, S().byTag,
                        S().byCategory);
}

QVector<Comic> HideWords::Filter(const QVector<Comic> &in)
{
    EnsureLoaded();
    if (S().normalized.isEmpty())
        return in;
    QVector<Comic> out;
    out.reserve(in.size());
    for (const Comic &c : in) {
        if (!IsHiddenText(c.title, c.tags, c.category, S().normalized, S().byTitle, S().byTag,
                          S().byCategory))
            out.append(c);
    }
    return out;
}

int HideWords::CountHidden(const QVector<Comic> &in)
{
    EnsureLoaded();
    if (S().normalized.isEmpty())
        return 0;
    int n = 0;
    for (const Comic &c : in) {
        if (IsHiddenText(c.title, c.tags, c.category, S().normalized, S().byTitle, S().byTag,
                         S().byCategory))
            ++n;
    }
    return n;
}
