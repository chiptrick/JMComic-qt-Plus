#include "ua_pool.h"

#include <QRandomGenerator>
#include <QSet>

#include "ui_prefs.h"

namespace {

struct State {
    bool loaded = false;
    QStringList pool;
    QString mode = QStringLiteral("fixed");
    int cursor = 0;
};

State &S()
{
    static State s;
    return s;
}

void EnsureLoaded()
{
    State &s = S();
    if (s.loaded)
        return;
    s.loaded = true;
    const QStringList raw = UiPrefs::Get(QStringLiteral("uaPool")).toStringList();
    QStringList clean;
    QSet<QString> seen;
    for (const QString &u : raw) {
        const QString t = u.trimmed();
        if (t.isEmpty() || seen.contains(t))
            continue;
        seen.insert(t);
        clean << t;
    }
    s.pool = clean.isEmpty() ? UaPool::Defaults() : clean;
    const QString mode = UiPrefs::GetString(QStringLiteral("uaMode")).trimmed().toLower();
    s.mode = UaPool::IsValidMode(mode) ? mode : QStringLiteral("fixed");
}

}  // namespace

QString UaPool::DefaultUa()
{
    // 与 jmcomic 的 APP_HEADERS_TEMPLATE 一致：服务端按 UA 决定返回哪套数据。
    return QStringLiteral(
        "Mozilla/5.0 (Linux; Android 9; V1938CT Build/PQ3A.190705.11211812; wv) "
        "AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 Chrome/91.0.4472.114 Safari/537.36");
}

QStringList UaPool::Defaults()
{
    return {DefaultUa()};
}

QStringList UaPool::Pool()
{
    EnsureLoaded();
    return S().pool;
}

void UaPool::SetPool(const QStringList &uas)
{
    EnsureLoaded();
    QStringList clean;
    QSet<QString> seen;
    for (const QString &u : uas) {
        const QString t = u.trimmed();
        if (t.isEmpty() || seen.contains(t))
            continue;
        seen.insert(t);
        clean << t;
    }
    // 空池不留空：回退默认，保证 Next() 永远不会返回空串
    S().pool = clean.isEmpty() ? Defaults() : clean;
    S().cursor = 0;
    UiPrefs::Set(QStringLiteral("uaPool"), S().pool);
}

bool UaPool::IsValidMode(const QString &mode)
{
    return mode == QLatin1String("fixed") || mode == QLatin1String("round")
           || mode == QLatin1String("random");
}

QString UaPool::Mode()
{
    EnsureLoaded();
    return S().mode;
}

void UaPool::SetMode(const QString &mode)
{
    EnsureLoaded();
    const QString m = mode.trimmed().toLower();
    if (!IsValidMode(m))
        return;
    S().mode = m;
    S().cursor = 0;
    UiPrefs::Set(QStringLiteral("uaMode"), m);
}

QString UaPool::Next()
{
    EnsureLoaded();
    State &s = S();
    if (s.pool.isEmpty())
        return DefaultUa();
    if (s.mode == QLatin1String("round")) {
        const int i = s.cursor % s.pool.size();
        s.cursor = (s.cursor + 1) % s.pool.size();
        return s.pool.at(i);
    }
    if (s.mode == QLatin1String("random"))
        return s.pool.at(int(QRandomGenerator::global()->bounded(s.pool.size())));
    return s.pool.first();
}

void UaPool::Reset()
{
    EnsureLoaded();
    S().cursor = 0;
}
