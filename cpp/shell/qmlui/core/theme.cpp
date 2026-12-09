#include "theme.h"

#include <QGuiApplication>
#include <QStyleHints>

#include "app_font.h"
#include "ui_prefs.h"

namespace {

constexpr const char *kKeyMode = "themeMode";
constexpr const char *kKeyAccent = "themeAccent";
constexpr const char *kKeyFontScale = "fontScale";
// 旧层写的是 "dark_orange" 这类整体名；继续写一份，升级回旧版本时不会退回默认主题。
constexpr const char *kKeyLegacyTheme = "theme";

struct AccentDef {
    const char *name;
    QColor color;
    QColor onColor;
};

// 三个强调色沿用旧主题（orange / pink / teal），用户已有认知不打断。
const AccentDef kAccents[] = {
    {"orange", QColor(0xFF, 0x7B, 0x00), QColor(0xFF, 0xFF, 0xFF)},
    {"pink", QColor(0xFF, 0x40, 0x81), QColor(0xFF, 0xFF, 0xFF)},
    {"teal", QColor(0x1D, 0xE9, 0xB6), QColor(0x0B, 0x1F, 0x1A)},
};

const AccentDef &AccentFor(const QString &name)
{
    for (const AccentDef &a : kAccents) {
        if (name == QLatin1String(a.name))
            return a;
    }
    return kAccents[0];
}

}  // namespace

Theme &Theme::I()
{
    static Theme t;
    return t;
}

void Theme::Init()
{
    mode_ = UiPrefs::GetString(QString::fromLatin1(kKeyMode), QStringLiteral("system"));
    if (mode_ != QStringLiteral("dark") && mode_ != QStringLiteral("light"))
        mode_ = QStringLiteral("system");
    accentName_ = UiPrefs::GetString(QString::fromLatin1(kKeyAccent), QStringLiteral("orange"));
    fontScale_ = qBound(0.85, UiPrefs::GetInt(QString::fromLatin1(kKeyFontScale), 100) / 100.0, 1.5);

    // 旧配置只有整体主题名（dark_orange…）：没有新键时按它还原。
    if (!UiPrefs::GetString(QString::fromLatin1(kKeyMode), QString()).isEmpty()) {
        // 新键已存在，忽略旧名
    } else {
        const QString legacy = UiPrefs::GetString(QString::fromLatin1(kKeyLegacyTheme), QString());
        if (!legacy.isEmpty())
            applyThemeName(legacy);
    }

    if (auto *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this] {
            SyncSystemScheme();
            Rebuild();
        });
    }
    connect(&AppFont::I(), &AppFont::Changed, this, [this] {
        fontFamily_ = AppFont::I().ResolvedFamily();
        emit changed();
    });

    SyncSystemScheme();
    Rebuild();
}

void Theme::SyncSystemScheme()
{
    bool dark = true;
    if (mode_ == QStringLiteral("dark")) {
        dark = true;
    } else if (mode_ == QStringLiteral("light")) {
        dark = false;
    } else if (auto *hints = QGuiApplication::styleHints()) {
        dark = hints->colorScheme() != Qt::ColorScheme::Light;
    }
    dark_ = dark;
}

QString Theme::themeName() const
{
    return (dark_ ? QStringLiteral("dark_") : QStringLiteral("light_")) + accentName_;
}

void Theme::setMode(const QString &mode)
{
    if (mode == mode_)
        return;
    mode_ = mode;
    SyncSystemScheme();
    Rebuild();
    Persist();
}

void Theme::setAccentName(const QString &name)
{
    if (name == accentName_)
        return;
    accentName_ = name;
    Rebuild();
    Persist();
}

void Theme::setFontScale(qreal scale)
{
    scale = qBound(0.85, scale, 1.5);
    if (qFuzzyCompare(scale, fontScale_))
        return;
    fontScale_ = scale;
    Rebuild();
    Persist();
}

void Theme::applyThemeName(const QString &name)
{
    const QStringList parts = name.split(QLatin1Char('_'));
    if (parts.size() != 2)
        return;
    mode_ = parts.at(0) == QStringLiteral("light") ? QStringLiteral("light")
                                                  : QStringLiteral("dark");
    accentName_ = parts.at(1);
    SyncSystemScheme();
    Rebuild();
    Persist();
}

QColor Theme::withAlpha(const QColor &c, qreal alpha) const
{
    QColor out = c;
    out.setAlphaF(qBound(0.0, alpha, 1.0));
    return out;
}

int Theme::scaled(int px) const
{
    return qRound(px * fontScale_);
}

void Theme::Persist() const
{
    UiPrefs::Set(QString::fromLatin1(kKeyMode), mode_);
    UiPrefs::Set(QString::fromLatin1(kKeyAccent), accentName_);
    UiPrefs::Set(QString::fromLatin1(kKeyFontScale), qRound(fontScale_ * 100));
    UiPrefs::Set(QString::fromLatin1(kKeyLegacyTheme), themeName());
}

void Theme::Rebuild()
{
    const AccentDef &acc = AccentFor(accentName_);
    accent_ = acc.color;
    onAccent_ = acc.onColor;
    accentHover_ = dark_ ? acc.color.lighter(112) : acc.color.darker(108);
    accentSoft_ = withAlpha(acc.color, dark_ ? 0.18 : 0.14);

    if (dark_) {
        bg_ = QColor(0x23, 0x26, 0x29);
        bgAlt_ = QColor(0x1C, 0x1F, 0x22);
        surface_ = QColor(0x31, 0x36, 0x3B);
        surfaceAlt_ = QColor(0x38, 0x3E, 0x44);
        surfaceHover_ = QColor(0x3F, 0x46, 0x4D);
        overlay_ = QColor(0x2B, 0x2F, 0x33);
        text_ = QColor(0xEC, 0xEF, 0xF1);
        textDim_ = QColor(0x9A, 0xA4, 0xAB);
        textFaint_ = QColor(0x6B, 0x75, 0x7C);
        divider_ = QColor(0x3D, 0x44, 0x4B);
        dividerStrong_ = QColor(0x4F, 0x5B, 0x62);
        scrim_ = QColor(0, 0, 0, 140);
        shadow_ = QColor(0, 0, 0, 115);
    } else {
        bg_ = QColor(0xF5, 0xF5, 0xF5);
        bgAlt_ = QColor(0xEC, 0xEC, 0xEC);
        surface_ = QColor(0xFF, 0xFF, 0xFF);
        surfaceAlt_ = QColor(0xF3, 0xF3, 0xF3);
        surfaceHover_ = QColor(0xE9, 0xE9, 0xE9);
        overlay_ = QColor(0xFF, 0xFF, 0xFF);
        text_ = QColor(0x2B, 0x2B, 0x2B);
        textDim_ = QColor(0x66, 0x66, 0x66);
        textFaint_ = QColor(0x8C, 0x8C, 0x8C);
        divider_ = QColor(0xE0, 0xE0, 0xE0);
        dividerStrong_ = QColor(0xCC, 0xCC, 0xCC);
        scrim_ = QColor(0, 0, 0, 90);
        shadow_ = QColor(0, 0, 0, 46);
    }

    // 语义色沿用旧 qss 的 .danger / .warning / .success，info 取中性蓝避免与强调色混淆。
    danger_ = QColor(0xDC, 0x35, 0x45);
    dangerSoft_ = withAlpha(danger_, dark_ ? 0.20 : 0.14);
    warning_ = QColor(0xFF, 0xC1, 0x07);
    success_ = QColor(0x17, 0xA2, 0xB8);
    info_ = QColor(0x4C, 0x9A, 0xFF);

    if (fontFamily_.isEmpty())
        fontFamily_ = AppFont::I().ResolvedFamily();

    emit changed();
}
