#include "saf_picker.h"

#include <QUrl>

#include "ui_prefs.h"

#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QtCore/private/qandroidextras_p.h>
#endif

namespace {

#ifdef Q_OS_ANDROID
constexpr int kRequestCode = 0x5A17;   // 任意常量，只用来认自己的结果

using PickCallback = std::function<void(bool, const QString &, const QString &)>;

PickCallback g_pending;

class ResultHandler : public QAndroidActivityResultReceiver
{
public:
    void handleActivityResult(int requestCode, int resultCode, const QJniObject &data) override
    {
        if (requestCode != kRequestCode || !g_pending)
            return;
        PickCallback cb = g_pending;
        g_pending = nullptr;
        // Activity.RESULT_OK == -1
        if (resultCode != -1 || !data.isValid()) {
            cb(false, QString(), QString());
            return;
        }
        const QJniObject uri = data.callObjectMethod("getData", "()Landroid/net/Uri;");
        if (!uri.isValid()) {
            cb(false, QString(), QString());
            return;
        }
        const QString text = uri.callMethod<jstring>("toString").toString();
        // 持久授权：不拿的话重启后 URI 就失效了
        const QJniObject activity = QJniObject::callStaticObjectMethod(
            "org/qtproject/qt/android/QtNative", "activity", "()Landroid/app/Activity;");
        if (activity.isValid()) {
            const QJniObject resolver =
                activity.callObjectMethod("getContentResolver", "()Landroid/content/ContentResolver;");
            if (resolver.isValid()) {
                resolver.callMethod<void>("takePersistableUriPermission",
                                          "(Landroid/net/Uri;I)V", uri.object<jobject>(),
                                          0x00000001 | 0x00000002);
            }
        }
        cb(true, text, SafPicker::DisplayPath(text));
    }
};

ResultHandler *g_handler = nullptr;
#endif

}  // namespace

bool SafPicker::Supported()
{
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

QString SafPicker::TreeUri()
{
    return UiPrefs::GetString(QStringLiteral("safTree")).trimmed();
}

QString SafPicker::TreeName()
{
    return UiPrefs::GetString(QStringLiteral("safTreeName")).trimmed();
}

void SafPicker::SetTree(const QString &uri, const QString &name)
{
    if (uri.trimmed().isEmpty()) {
        ClearTree();
        return;
    }
    UiPrefs::Set(QStringLiteral("safTree"), uri.trimmed());
    UiPrefs::Set(QStringLiteral("safTreeName"),
                 name.trimmed().isEmpty() ? DisplayPath(uri) : name.trimmed());
}

void SafPicker::ClearTree()
{
    UiPrefs::Set(QStringLiteral("safTree"), QString());
    UiPrefs::Set(QStringLiteral("safTreeName"), QString());
}

bool SafPicker::HasTree()
{
    return IsTreeUri(TreeUri());
}

bool SafPicker::IsTreeUri(const QString &uri)
{
    const QString t = uri.trimmed();
    if (!t.startsWith(QLatin1String("content://"), Qt::CaseInsensitive))
        return false;
    // SAF 树 URI 一定带 /tree/ 段；普通文档 URI 是 /document/
    return t.contains(QLatin1String("/tree/"), Qt::CaseInsensitive);
}

QString SafPicker::DisplayPath(const QString &uri)
{
    const QString t = uri.trimmed();
    if (t.isEmpty())
        return QString();
    QString tail = t;
    const int tree = t.lastIndexOf(QLatin1String("/tree/"), -1, Qt::CaseInsensitive);
    if (tree >= 0)
        tail = t.mid(tree + 6);
    const int slash = tail.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0)
        tail = tail.mid(slash + 1);
    // content URI 的最后一段常常是 "primary%3ADownload" 这种编码形式
    const QString decoded = QUrl::fromPercentEncoding(tail.toUtf8());
    return decoded.isEmpty() ? tail : decoded;
}

void SafPicker::PickTree(const std::function<void(bool, const QString &, const QString &)> &cb)
{
    if (!cb)
        return;
#ifdef Q_OS_ANDROID
    const QJniObject activity = QJniObject::callStaticObjectMethod(
        "org/qtproject/qt/android/QtNative", "activity", "()Landroid/app/Activity;");
    if (!activity.isValid()) {
        cb(false, QString(), QString());
        return;
    }
    const QJniObject action = QJniObject::fromString(
        QStringLiteral("android.intent.action.OPEN_DOCUMENT_TREE"));
    const QJniObject intent("android/content/Intent", "(Ljava/lang/String;)V",
                            action.object<jstring>());
    if (!intent.isValid()) {
        cb(false, QString(), QString());
        return;
    }
    // FLAG_GRANT_READ_URI_PERMISSION | FLAG_GRANT_WRITE_URI_PERMISSION
    intent.callMethod<void>("addFlags", "(I)V", 0x00000001 | 0x00000002);
    if (!g_handler)
        g_handler = new ResultHandler();
    g_pending = cb;
    QtAndroidPrivate::startActivity(intent, kRequestCode, g_handler);
#else
    cb(false, QString(), QString());
#endif
}
