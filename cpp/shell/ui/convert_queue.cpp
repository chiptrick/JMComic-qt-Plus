#include "convert_queue.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageWriter>

namespace {

constexpr int kBatch = 6;   // 每个事件循环 tick 最多转几张，避免卡住界面

QString SuffixOf(const QString &path)
{
    return QFileInfo(path).suffix().toLower();
}

}  // namespace

ConvertQueue::ConvertQueue(QObject *parent) : QObject(parent)
{
    timer_.setInterval(0);
    timer_.setSingleShot(false);
    connect(&timer_, &QTimer::timeout, this, &ConvertQueue::Step);
}

QStringList ConvertQueue::TargetFormats()
{
    return {QStringLiteral("png"), QStringLiteral("webp")};
}

QStringList ConvertQueue::SourceSuffixes()
{
    return {QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png")};
}

bool ConvertQueue::IsSupportedTarget(const QString &fmt)
{
    return TargetFormats().contains(fmt.trimmed().toLower());
}

bool ConvertQueue::WriterAvailable(const QString &fmt)
{
    const QByteArray want = fmt.trimmed().toLower().toLatin1();
    const QList<QByteArray> have = QImageWriter::supportedImageFormats();
    for (const QByteArray &f : have) {
        if (f.toLower() == want)
            return true;
    }
    return false;
}

QString ConvertQueue::TargetPath(const QString &src, const QString &toFmt)
{
    const QFileInfo fi(src);
    const QString base = fi.completeBaseName();
    const QString fmt = toFmt.trimmed().toLower();
    return QDir(fi.absolutePath()).filePath(base + QLatin1Char('.') + fmt);
}

QString ConvertQueue::Enqueue(const QString &dir, const QString &toFmt)
{
    const QString fmt = toFmt.trimmed().toLower();
    if (dir.trimmed().isEmpty() || !IsSupportedTarget(fmt))
        return QString();
    QFileInfo info(dir);
    if (!info.exists() || !info.isDir())
        return QString();
    Task t;
    t.id = QStringLiteral("cv%1").arg(++seq_);
    t.dir = info.absoluteFilePath();
    t.toFmt = fmt;
    t.state = Queued;
    tasks_.append(t);
    emit Changed();
    Pump();
    return t.id;
}

int ConvertQueue::IndexOf(const QString &id) const
{
    for (int i = 0; i < tasks_.size(); ++i) {
        if (tasks_.at(i).id == id)
            return i;
    }
    return -1;
}

void ConvertQueue::Cancel(const QString &id)
{
    const int i = IndexOf(id);
    if (i < 0)
        return;
    if (tasks_[i].state != Queued && tasks_[i].state != Running)
        return;
    if (i == active_) {
        active_ = -1;
        files_.clear();
    }
    tasks_[i].state = Cancelled;
    emit Changed();
    Pump();
}

void ConvertQueue::CancelAll()
{
    for (Task &t : tasks_) {
        if (t.state == Queued || t.state == Running)
            t.state = Cancelled;
    }
    active_ = -1;
    files_.clear();
    timer_.stop();
    emit Changed();
}

void ConvertQueue::ClearFinished()
{
    QVector<Task> keep;
    for (const Task &t : tasks_) {
        if (t.state == Queued || t.state == Running)
            keep.append(t);
    }
    if (keep.size() == tasks_.size())
        return;
    tasks_ = keep;
    emit Changed();
}

bool ConvertQueue::Busy() const
{
    for (const Task &t : tasks_) {
        if (t.state == Queued || t.state == Running)
            return true;
    }
    return false;
}

bool ConvertQueue::Prepare(int index)
{
    Task &t = tasks_[index];
    QStringList filters;
    for (const QString &s : SourceSuffixes())
        filters << QStringLiteral("*.") + s;
    const QStringList names = QDir(t.dir).entryList(filters, QDir::Files, QDir::Name);
    files_.clear();
    for (const QString &n : names) {
        // 同格式不转（png→png 没有意义，还多占一份磁盘）
        if (SuffixOf(n) == t.toFmt)
            continue;
        files_ << QDir(t.dir).filePath(n);
    }
    t.total = files_.size();
    t.done = 0;
    t.failed = 0;
    t.error.clear();
    if (files_.isEmpty()) {
        t.state = Failed;
        t.error = QStringLiteral("目录里没有可转换的图片");
        files_.clear();
        emit Changed();
        emit TaskFinished(t.id, false, t.error);
        return false;
    }
    if (!WriterAvailable(t.toFmt)) {
        t.state = Failed;
        t.error = QStringLiteral("当前环境不支持写出 %1 格式").arg(t.toFmt);
        files_.clear();
        emit Changed();
        emit TaskFinished(t.id, false, t.error);
        return false;
    }
    t.state = Running;
    emit Changed();
    return true;
}

void ConvertQueue::Pump()
{
    if (active_ >= 0)
        return;
    for (int i = 0; i < tasks_.size(); ++i) {
        if (tasks_.at(i).state != Queued)
            continue;
        if (!Prepare(i))
            continue;   // 这个任务直接失败了，看下一个
        active_ = i;
        if (!timer_.isActive())
            timer_.start();
        return;
    }
    timer_.stop();
}

void ConvertQueue::Step()
{
    if (active_ < 0 || active_ >= tasks_.size()) {
        active_ = -1;
        timer_.stop();
        Pump();
        return;
    }
    for (int n = 0; n < kBatch && !files_.isEmpty(); ++n) {
        const QString src = files_.takeFirst();
        QString err;
        if (ConvertOne(src, tasks_.at(active_).toFmt, &err)) {
            ++tasks_[active_].done;
        } else {
            ++tasks_[active_].failed;
            if (tasks_.at(active_).error.isEmpty())
                tasks_[active_].error = QStringLiteral("%1：%2").arg(QFileInfo(src).fileName(), err);
        }
    }
    emit Changed();
    if (files_.isEmpty())
        Finish(active_);
}

void ConvertQueue::Finish(int index)
{
    if (index < 0 || index >= tasks_.size())
        return;
    Task &t = tasks_[index];
    const bool ok = t.failed == 0;
    t.state = ok ? Done : Failed;
    if (!ok && t.error.isEmpty())
        t.error = QStringLiteral("%1 张转换失败").arg(t.failed);
    active_ = -1;
    files_.clear();
    emit Changed();
    emit TaskFinished(t.id, ok,
                      ok ? QStringLiteral("%1 转换完成（%2 张）").arg(t.toFmt).arg(t.done)
                         : t.error);
    Pump();
}

bool ConvertQueue::ConvertOne(const QString &src, const QString &toFmt, QString *err)
{
    QImage img;
    if (!img.load(src)) {
        if (err)
            *err = QStringLiteral("图片解码失败");
        return false;
    }
    const QString target = TargetPath(src, toFmt);
    if (QFileInfo::exists(target)) {
        // 不覆盖：用户目录里可能已经有同名文件，覆盖等于静默毁数据
        if (err)
            *err = QStringLiteral("目标文件已存在，未覆盖");
        return false;
    }
    const QString part = target + QStringLiteral(".part");
    QFile::remove(part);
    {
        QImageWriter w(part, toFmt.toLatin1());
        if (toFmt == QLatin1String("webp"))
            w.setQuality(90);
        if (!w.write(img)) {
            QFile::remove(part);
            if (err)
                *err = w.errorString().isEmpty() ? QStringLiteral("写出失败") : w.errorString();
            return false;
        }
    }
    if (!QFile::rename(part, target)) {
        QFile::remove(part);
        if (err)
            *err = QStringLiteral("改名失败");
        return false;
    }
    // 新图已经落盘才删原图：任何一步失败都不会出现「两张都没有」
    if (!QFile::remove(src)) {
        if (err)
            *err = QStringLiteral("原图删除失败（已保留新旧两份）");
        return false;
    }
    return true;
}

void ConvertQueue::ProcessAll()
{
    timer_.stop();
    int guard = 0;
    while (Busy() && guard++ < 100000) {
        if (active_ < 0)
            Pump();
        if (active_ < 0)
            break;
        Step();
    }
}
