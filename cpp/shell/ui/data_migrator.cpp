#include "data_migrator.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStringConverter>
#include <QStringList>
#include <QTemporaryFile>
#include <QVariant>

#include <memory>

#include "app_paths.h"
#include "config_lock.h"
#include "session.h"

namespace {

// ---- 编码识别/解码：QSettings 的 INI 解析器不识别 UTF-16/32 BOM ----
// 实测（Qt 6.12）：带 FF FE 的 ui.ini 会被 QSettings 按单字节读成一堆带 '\0'
// 的乱码键并报 FormatError。不处理的话升级时会把这份文件当"损坏"隔离掉，
// 用户配置（甚至登录态）全部丢失。所以先按 BOM 解码成文本，再统一写回 UTF-8。
enum class IniEncoding { Plain, Utf16Le, Utf16Be, Utf32Le, Utf32Be };

IniEncoding DetectEncoding(const QByteArray &raw)
{
    const auto byte = [&raw](qsizetype i) {
        return static_cast<unsigned char>(raw.at(i));
    };
    if (raw.size() >= 4) {
        if (byte(0) == 0xFF && byte(1) == 0xFE && byte(2) == 0x00 && byte(3) == 0x00)
            return IniEncoding::Utf32Le;
        if (byte(0) == 0x00 && byte(1) == 0x00 && byte(2) == 0xFE && byte(3) == 0xFF)
            return IniEncoding::Utf32Be;
    }
    if (raw.size() >= 2) {
        if (byte(0) == 0xFF && byte(1) == 0xFE)
            return IniEncoding::Utf16Le;
        if (byte(0) == 0xFE && byte(1) == 0xFF)
            return IniEncoding::Utf16Be;
    }
    return IniEncoding::Plain;
}

bool ReadAllBytes(const QString &path, QByteArray *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    *out = f.readAll();
    return true;
}

bool WriteBytesAtomic(const QString &path, const QByteArray &bytes)
{
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    if (!bytes.isEmpty() && out.write(bytes) != bytes.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

// 把 ini 原始字节变成可落盘的 UTF-8：非 BOM 原样返回；UTF-16/32 BOM 解码后
// 重编码为 UTF-8。解码失败（截断成奇数长度/非法代理对）返回 false。
bool DecodeIniBytes(const QByteArray &raw, QByteArray *utf8Out)
{
    const IniEncoding enc = DetectEncoding(raw);
    if (enc == IniEncoding::Plain) {
        *utf8Out = raw;
        return true;
    }
    int bomLen = 2;
    QStringConverter::Encoding codec = QStringConverter::Utf16LE;
    switch (enc) {
    case IniEncoding::Utf16Le:
        bomLen = 2;
        codec = QStringConverter::Utf16LE;
        break;
    case IniEncoding::Utf16Be:
        bomLen = 2;
        codec = QStringConverter::Utf16BE;
        break;
    case IniEncoding::Utf32Le:
        bomLen = 4;
        codec = QStringConverter::Utf32LE;
        break;
    case IniEncoding::Utf32Be:
        bomLen = 4;
        codec = QStringConverter::Utf32BE;
        break;
    case IniEncoding::Plain:
        break;
    }
    const QByteArray body = raw.mid(bomLen);
    // QStringDecoder 对截断的尾字节不置 hasError：先按编码单元长度自己拦一道
    //（半截写入的 UTF-16 文件往往就是奇数长度）。
    if (bomLen == 2 && (body.size() % 2) != 0)
        return false;
    if (bomLen == 4 && (body.size() % 4) != 0)
        return false;
    QStringDecoder dec(codec);
    const QString text = dec.decode(body);
    if (dec.hasError())
        return false;
    *utf8Out = text.toUtf8();
    return true;
}

// 用临时文件让 QSettings 解析一段 UTF-8 INI 字节（与读原文件完全同一条解析
// 路径）：必须解析成功且至少有一个键，纯注释/半截成零键的文件都不算可用配置。
bool ParsesUtf8Bytes(const QByteArray &utf8)
{
    QTemporaryFile tmp(QDir(QDir::tempPath())
                           .filePath(QStringLiteral("jm-ini-probe-XXXXXX")));
    if (!tmp.open())
        return false;
    if (tmp.write(utf8) != utf8.size())
        return false;
    tmp.close();
    QSettings probe(tmp.fileName(), QSettings::IniFormat);
    const auto keys = probe.allKeys();
    return probe.status() == QSettings::NoError && !keys.isEmpty();
}

// 与 SessionStore::Load 的 usable() 同一判据：文件存在、能解析、有内容。
// 判据三条：文件不存在=false；解析报错=false；非空文件却解析出零个键=false
//（半截写入/二进制垃圾的典型形态，QSettings 对它们是"静默读成空配置"）。
// 空文件=true（新装机的合法空配置）。UTF-16/32 BOM 文件先解码再按同一判据。
bool Parses(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QFileInfo fi(path);
    if (!fi.exists() || fi.isDir())
        return false;
    if (fi.size() == 0)
        return true;
    QByteArray raw;
    if (!ReadAllBytes(path, &raw))
        return false;
    if (raw.isEmpty())
        return true;
    if (DetectEncoding(raw) != IniEncoding::Plain) {
        QByteArray utf8;
        if (!DecodeIniBytes(raw, &utf8))
            return false;
        if (utf8.isEmpty())
            return true;   // 只有 BOM 的 UTF-16 文件等价于空配置
        return ParsesUtf8Bytes(utf8);
    }
    QSettings probe(path, QSettings::IniFormat);
    const auto keys = probe.allKeys();   // 触发解析
    return probe.status() == QSettings::NoError && !keys.isEmpty();
}

QString NowTag()
{
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz"));
}

bool CopyFileKeepExisting(const QString &src, const QString &dst)
{
    if (!QFileInfo::exists(src))
        return false;
    if (QFileInfo::exists(dst))
        return true;   // 备份目录不覆盖：保留第一次备份的原始字节
    QDir().mkpath(QFileInfo(dst).absolutePath());
    return QFile::copy(src, dst);
}

QString SessionIniPath()
{
    // SessionStore::Path() 与 Save()/Load() 用同一解析（含 JM_SESSION_FILE 覆盖），
    // 迁移器操作的文件与应用实际读写的文件保证一致。
    return SessionStore::Path();
}

QString UiIniPath()
{
    return AppPaths::ConfigFile(QStringLiteral("ui.ini"));
}

// 文件是否带需要转码的 UTF-16/32 BOM（只读文件头 4 字节）。
bool HasBomEncoding(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QFileInfo fi(path);
    if (!fi.exists() || fi.isDir())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    return DetectEncoding(f.read(4)) != IniEncoding::Plain;
}

// 把 UTF-16/32 BOM 的 ini 规范化成 UTF-8（内容原样保留）。
// 返回 false=解码或写盘失败（文件保持原样，调用方不得继续迁移）。
bool NormalizeEncoding(const QString &iniPath, bool *changed)
{
    *changed = false;
    if (iniPath.isEmpty())
        return true;
    const QFileInfo fi(iniPath);
    if (!fi.exists() || fi.isDir())
        return true;
    QByteArray raw;
    if (!ReadAllBytes(iniPath, &raw))
        return false;
    if (DetectEncoding(raw) == IniEncoding::Plain)
        return true;
    QByteArray utf8;
    if (!DecodeIniBytes(raw, &utf8)) {
        qWarning("migrate: UTF-16/32 解码失败，保持原样 %s", qPrintable(iniPath));
        return false;
    }
    if (!WriteBytesAtomic(iniPath, utf8)) {
        qWarning("migrate: UTF-16/32 -> UTF-8 写入失败 %s", qPrintable(iniPath));
        return false;
    }
    *changed = true;
    qWarning("migrate: 编码规范化 UTF-16/32 -> UTF-8 %s（%d -> %d 字节）",
             qPrintable(iniPath), int(raw.size()), int(utf8.size()));
    return true;
}

int SchemaVersionFromUtf8Bytes(const QByteArray &utf8)
{
    QTemporaryFile tmp(QDir(QDir::tempPath())
                           .filePath(QStringLiteral("jm-ini-probe-XXXXXX")));
    if (!tmp.open() || tmp.write(utf8) != utf8.size())
        return 1;
    tmp.close();
    QSettings s(tmp.fileName(), QSettings::IniFormat);
    if (s.status() != QSettings::NoError)
        return 1;
    bool ok = false;
    const int v = s.value(QStringLiteral("meta/schemaVersion"), 1).toInt(&ok);
    return (ok && v > 0) ? v : 1;
}

}  // namespace

namespace DataMigrator {

void RollingBackup(const QString &iniPath)
{
    if (iniPath.isEmpty() || !QFileInfo::exists(iniPath))
        return;
    // 只有主文件解析通过才覆盖备份：绝不把坏文件滚到好备份上。
    if (!Parses(iniPath))
        return;
    const QString bak = iniPath + QStringLiteral(".bak");
    QFile::remove(bak);
    if (!QFile::copy(iniPath, bak))
        qWarning("migrate: 滚动备份失败 %s -> %s", qPrintable(iniPath), qPrintable(bak));
}

QString QuarantineIfBroken(const QString &iniPath)
{
    QString log;
    if (iniPath.isEmpty() || !QFileInfo::exists(iniPath))
        return log;
    if (Parses(iniPath))
        return log;

    const QString corrupt = iniPath + QStringLiteral(".corrupt-") + NowTag();
    if (!QFile::rename(iniPath, corrupt)) {
        qWarning("migrate: %s 解析失败且无法隔离（rename 失败），保持原样",
                 qPrintable(iniPath));
        return log;
    }
    log += QStringLiteral("migrate: 损坏隔离 %1 -> %2\n")
               .arg(QFileInfo(iniPath).fileName(), QFileInfo(corrupt).fileName());

    const QString bak = iniPath + QStringLiteral(".bak");
    if (Parses(bak)) {
        if (QFile::copy(bak, iniPath)) {
            log += QStringLiteral("migrate: 已从备份恢复 %1\n").arg(QFileInfo(bak).fileName());
        } else {
            qWarning("migrate: 从备份恢复失败 %s", qPrintable(bak));
        }
    } else {
        // .bak 也坏（或不存在）：坏的 .bak 同样改名隔离保留现场，避免它继续
        // 留在原处看着像"可用备份"，也避免以后被误当成恢复来源。
        if (QFileInfo(bak).isFile()) {
            const QString bakCorrupt = bak + QStringLiteral(".corrupt-") + NowTag();
            if (QFile::rename(bak, bakCorrupt)) {
                log += QStringLiteral("migrate: 损坏隔离 %1 -> %2\n")
                           .arg(QFileInfo(bak).fileName(),
                                QFileInfo(bakCorrupt).fileName());
            } else {
                qWarning("migrate: 备份也损坏且无法隔离 %s（保持原样）", qPrintable(bak));
            }
        }
        log += QStringLiteral("migrate: 无可用备份，%1 按空配置处理\n")
                   .arg(QFileInfo(iniPath).fileName());
    }
    return log;
}

int SchemaVersion()
{
    const QString ini = UiIniPath();
    if (ini.isEmpty())
        return 1;
    const QFileInfo fi(ini);
    if (!fi.exists() || fi.isDir())
        return 1;
    QByteArray raw;
    if (!ReadAllBytes(ini, &raw) || raw.isEmpty())
        return 1;
    if (DetectEncoding(raw) != IniEncoding::Plain) {
        QByteArray utf8;
        if (!DecodeIniBytes(raw, &utf8) || utf8.isEmpty())
            return 1;
        return SchemaVersionFromUtf8Bytes(utf8);
    }
    QSettings s(ini, QSettings::IniFormat);
    bool ok = false;
    const int v = s.value(QStringLiteral("meta/schemaVersion"), 1).toInt(&ok);
    return (ok && v > 0) ? v : 1;
}

namespace {

// v1 -> v2（0.95 及更早没有 schemaVersion，一律视为 v1）。
// 目前唯一的键级差异：proxy/http3（旧）与 proxy/http3On（新）双写已由
// ProxyConfig::Save 保持，这里只兜底"旧版本只写了旧键"的场景。
// 后续键改名/目录搬迁都追加 v<n>->v<n+1> 步骤，不要改写旧步骤。
// session.ini 的 v1 缺 uid/signedToday 属于合法旧数据：SessionStore::Load 的
// 缺省值语义已经是"缺则 0/false"，不需要搬键。
bool MigrateV1ToV2(QSettings &ui)
{
    if (ui.contains(QStringLiteral("proxy/http3")) &&
        !ui.contains(QStringLiteral("proxy/http3On")))
        ui.setValue(QStringLiteral("proxy/http3On"),
                    ui.value(QStringLiteral("proxy/http3")));
    return true;
}

}  // namespace

void Run()
{
    const QString uiIni = UiIniPath();
    const QString sessionIni = SessionIniPath();
    if (uiIni.isEmpty() && sessionIni.isEmpty()) {
        qWarning("migrate: 没有可写的配置目录，跳过迁移检查");
        return;
    }

    // 0) 写锁：迁移会改名/重写 ui.ini，必须先独占与 UiPrefs 等写入口同一把锁。
    //    拿不到锁最多等 kLockTimeoutMs，然后本次整体跳过、文件原样不动，
    //    下次启动重试——绝不"没锁也照写"。
    std::unique_ptr<ConfigLock::Guard> uiLock;
    if (!uiIni.isEmpty()) {
        uiLock = std::make_unique<ConfigLock::Guard>(uiIni);
        if (!uiLock->isLocked()) {
            qWarning("migrate: 写入锁被占用或获取失败，跳过本次迁移检查（下次启动重试）");
            return;
        }
    }

    // 1) 损坏隔离（在备份之前：坏文件不进备份，恢复出来的好文件才值得备）
    const QString q1 = QuarantineIfBroken(uiIni);
    const QString q2 = QuarantineIfBroken(sessionIni);
    if (!q1.isEmpty())
        qWarning("%s", q1.trimmed().toUtf8().constData());
    if (!q2.isEmpty())
        qWarning("%s", q2.trimmed().toUtf8().constData());

    // 2) 全新安装：两份配置都不存在，无迁移可言，也不写 schema（等首次 Save 自然生成）
    if (!QFileInfo::exists(uiIni) && !QFileInfo::exists(sessionIni))
        return;

    const int from = SchemaVersion();
    if (from > kCurrentSchema) {
        qWarning("migrate: 配置 schema=%d 高于本程序支持的 %d（降级运行），不做迁移",
                 from, kCurrentSchema);
        return;
    }
    // 带 UTF-16/32 BOM 的旧配置：即使 schema 已是当前版本，也需要做一次
    // 编码规范化（否则 QSettings 读到的全是乱码键）。
    const bool encodingDirty = HasBomEncoding(uiIni) || HasBomEncoding(sessionIni);
    if (from == kCurrentSchema && !encodingDirty)
        return;

    // 3) 升级前备份：原始字节（含 UTF-16 BOM 原样）进 backup/v<from>/，成功与否都不动原文件
    const QString backupDir =
        QDir(AppPaths::ConfigDir()).filePath(QStringLiteral("backup/v%1").arg(from));
    int copied = 0;
    for (const QString &name : {QStringLiteral("ui.ini"), QStringLiteral("session.ini")}) {
        const QString p = (name == QStringLiteral("ui.ini")) ? uiIni : sessionIni;
        if (CopyFileKeepExisting(p, QDir(backupDir).filePath(name)))
            ++copied;
        const QString bak = p + QStringLiteral(".bak");
        if (CopyFileKeepExisting(bak, QDir(backupDir).filePath(name + QStringLiteral(".bak"))))
            ++copied;
    }
    qWarning("migrate: 升级备份 schema=%d -> %s（%d 个文件）", from, qPrintable(backupDir),
             copied);

    // 4) 编码规范化：QSettings 无法正确读取 UTF-16/32 BOM，先统一成 UTF-8；
    //    失败则不继续（不提升 schemaVersion），下次启动重试。
    bool encOk = true;
    bool uiEncChanged = false;
    bool sessionEncChanged = false;
    if (!NormalizeEncoding(uiIni, &uiEncChanged))
        encOk = false;
    if (!NormalizeEncoding(sessionIni, &sessionEncChanged))
        encOk = false;
    if (!encOk) {
        qWarning("migrate: 编码规范化失败，schema 保持 v%d（下次启动重试）", from);
        return;
    }
    if (from == kCurrentSchema) {
        if (uiEncChanged || sessionEncChanged)
            qWarning("migrate: 编码规范化完成（schema=%d 已是当前版本）", from);
        return;
    }

    // 5) 顺序执行迁移步骤；任一步失败不提升版本号，下次启动重试
    bool ok = true;
    int to = from;
    {
        QSettings ui(uiIni, QSettings::IniFormat);
        if (from <= 1 && kCurrentSchema >= 2) {
            if (MigrateV1ToV2(ui)) {
                to = 2;
            } else {
                ok = false;
            }
        }
        // v2->v3 ... 在这里追加
        if (ok) {
            ui.setValue(QStringLiteral("meta/schemaVersion"), to);
            ui.setValue(QStringLiteral("meta/lastWriteVersion"),
                        QCoreApplication::applicationVersion());
            ui.sync();
            if (ui.status() != QSettings::NoError) {
                qWarning("migrate: 写入 schemaVersion 失败 status=%d（下次启动重试）",
                         int(ui.status()));
                ok = false;
            }
        }
    }
    if (ok)
        qWarning("migrate: v%d->v%d 完成", from, to);
    else
        qWarning("migrate: v%d->v%d 失败，下次启动重试", from, to);
}

QString ExportData(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return QStringLiteral("目标目录为空");
    QDir out(dirPath);
    if (!out.exists() && !QDir().mkpath(dirPath))
        return QStringLiteral("无法创建目录 ") + dirPath;

    QStringList copied, missing;
    for (const QString &name :
         {QStringLiteral("session.ini"), QStringLiteral("ui.ini")}) {
        const QString p = (name == QStringLiteral("ui.ini")) ? UiIniPath() : SessionIniPath();
        if (p.isEmpty() || !QFileInfo::exists(p)) {
            missing << name;
            continue;
        }
        if (!QFile::copy(p, out.filePath(name)))
            return QStringLiteral("复制失败: ") + p;
        copied << name;
        const QString bak = p + QStringLiteral(".bak");
        if (QFileInfo::exists(bak) && !QFile::copy(bak, out.filePath(name + QStringLiteral(".bak"))))
            return QStringLiteral("复制失败: ") + bak;
    }
    if (copied.isEmpty())
        return QStringLiteral("没有可导出的配置文件（%1 / %2 均不存在）")
            .arg(QStringLiteral("session.ini"), QStringLiteral("ui.ini"));
    qWarning("export-data: ok %s（缺失: %s）",
             copied.join(QLatin1Char(',')).toUtf8().constData(),
             missing.isEmpty() ? QStringLiteral("-").toUtf8().constData()
                               : missing.join(QLatin1Char(',')).toUtf8().constData());
    return QString();
}

QString ImportData(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return QStringLiteral("来源目录为空");
    QDir in(dirPath);
    if (!in.exists())
        return QStringLiteral("目录不存在: ") + dirPath;

    bool any = false;
    for (const QString &name :
         {QStringLiteral("session.ini"), QStringLiteral("ui.ini")}) {
        const QString src = in.filePath(name);
        if (!QFileInfo::exists(src))
            continue;
        const QString dst = (name == QStringLiteral("ui.ini")) ? UiIniPath() : SessionIniPath();
        if (dst.isEmpty())
            return QStringLiteral("配置目录不可写，无法导入 ") + name;
        // 先把来源读进内存：**绝不能**先删目标再拷贝。
        // 旧实现是 remove(dst) -> copy(src, dst) 两步；只要 copy 失败（来源不可读、
        // 权限不足、跨分区、磁盘满），目标文件就已经被删掉且不会恢复 ——
        // 真机实测过这个后果：一次失败的导入直接把 session.ini 抹成了不存在，
        // 靠 .bak 才救回来。导入必须是"要么原样不动、要么原子替换"。
        QFile in(src);
        if (!in.open(QIODevice::ReadOnly)) {
            // 来源不可读时直接放弃，目标保持原样
            qWarning("import-data: 来源不可读 %s（目标保持不变）", qPrintable(src));
            continue;
        }
        const QByteArray payload = in.readAll();
        in.close();
        // UTF-16/32 BOM 的来源先解码成 UTF-8（校验也基于解码后的内容：
        // 截断的 UTF-16 会在这里解码失败）；非 BOM 来源原样保留。
        QByteArray writeBytes;
        if (!DecodeIniBytes(payload, &writeBytes)) {
            qWarning("import-data: 来源解码失败 %s（目标保持不变）", qPrintable(src));
            continue;
        }
        if (writeBytes.isEmpty()) {
            qWarning("import-data: 来源为空 %s（目标保持不变）", qPrintable(src));
            continue;
        }
        // 半截/截断/垃圾文件不得覆盖现有可用配置：先按 QSettings 的同一判据
        // 验证能解析出键；不通过就跳过，目标与 .bak 都保持原样。
        if (!ParsesUtf8Bytes(writeBytes)) {
            qWarning("import-data: 来源不是可解析的配置 %s（目标保持不变）", qPrintable(src));
            continue;
        }
        // 与 UiPrefs 等写入口互斥：拿不到写锁（最多等 kLockTimeoutMs）就放弃
        // 这个文件，绝不在锁外覆盖另一实例正在写的配置。
        ConfigLock::Guard dstLock(dst);
        if (!dstLock.isLocked()) {
            qWarning("import-data: 写入锁被占用，跳过 %s（目标保持不变）", qPrintable(name));
            continue;
        }
        // 导入前的现场滚动进 .bak：导入内容不合意时还能退回
        RollingBackup(dst);
        // QSaveFile：写临时文件 + 原子 rename。中途失败不会留下半个文件，
        // 也不会先把现有配置删掉。
        QSaveFile out(dst);
        if (!out.open(QIODevice::WriteOnly)) {
            qWarning("import-data: 无法写入 %s（目标保持不变）", qPrintable(dst));
            continue;
        }
        out.write(writeBytes);
        if (!out.commit()) {
            qWarning("import-data: 提交失败 %s（目标保持不变）", qPrintable(dst));
            continue;
        }
        any = true;
        qWarning("import-data: %s -> %s (%d bytes)", qPrintable(src), qPrintable(dst),
                 int(writeBytes.size()));
    }
    if (!any)
        return QStringLiteral("目录里没有 session.ini / ui.ini: ") + dirPath;
    return QString();
}

}  // namespace DataMigrator
