#include "saf_picker.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <QUrl>

#include "app_paths.h"
#include "ui_prefs.h"

#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QtCore/private/qandroidextras_p.h>
#endif

namespace {

#ifdef Q_OS_ANDROID
constexpr int kRequestCode = 0x5A17;   // 任意常量，只用来认自己的结果
constexpr int kPermCode = 0x5A18;      // “所有文件访问权限”授权页

using PickCallback = std::function<void(bool, const QString &, const QString &)>;
using PermCallback = std::function<void(bool)>;

PickCallback g_pending;
PermCallback g_permPending;

class ResultHandler : public QAndroidActivityResultReceiver
{
public:
    void handleActivityResult(int requestCode, int resultCode, const QJniObject &data) override
    {
        if (requestCode == kPermCode && g_permPending) {
            PermCallback pcb = g_permPending;
            g_permPending = nullptr;
            pcb(SafPicker::HasAllFilesAccess());
            return;
        }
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

QString ExternalStorageRoot()
{
    const QJniObject dir = QJniObject::callStaticObjectMethod(
        "android/os/Environment", "getExternalStorageDirectory", "()Ljava/io/File;");
    if (dir.isValid()) {
        const QString path = dir.callObjectMethod("getAbsolutePath", "()Ljava/lang/String;").toString();
        if (path.startsWith(QLatin1Char('/')))
            return path;
    }
    return QStringLiteral("/storage/emulated/0");
}

bool IsAppOwnedPath(const QString &path)
{
    const QString data = QDir::cleanPath(AppPaths::DataDir());
    const QString clean = QDir::cleanPath(path);
    if (data.isEmpty())
        return false;
    return clean == data || clean.startsWith(data + QLatin1Char('/'));
}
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

QString SafPicker::TreeDocIdToLocalPath(const QString &docIdRaw, const QString &primaryRoot)
{
    QString docId = docIdRaw.trimmed();
    if (docId.isEmpty())
        return QString();
    // Downloads 提供方会给出 raw:/storage/emulated/0/... 形式
    if (docId.startsWith(QLatin1String("raw:"), Qt::CaseInsensitive)) {
        const QString raw = docId.mid(4);
        if (raw.startsWith(QLatin1Char('/')))
            return QDir::cleanPath(raw);
        docId = raw;
    }
    const int colon = docId.indexOf(QLatin1Char(':'));
    if (colon <= 0)
        return QString();
    const QString vol = docId.left(colon);
    QString rel = docId.mid(colon + 1);
    rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
    // 拒绝路径穿越片段，避免把目录写到非预期位置
    const QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        if (part == QLatin1String(".") || part == QLatin1String(".."))
            return QString();
    }

    QString root;
    if (vol.compare(QLatin1String("primary"), Qt::CaseInsensitive) == 0) {
        root = primaryRoot;
    } else if (vol.compare(QLatin1String("home"), Qt::CaseInsensitive) == 0) {
        root = QDir(primaryRoot).filePath(QStringLiteral("Documents"));
    } else if (vol.compare(QLatin1String("raw"), Qt::CaseInsensitive) == 0) {
        return QString();
    } else {
        // 可移动存储卷（如外置 SD 卡）卷名通常是 UUID，挂载在 /storage/<vol>
        root = QStringLiteral("/storage/") + vol;
    }
    root = QDir::cleanPath(root);
    if (root.isEmpty() || !root.startsWith(QLatin1Char('/')))
        return QString();
    QString out = rel.isEmpty() ? root : root + QLatin1Char('/') + rel;
    out = QDir::cleanPath(out);
    if (out != root && !out.startsWith(root + QLatin1Char('/')))
        return QString();
    return out;
}

bool SafPicker::HasAllFilesAccess()
{
#ifdef Q_OS_ANDROID
    return QJniObject::callStaticMethod<jboolean>(
        "android/os/Environment", "isExternalStorageManager", "()Z");
#else
    return false;
#endif
}

void SafPicker::RequestAllFilesAccess(const std::function<void(bool granted)> &cb)
{
    if (!cb)
        return;
    if (HasAllFilesAccess()) {
        cb(true);
        return;
    }
#ifdef Q_OS_ANDROID
    const QJniObject activity = QJniObject::callStaticObjectMethod(
        "org/qtproject/qt/android/QtNative", "activity", "()Landroid/app/Activity;");
    if (!activity.isValid()) {
        cb(false);
        return;
    }
    const QString pkg = activity.callObjectMethod("getPackageName", "()Ljava/lang/String;").toString();
    const QJniObject pkgUri = QJniObject::callStaticObjectMethod(
        "android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
        QJniObject::fromString(QStringLiteral("package:") + pkg).object<jstring>());
    const QJniObject action = QJniObject::fromString(
        QStringLiteral("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION"));
    const QJniObject intent("android/content/Intent", "(Ljava/lang/String;Landroid/net/Uri;)V",
                            action.object<jstring>(), pkgUri.object<jobject>());
    if (!intent.isValid() || !pkgUri.isValid()) {
        cb(false);
        return;
    }
    if (!g_handler)
        g_handler = new ResultHandler();
    g_permPending = cb;
    QtAndroidPrivate::startActivity(intent, kPermCode, g_handler);
#else
    cb(false);
#endif
}

QString SafPicker::LocalPathForTree(const QString &uri)
{
#ifdef Q_OS_ANDROID
    if (!IsTreeUri(uri))
        return QString();
    const QJniObject uriObj = QJniObject::callStaticObjectMethod(
        "android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
        QJniObject::fromString(uri.trimmed()).object<jstring>());
    if (!uriObj.isValid())
        return QString();
    const QJniObject docIdObj = QJniObject::callStaticObjectMethod(
        "android/provider/DocumentsContract", "getTreeDocumentId",
        "(Landroid/net/Uri;)Ljava/lang/String;", uriObj.object<jobject>());
    if (!docIdObj.isValid())
        return QString();
    const QString docId = docIdObj.toString();
    if (docId.isEmpty())
        return QString();
    return TreeDocIdToLocalPath(docId, ExternalStorageRoot());
#else
    Q_UNUSED(uri)
    return QString();
#endif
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

void SafPicker::PickWritableDirectory(
    const std::function<void(bool, const QString &, const QString &, const QString &)> &cb)
{
    if (!cb)
        return;
#ifdef Q_OS_ANDROID
    PickTree([cb](bool ok, const QString &uri, const QString &name) {
        if (!ok) {
            cb(false, QString(), QString(), QStringLiteral("未选择目录"));
            return;
        }
        const QString path = SafPicker::LocalPathForTree(uri);
        if (path.isEmpty()) {
            cb(false, QString(), QString(), QStringLiteral("不支持的存储位置，请选择本机存储中的目录"));
            return;
        }
        auto finish = [cb, path, name]() {
            if (!QDir(path).exists()) {
                cb(false, QString(), QString(), QStringLiteral("所选目录不存在：%1").arg(path));
                return;
            }
            if (!IsAppOwnedPath(path) && !SafPicker::HasAllFilesAccess()) {
                cb(false, QString(), QString(),
                   QStringLiteral("需要授予「所有文件访问权限」才能写入该目录"));
                return;
            }
            if (!AppPaths::IsWritable(path)) {
                cb(false, QString(), QString(), QStringLiteral("所选目录不可写：%1").arg(path));
                return;
            }
            cb(true, path, name, QString());
        };
        if (!IsAppOwnedPath(path) && !SafPicker::HasAllFilesAccess()) {
            SafPicker::RequestAllFilesAccess([finish](bool granted) {
                Q_UNUSED(granted)
                finish();
            });
        } else {
            finish();
        }
    });
#else
    Q_UNUSED(cb)
#endif
}
