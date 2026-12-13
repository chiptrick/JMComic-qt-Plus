#include "ui_log.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QStandardPaths>
#include <QTextStream>
#include <QVector>

#include <cstdio>

#ifdef Q_OS_ANDROID
#include <android/log.h>
#endif

namespace {

QMutex g_mutex;
QString g_path;
int g_level = 0;                    // 0=warn 1=info 2=debug
QVector<QString> g_tail;            // 环形缓冲（满了丢最旧）
constexpr int kTailMax = 500;

const char *LevelChar(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:    return "D";
    case QtInfoMsg:     return "I";
    case QtWarningMsg:  return "W";
    case QtCriticalMsg: return "E";
    case QtFatalMsg:    return "F";
    }
    return "?";
}

// 消息自身属于哪一档：debug=2 / info=1 / 其余=0
int LevelOf(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg: return 2;
    case QtInfoMsg:  return 1;
    default:         return 0;
    }
}

QString FormatLine(QtMsgType type, const QString &msg)
{
    return QStringLiteral("%1 %2 %3")
        .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
             QString::fromLatin1(LevelChar(type)), msg);
}

void Handler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    // fatal 永远要处理（下面要 abort）；其余按等级过滤
    if (type != QtFatalMsg && LevelOf(type) > g_level)
        return;
    const QString line = FormatLine(type, msg);
    {
        QMutexLocker lock(&g_mutex);
        g_tail.append(line);
        if (g_tail.size() > kTailMax)
            g_tail.remove(0, g_tail.size() - kTailMax);
#ifndef Q_OS_ANDROID
        if (!g_path.isEmpty()) {
            QFile f(g_path);
            if (f.open(QIODevice::Append | QIODevice::Text)) {
                f.write(line.toUtf8() + '\n');
                f.close();
            }
        }
#endif
    }
#ifdef Q_OS_ANDROID
    // Android：直接进 logcat（tag=jmcomic），与 Qt 默认行为一致但带统一前缀
    __android_log_print(type == QtFatalMsg ? ANDROID_LOG_FATAL
                                           : (type == QtWarningMsg ? ANDROID_LOG_WARN
                                                                   : ANDROID_LOG_INFO),
                        "jmcomic", "%s", qPrintable(msg));
#else
    {
        const QByteArray bytes = line.toUtf8() + '\n';
        std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stderr);
        std::fflush(stderr);
    }
#endif
    if (type == QtFatalMsg)
        abort();
}

}  // namespace

namespace JmLog {

void Init()
{
    static bool installed = false;
    if (installed)
        return;
    installed = true;

#ifndef Q_OS_ANDROID
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    dir = QDir(dir).filePath(QStringLiteral("logs"));
    QDir().mkpath(dir);
    g_path = QDir(dir).filePath(
        QStringLiteral("ui-%1.log").arg(QDate::currentDate().toString(QStringLiteral("yyyyMMdd"))));
#endif
    qInstallMessageHandler(Handler);
}

QString Path()
{
    return g_path;
}

void SetLevel(int level)
{
    g_level = qBound(0, level, 2);
}

int Level()
{
    return g_level;
}

void SetLevelByName(const QString &name)
{
    const QString n = name.trimmed().toLower();
    if (n == QLatin1String("debug"))
        SetLevel(2);
    else if (n == QLatin1String("info"))
        SetLevel(1);
    else
        SetLevel(0);
}

QString LevelName()
{
    switch (g_level) {
    case 2:  return QStringLiteral("debug");
    case 1:  return QStringLiteral("info");
    default: return QStringLiteral("warn");
    }
}

QStringList Tail(int maxLines)
{
    QMutexLocker lock(&g_mutex);
    if (maxLines <= 0 || g_tail.isEmpty())
        return {};
    const int n = qMin(maxLines, int(g_tail.size()));
    QStringList out;
    out.reserve(n);
    for (int i = int(g_tail.size()) - n; i < g_tail.size(); ++i)
        out << g_tail.at(i);
    return out;
}

void ClearTail()
{
    QMutexLocker lock(&g_mutex);
    g_tail.clear();
}

}  // namespace JmLog
