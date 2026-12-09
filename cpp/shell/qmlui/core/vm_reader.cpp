#include "vm_reader.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QDateTime>
#include <QFileInfo>
#include <QStandardPaths>

#include "app_paths.h"
#include "historystore.h"
#include "appcontext.h"
#include "page_loader.h"

namespace {

QString PrefIniPath()
{
    const QString p = AppPaths::ConfigFile(QStringLiteral("ui.ini"));
    if (!p.isEmpty())
        return p;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QCoreApplication::applicationDirPath();
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("ui.ini"));
}

}  // namespace

ReaderVm &ReaderVm::I()
{
    static ReaderVm vm;
    return vm;
}

ReaderVm::ReaderVm()
{
    LoadPrefs();
    Wire();
}

void ReaderVm::LoadPrefs()
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    mode_ = qBound(0, s.value(QStringLiteral("reader/mode"), 1).toInt(), 8);
    zoom_ = qBound(20, s.value(QStringLiteral("reader/zoom"), 100).toInt(), 500);
    autoSr_ = s.value(QStringLiteral("reader/autoSr"), false).toBool();
    turnMs_ = qBound(500, s.value(QStringLiteral("reader/turnMs"), 5000).toInt(), 120000);
    scrollStep_ = qBound(1, s.value(QStringLiteral("reader/scrollStep"), 20).toInt(), 400);
    scrollMs_ = qBound(16, s.value(QStringLiteral("reader/scrollMs"), 100).toInt(), 2000);
}

void ReaderVm::SavePref(const QString &key, const QVariant &value)
{
    QSettings s(PrefIniPath(), QSettings::IniFormat);
    s.setValue(key, value);
}

void ReaderVm::Wire()
{
    PageLoader *loader = AppContext::I().pages();
    if (!loader)
        return;

    connect(loader, &PageLoader::Progress, this, [this](int done, int total) {
        done_ = done;
        total_ = total;
        emit stateChanged();
    });

    connect(loader, &PageLoader::PageReady, this, [this](int index, int total, const QString &path) {
        total_ = total;
        if (pages_.size() < total)
            pages_.resize(total);
        pages_[index] = path;
        done_ += 1;
        emit pagesChanged();
        emit stateChanged();
    });

    connect(loader, &PageLoader::Finished, this,
            [this](bool ok, const QString &, const QStringList &files, const QString &err) {
                loading_ = false;
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                pages_ = files;
                total_ = int(files.size());
                emit pagesChanged();
                emit stateChanged();
            });
}

void ReaderVm::open(const QString &chapterId, const QString &label)
{
    if (chapterId.isEmpty())
        return;
    chapterId_ = chapterId;
    label_ = label;
    pages_.clear();
    total_ = 0;
    done_ = 0;
    error_.clear();
    loading_ = true;
    emit pagesChanged();
    emit stateChanged();
    AppContext::I().pages()->Load(chapterId, label);
}

void ReaderVm::openLocal(const QString &dir)
{
    QDir d(dir);
    QStringList files;
    const QStringList names = d.entryList(QDir::Files, QDir::Name);
    for (const QString &n : names) {
        const QString ext = QFileInfo(n).suffix().toLower();
        if (ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")
            || ext == QLatin1String("png") || ext == QLatin1String("webp")
            || ext == QLatin1String("bmp") || ext == QLatin1String("gif"))
            files << d.filePath(n);
    }
    chapterId_.clear();
    label_ = QFileInfo(dir).fileName();
    pages_ = files;
    total_ = int(files.size());
    done_ = total_;
    error_ = files.isEmpty() ? QStringLiteral("这个目录里没有可读的图片") : QString();
    loading_ = false;
    emit pagesChanged();
    emit stateChanged();
}

void ReaderVm::recordRead(const QString &albumId, const QString &albumTitle,
                          const QString &chapterId, const QString &chapterName)
{
    if (chapterId.isEmpty())
        return;
    ReadRecord r;
    r.albumId = albumId;
    r.albumTitle = albumTitle;
    r.chapterId = chapterId;
    r.chapterName = chapterName;
    r.at = QDateTime::currentSecsSinceEpoch();
    HistoryStore::I().add(r);
}

void ReaderVm::close()
{
    AppContext::I().pages()->Cancel();
    loading_ = false;
    emit stateChanged();
}

void ReaderVm::setMode(int m)
{
    m = qBound(0, m, 8);
    if (m == mode_)
        return;
    mode_ = m;
    SavePref(QStringLiteral("reader/mode"), m);
    emit prefsChanged();
}

void ReaderVm::setZoom(int percent)
{
    percent = qBound(20, percent, 500);
    if (percent == zoom_)
        return;
    zoom_ = percent;
    SavePref(QStringLiteral("reader/zoom"), percent);
    emit prefsChanged();
}

void ReaderVm::setAutoSr(bool on)
{
    if (on == autoSr_)
        return;
    autoSr_ = on;
    SavePref(QStringLiteral("reader/autoSr"), on);
    emit prefsChanged();
}

void ReaderVm::setTurnMs(int ms)
{
    ms = qBound(500, ms, 120000);
    if (ms == turnMs_)
        return;
    turnMs_ = ms;
    SavePref(QStringLiteral("reader/turnMs"), ms);
    emit prefsChanged();
}

void ReaderVm::setScrollStep(int px)
{
    px = qBound(1, px, 400);
    if (px == scrollStep_)
        return;
    scrollStep_ = px;
    SavePref(QStringLiteral("reader/scrollStep"), px);
    emit prefsChanged();
}

void ReaderVm::setScrollMs(int ms)
{
    ms = qBound(16, ms, 2000);
    if (ms == scrollMs_)
        return;
    scrollMs_ = ms;
    SavePref(QStringLiteral("reader/scrollMs"), ms);
    emit prefsChanged();
}
