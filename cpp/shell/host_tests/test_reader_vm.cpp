// ============================================================================
// 测试目标
//   ReaderVm 本轮新增的行为（P0-8 + P1-11/13/14），不触网：
//     * P0-8 openLocalMany / jumpToLocalChapter —— 本地「全部阅读」按章拼接与切章
//     * P1-11 brightness / nightFilter —— 亮度与夜间滤镜的夹紧与落盘
//     * P1-13 copyImage / saveImage —— 复制到剪贴板 / 另存到下载根 saved/
//     * P1-14 chapters / openChapterAt / openPrevChapter / openNextChapter
//       —— 跨章节连续阅读（数据来自 /chapter 的 series 字段）
//
// 驱动方式
//   * 本地阅读：直接在临时目录里造出真实的图片文件，走 openLocal / openLocalMany
//     的真实扫盘路径。
//   * 章节列表：emit JmApi::ChapterReady 喂 series（与 PageLoader 收到的是
//     同一个信号），验证章节列表的构建与当前章定位。
//   * D-07 在线章节/换章：本地 TLS 夹具跑在 127.0.0.1（自签证书已加入默认 CA），
//     走真实 JmApi::FetchChapter（token + AES 解密 + ParseChapterPayload）与
//     PageLoader 的真实 QNAM 页图下载；不触外网。既有本地用例里 r.open(...) 产生
//     的 /chapter 请求也落在这个夹具上（默认 0 图响应），排空时快速收口。
//
// 覆盖场景
//   正常：RDR-N01 openLocalMany 按章拼接（页序 = 章序 × 章内文件名序）/ RDR-N02
//         jumpToLocalChapter 返回起始页 / RDR-N03 当前页反推所属章节 / RDR-N04
//         亮度落盘与读回 / RDR-N05 夜间滤镜落盘 / RDR-N06 章节列表构建与当前章
//         定位 / RDR-N07 上一章 / 下一章 / RDR-N08 saveImage 成功 / RDR-N09
//         copyImage 成功 / RDR-N10 openLocal 扫盘
//   极端：RDR-E01 openLocalMany 全是空目录 / RDR-E02 openLocalMany 目录不存在 /
//         RDR-E03 openLocalMany 入参格式错误 / RDR-E04 jumpToLocalChapter 越界
//         返回 -1 / RDR-E05 亮度越界夹紧（0 / 负数 / 超大）/ RDR-E06 非图片
//         文件被忽略 / RDR-E07 saveImage 越界 / 源文件不存在 / 目标已存在 /
//         RDR-E08 copyImage 越界 / 非图片文件 / RDR-E09 章节 series 为空 /
//         series 缺当前章 / RDR-E10 openNextChapter 在章节列表未就绪时返回
//         false / RDR-E11 换章清空章节列表 / RDR-E12 超大章节目录（100 章 ×
//         50 页）/ RDR-E13 文件名含 Unicode 与特殊字符 / RDR-E14 连续跳章
//         （幂等与越界）/ RDR-E15 亮度与夜间滤镜的重复设置短路 /
//         RDR-E16 下载根不可写（父路径是普通文件）时 SetRoot 如实拒绝且不改
//         原下载根；saved/ 被同名普通文件占位时 saveImage 如实失败（真实进入
//         失败分支，报 danger toast，不误建目录）
//
// D-07 在线章节与换章竞态（OL-*，本地 TLS 夹具，全程 127.0.0.1）：
//   夹具：同 host_test_download.cpp 的本地 QSslSocket 服务端（自签测试证书追加到
//   QSslConfiguration 默认 CA；/chapter 按 tokenparam 的 ts 用 AES-256-ECB 加密
//   + ParseChapterPayload 真实解析 + /chapter_view_template 取 scramble_id；页图
//   走 PageLoader 自己的 QNAM）。页图/尺寸均为测试内确定性生成，不依赖 gitignored
//   的 tools/e2e/testdata；pages_long / pages_huge 语义参考 tools/e2e/gen_testdata.py
//   契约（长章多页 / 大尺寸页），为控制运行时长取 40 页与 3×1600x2400。
//   正常：OL-N01 在线成功（真实 FetchChapter→下载→落盘→信号序列）/ OL-N02 缓存
//         命中不重下（done 不超 total）/ OL-N03 跨章 autoNextChapter 链路
//         （series→hasNextChapter→openChapterAt 自动进下一章）/ OL-N04 大量图
//         40 页（并发受限、Progress 单调、无死锁）/ OL-N05 大页 3 张 1600x2400
//   极端：OL-E01 /chapter 失败（HTTP 500）/ OL-E02 页图全失败（404/解码失败/
//         连接失败，不留半成品）/ OL-E03 部分失败（Finished ok + 缺 1 页 + 占位
//         摘除）/ OL-E04 零图章节与空 id / OL-E05 autoNextChapter 边界（失败与
//         0 图不循环、不自动打开下一章）/ OL-E06 换章竞态 A 延迟页图切 B（旧页
//         回调丢弃）/ OL-E07 换章竞态 A 延迟 /chapter 切 B（id 守卫）/ OL-E08
//         Cancel 取消（在途回调丢弃）/ OL-E09 缓存 schema 失效重下 / OL-E10 损坏
//         图片占位摘除（坏缓存摘除重下；坏缓存+下载失败不冒充成功）/ OL-E11 同章
//         连续 Load 的重复 ChapterReady 防护
//
// 前置条件
//   * 环境变量 JM_UI_CONFIG / JM_DATA_DIR / JM_CACHE_DIR 必须在第一次触碰
//     ReaderVm 单例之前设好（单例构造时就会 LoadPrefs）。
//   * ReaderVm 构造时会调 SrEngine::CanAttempt（纯文件系统判断，不建会话），
//     因此测试进程必须链接超分栈（见 CMakeLists）。
//   * QGuiApplication 是必需的：copyImage 用 QGuiApplication::clipboard()。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_reader_vm
//   cpp\shell\host_tests\build-win\test_reader_vm.exe
//   退出码（A-04 统一语义）：0 = 全 PASS；1 = 有 FAIL；3 = ENV（环境不足：
//   缺 onnxruntime.dll / 模型导致超分用例 SKIP，未验证，不得当作通过）。
//   汇总行：`PASS n / FAIL m / SKIP k`（含 SKIP 计数）。
// ============================================================================
#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <cstdio>
#include <cstring>
#include <functional>

#include "../jm_api.h"
#include "../jm_crypto.h"
#include "../qmlui/core/appcontext.h"
#include "../qmlui/core/vm_reader.h"
#include "../sr_engine.h"
#include "../ui/app_paths.h"
#include "../ui/download_manager.h"
#include "../ui/page_loader.h"

static int g_fail = 0;
static int g_pass = 0;
static int g_skip = 0;
static const char *g_case = "";

#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "FAIL [%s] %s:%d  %s\n", g_case, __FILE__, __LINE__,  \
                         #cond);                                                       \
            ++g_fail;                                                                  \
        } else {                                                                       \
            ++g_pass;                                                                  \
        }                                                                              \
    } while (0)

static void Begin(const char *id)
{
    g_case = id;
    std::printf("-- %s\n", id);
}

// 环境不足导致某个用例没跑：记 SKIP 计数（不计 PASS/FAIL；有 SKIP 时整体返回 ENV=3）。
static void Skip(const char *id, const QString &why)
{
    std::printf("SKIP [%s] %s\n", id, qPrintable(why));
    ++g_skip;
}

static JmApi *Api()
{
    return AppContext::I().api();
}

static QString IniPath()
{
    return AppPaths::ConfigFile(QStringLiteral("ui.ini"));
}

// 在 dir 里写 count 张真 PNG（ReaderVm 只按扩展名收，但 copyImage/saveImage 会真解码）
static int SeedImages(const QString &dir, int count, const QString &prefix = QStringLiteral("p"))
{
    QDir().mkpath(dir);
    QImage img(8, 8, QImage::Format_RGB32);
    img.fill(Qt::blue);
    int written = 0;
    for (int i = 0; i < count; ++i) {
        const QString name = QStringLiteral("%1%2.png").arg(prefix).arg(i + 1, 3, 10,
                                                                       QLatin1Char('0'));
        if (img.save(QDir(dir).filePath(name), "PNG"))
            ++written;
    }
    return written;
}

static QVariantList DirsOf(const QStringList &dirs, const QStringList &names)
{
    QVariantList out;
    for (int i = 0; i < dirs.size(); ++i) {
        out.append(QVariantMap{
            {QStringLiteral("dir"), dirs.at(i)},
            {QStringLiteral("name"), names.value(i)},
        });
    }
    return out;
}

static QVector<JmChapter> Chapters(const QStringList &ids, const QStringList &names)
{
    QVector<JmChapter> out;
    for (int i = 0; i < ids.size(); ++i) {
        JmChapter c;
        c.id = ids.at(i);
        c.name = names.value(i);
        out.append(c);
    }
    return out;
}

// 超分是异步的（QtConcurrent + QFutureWatcher）：轮询直到条件成立，
// 期间必须跑事件循环，否则 finished 信号永远送不到主线程。
static bool WaitFor(const std::function<bool()> &done, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return true;
}

// 空转事件循环 ms 毫秒（等迟到的异步回调落地后断言"确实被丢弃"）
static void PumpFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static QString g_lastToast;
static QString g_lastToastTone;

// 从 exe 所在目录向上找仓库根，再拼相对路径（宿主测试跑在 host_tests/build-win）。
// 独立构建目录在仓库树外时（如 %TEMP% 下的隔离构建），再回退到 JM_REPO_ROOT
// （run_host_tests.sh 会导出）与当前工作目录，保证 docs/testdata 夹具仍能定位。
static QString RepoFile(const QString &rel)
{
    QDir d(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 8; ++i) {
        if (QFileInfo::exists(d.filePath(rel)))
            return d.filePath(rel);
        if (!d.cdUp())
            break;
    }
    const QString repoRoot = qEnvironmentVariable("JM_REPO_ROOT");
    if (!repoRoot.isEmpty() && QFileInfo::exists(QDir(repoRoot).filePath(rel)))
        return QDir(repoRoot).filePath(rel);
    if (QFileInfo::exists(QDir::current().filePath(rel)))
        return QDir::current().filePath(rel);
    return QDir(QCoreApplication::applicationDirPath()).filePath(rel);
}

// ---------------------------------------------------------------- 在线章节夹具辅助
// 确定性测试图（不依赖 gitignored 的 tools/e2e/testdata）：尺寸/种子固定，可复现。
static QImage MakePatternImage(int w, int h, int seed)
{
    QImage img(w, h, QImage::Format_RGB32);
    for (int y = 0; y < h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int r = (x * 255 / qMax(1, w - 1) + seed * 37) % 256;
            const int g = (y * 255 / qMax(1, h - 1) + seed * 73) % 256;
            const int b = (((x / 8 + y / 8) % 2) * 120 + (seed * 11) % 256) % 256;
            line[x] = qRgb(r, g, b);
        }
    }
    return img;
}

static QByteArray EncodeImageBytes(const QImage &img, const char *fmt, int quality = -1)
{
    QByteArray out;
    QBuffer buf(&out);
    if (!buf.open(QIODevice::WriteOnly))
        return QByteArray();
    const bool ok = quality >= 0 ? img.save(&buf, fmt, quality) : img.save(&buf, fmt);
    return ok ? out : QByteArray();
}

static QByteArray MakePngBytes(int w, int h, int seed)
{
    return EncodeImageBytes(MakePatternImage(w, h, seed), "PNG");
}

static QByteArray MakeJpgBytes(int w, int h, int seed)
{
    return EncodeImageBytes(MakePatternImage(w, h, seed), "JPG", 92);
}

static bool WriteBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

static QString PageFileName(int index)
{
    return QStringLiteral("%1.png").arg(index, 5, 10, QLatin1Char('0'));
}

namespace {

// 测试端 AES-256-ECB 加密：产品只带解密（jm_crypto.cpp），这里仅用于按产品协议
// 构造本地 /chapter 密文；与 host_test_download.cpp 同一套实现与自检口径。
namespace TestAes {

const unsigned char kSbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

inline unsigned char XTime(unsigned char x)
{
    return static_cast<unsigned char>((x << 1) ^ ((x >> 7) * 0x1b));
}

inline unsigned char Mul(unsigned char a, unsigned char b)
{
    unsigned char r = 0;
    while (b) {
        if (b & 1)
            r ^= a;
        a = XTime(a);
        b >>= 1;
    }
    return r;
}

void KeyExpansion(const unsigned char *key, unsigned char *rk)
{
    std::memcpy(rk, key, 32);
    unsigned char rcon = 1;
    for (int i = 32; i < 240; i += 4) {
        unsigned char t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 32 == 0) {
            const unsigned char first = t[0];
            t[0] = static_cast<unsigned char>(kSbox[t[1]] ^ rcon);
            t[1] = kSbox[t[2]];
            t[2] = kSbox[t[3]];
            t[3] = kSbox[first];
            rcon = XTime(rcon);
        } else if (i % 32 == 16) {
            for (int k = 0; k < 4; ++k)
                t[k] = kSbox[t[k]];
        }
        for (int k = 0; k < 4; ++k)
            rk[i + k] = static_cast<unsigned char>(rk[i + k - 32] ^ t[k]);
    }
}

void AddRoundKey(unsigned char *s, const unsigned char *rk)
{
    for (int i = 0; i < 16; ++i)
        s[i] = static_cast<unsigned char>(s[i] ^ rk[i]);
}

void SubBytes(unsigned char *s)
{
    for (int i = 0; i < 16; ++i)
        s[i] = kSbox[s[i]];
}

void ShiftRows(unsigned char *s)
{
    for (int row = 1; row < 4; ++row) {
        unsigned char t[4];
        for (int col = 0; col < 4; ++col)
            t[col] = s[row + 4 * ((col + row) % 4)];
        for (int col = 0; col < 4; ++col)
            s[row + 4 * col] = t[col];
    }
}

void MixColumns(unsigned char *s)
{
    for (int col = 0; col < 4; ++col) {
        unsigned char *c = s + 4 * col;
        const unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
        c[0] = static_cast<unsigned char>(Mul(a0, 2) ^ Mul(a1, 3) ^ a2 ^ a3);
        c[1] = static_cast<unsigned char>(a0 ^ Mul(a1, 2) ^ Mul(a2, 3) ^ a3);
        c[2] = static_cast<unsigned char>(a0 ^ a1 ^ Mul(a2, 2) ^ Mul(a3, 3));
        c[3] = static_cast<unsigned char>(Mul(a0, 3) ^ a1 ^ a2 ^ Mul(a3, 2));
    }
}

void EncryptBlock(unsigned char *s, const unsigned char *rk)
{
    AddRoundKey(s, rk);
    for (int round = 1; round <= 13; ++round) {
        SubBytes(s);
        ShiftRows(s);
        MixColumns(s);
        AddRoundKey(s, rk + round * 16);
    }
    SubBytes(s);
    ShiftRows(s);
    AddRoundKey(s, rk + 14 * 16);
}

QByteArray EncryptEcb(const QByteArray &plain, const QByteArray &key)
{
    if (key.size() != 32)
        return QByteArray();
    unsigned char rk[240];
    KeyExpansion(reinterpret_cast<const unsigned char *>(key.constData()), rk);
    QByteArray data = plain;
    const int pad = 16 - (data.size() % 16);   // PKCS#7：1..16
    for (int i = 0; i < pad; ++i)
        data.append(char(pad));
    auto *p = reinterpret_cast<unsigned char *>(data.data());
    for (int off = 0; off < data.size(); off += 16)
        EncryptBlock(p + off, rk);
    return data;
}

}  // namespace TestAes

// 与产品 Unwrap 对应的响应封装：data = base64(AES-256-ECB(md5(ts+secret), PKCS#7(plain)))
QByteArray MakeEnvelope(const QByteArray &plain, const QString &ts)
{
    const QByteArray key = JmCrypto::Md5Hex(ts + QString::fromLatin1(JmCrypto::kDataSecret));
    const QByteArray enc = TestAes::EncryptEcb(plain, key);
    QJsonObject o;
    o.insert(QStringLiteral("code"), 200);
    o.insert(QStringLiteral("data"), QString::fromLatin1(enc.toBase64()));
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// 仅测试用的本地自签证书/私钥（CN=127.0.0.1，SAN 127.0.0.1/127.0.0.2/localhost）。
// 只用于本地回环 TLS 夹具，不用于任何真实服务；与 host_test_download.cpp 同源。
const char *kTestCertPem = R"PEM(-----BEGIN CERTIFICATE-----
MIIC+TCCAeGgAwIBAgIUPPsl6gzHCf8tY2Xz1gzt4lWh0YgwDQYJKoZIhvcNAQEL
BQAwFDESMBAGA1UEAwwJMTI3LjAuMC4xMB4XDTI2MTIxNTEzMjAwOFoXDTM2MTIx
MjEzMjAwOFowFDESMBAGA1UEAwwJMTI3LjAuMC4xMIIBIjANBgkqhkiG9w0BAQEF
AAOCAQ8AMIIBCgKCAQEAwW3PhoqbJCAsTHZRujD0rM6Zw3bJDP2ilroCtEp8hZq3
JOhaaOoXloCe9MyyRD3n9P0ANFFJB5or0b97Cn+7AOsWPGJB1D6GhFND9Uic1KN1
UAJvZtaFZdHbDJKDTHB4ZYxl/kXARKcUrfWwlUwDMhdG5HeALMrzvYledF1HhEVi
d43MWCxQZnNUr1Rk3W3YhzM9Ff4yw2oU2TIa/GzbmZnMnYXGIbOlv6PyPrOCXywt
pxC4kyJhjSxq7N1udrpmJ27q6tiT/sdl65t8ylzqUoSkVw9PcowrU1RzfzhpW4S2
kIlkkhm0HTGPRgQWOgvM56BCxPYtJK5qDASiYOwvvQIDAQABo0MwQTAgBgNVHREE
GTAXhwR/AAABhwR/AAACgglsb2NhbGhvc3QwHQYDVR0OBBYEFGJV6FmUvqvHrXgw
NC2km54M3w6iMA0GCSqGSIb3DQEBCwUAA4IBAQCOK2Y6tGqDyeLjTbQA0QgE4f/N
iR5MfP1yMn26sgO5QlUBAG44D+xc3eGUBJNbQa9KpKqOBImXDf/l9HdWeXOGBv85
C/IhVrDcCgHHjQA84bLKIWNACXgyFFJO+SLcnBSJ9xlkrqbxUzg8FeiqJ2w1WgLx
Srz47lS++l9sL+l/7WYkuSasTsFfxiiuqNM9fcxGQv4jMkYrb7dITSg1HakG8B80
ffxZI7vm85pdL22YjVDY+BPvcCOs6pUiyb4gPLvOw5ZEIFt8UveH1RkqKtmZXdmA
NI+qJeHvkRYENXi5KbE780CBC/s6DZWeJ+XG3R7p8pP1OjnrfTbDXIm8H3UV
-----END CERTIFICATE-----
)PEM";

const char *kTestKeyPem = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvwIBADANBgkqhkiG9w0BAQEFAASCBKkwggSlAgEAAoIBAQDBbc+GipskICxM
dlG6MPSszpnDdskM/aKWugK0SnyFmrck6Fpo6heWgJ70zLJEPef0/QA0UUkHmivR
v3sKf7sA6xY8YkHUPoaEU0P1SJzUo3VQAm9m1oVl0dsMkoNMcHhljGX+RcBEpxSt
9bCVTAMyF0bkd4AsyvO9iV50XUeERWJ3jcxYLFBmc1SvVGTdbdiHMz0V/jLDahTZ
Mhr8bNuZmcydhcYhs6W/o/I+s4JfLC2nELiTImGNLGrs3W52umYnburq2JP+x2Xr
m3zKXOpShKRXD09yjCtTVHN/OGlbhLaQiWSSGbQdMY9GBBY6C8znoELE9i0krmoM
BKJg7C+9AgMBAAECggEAX3AfBPM+uQRm1xNKH+Qn1Vva4maprI84ucXtr6dQ6Vr9
ImjCsyFNoiS0SXT2QFWLLYXno+i3b9jR5hvkSbncOwfDYOfaMy7mkEPFNDEvsHs2
VtPcw5D1INf6jKl9vyl/PhuX923TAAywV2TyS7fFm+GASRntVCyPNuWghSnBL7Fw
1lVFSga5/lTbspInkLTjQDniJwRxSTEne41+fNj8rRfZNXkQsdTCITCg18kZ+Lcb
k79RFU3EFdguoPLg61lQR1LUEecoBG9dtq8PzmzIcrGZOg7qvGfynwEhUi3E5cM+
lIrg+2ePYn2q3+LHJw10p0slamwkXX9I0nCXpOI8wQKBgQDh3A4kQRHbxclaOXsb
NnA0+fJ52E3r629OQIQUETWNKWTUko4cVPUL3Vt38PG4W7VOaH0dAX0cpH3XsvzL
jmotZdUjx7Vi13eWT0MeQ5cw8iRTBX9PQwlJifyEbSuxdd/tYxJQf5qPFpGQn0qr
qID9FOWshVGJYbQHHOzKUAkdKwKBgQDbPddYzOgCVMw5/WcT6+1kz0VNz49nSjdy
AcbGXKc1DmHCm/yN+QktqSIUpdcus6daSB4FDGXcH9Abc1+r6kJSl4WMElQCETZ1
wPp0lkDK/NxcHrQQT0i/h9NOzoqy7dASlaO/yXeV75gpfC6HwF+mvpcEyZMKy2+i
AH/CnYoCtwKBgQCRd8vb6dT4ucDfzZnOgxdt53YWqAw34OFFgyQOUK8vBfQdPW8u
LEHPrHhXHeZxmQ+DOqUqY2UTZ5ZtsKhE6qrUJnxKmTvoN2Kcetx9x4a/TZW7qxS+
Fi0LIkZzfGTh3Uumd2K6WhVQB3clsJLFULgTSLxMi2lilH0A/84616WnFQKBgQCz
plr9svoyXtXydsiuNFcUkhtSBVCW7OO+EeKVzHpfKWfGFhe/Jl/1AHCixroq1J+/
hPTEYkJdO9xFgibVMmIiV3LhMmuQPhaIKxePzUdOjiDrg2U9MBqGh4AJRYm10NT9
RY0mrKnHPMtMwytFpcc7VVVeYOaSo9zXvNzz1i+uxQKBgQCGCGtFkyUV0PF5mLHH
edWrkHjD2c8xgsF+Dz25Dvsp0/xou43eUjjhlSEfVpNs5e4C6o8QYke+EPni8lLM
ylZGz308JRy+t+QoDKPi+5ja0BQ7VK9KluV5lbslzLrWtw8WNqn/RDiv9o/NtY70
LsgXoaNObccnWpjSsnItUBwfNw==
-----END PRIVATE KEY-----
)PEM";

// 把测试证书追加到默认 CA，并构造 TLS 夹具用的服务端证书/私钥。失败返回 false（缺 TLS 环境）。
bool InstallTestCertTrust(QSslCertificate *certOut, QSslKey *keyOut)
{
    const QSslCertificate cert(QByteArray(kTestCertPem), QSsl::Pem);
    const QSslKey key(QByteArray(kTestKeyPem), QSsl::Rsa, QSsl::Pem);
    if (cert.isNull() || key.isNull() || QSslSocket::activeBackend().isEmpty())
        return false;
    QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
    QList<QSslCertificate> cas = cfg.caCertificates();
    cas.append(cert);
    cfg.setCaCertificates(cas);
    cfg.setProtocol(QSsl::TlsV1_2OrLater);
    QSslConfiguration::setDefaultConfiguration(cfg);
    *certOut = cert;
    *keyOut = key;
    return true;
}

class TlsTcpServer : public QTcpServer
{
public:
    QSslConfiguration sslConfig;
    std::function<void(QSslSocket *)> onEncrypted;

protected:
    void incomingConnection(qintptr fd) override
    {
        auto *sock = new QSslSocket(this);
        if (!sock->setSocketDescriptor(fd)) {
            delete sock;
            return;
        }
        sock->setSslConfiguration(sslConfig);
        connect(sock, &QSslSocket::encrypted, this, [this, sock] {
            if (onEncrypted)
                onEncrypted(sock);
        });
        connect(sock, &QSslSocket::disconnected, sock, &QObject::deleteLater);
        sock->startServerEncryption();
    }
};

// 本地确定性 HTTPS 夹具：
//   /chapter                  按 tokenparam 的 ts 做 AES-256-ECB 加密回包（可配置延迟）
//   /chapter_view_template    明文 HTML（var scramble_id = 220980）
//   /media/photos/<cid>/<fn>  配置的页图（可配置延迟/状态码；统计请求数/并发峰值）
class OnlineFixture : public QObject
{
public:
    bool Start(const QSslCertificate &cert, const QSslKey &key)
    {
        QSslConfiguration cfg = QSslConfiguration::defaultConfiguration();
        cfg.setLocalCertificate(cert);
        cfg.setPrivateKey(key);
        cfg.setPeerVerifyMode(QSslSocket::VerifyNone);
        server_ = new TlsTcpServer();
        server_->setParent(this);
        server_->sslConfig = cfg;
        server_->onEncrypted = [this](QSslSocket *sock) { AttachSocket(sock); };
        return server_->listen(QHostAddress::LocalHost, 0);
    }

    QString HostPort() const
    {
        return QStringLiteral("127.0.0.1:%1").arg(server_->serverPort());
    }

    static QString PagePath(const QString &chapterId, const QString &fileName)
    {
        return QStringLiteral("/media/photos/%1/%2").arg(chapterId, fileName);
    }

    void SetChapter(const QString &id, const QStringList &images,
                    const QVector<QPair<QString, QString>> &siblings = {},
                    int delayMs = 0)
    {
        QJsonObject o;
        o.insert(QStringLiteral("id"), id);
        o.insert(QStringLiteral("name"), QStringLiteral("Chapter ") + id);
        QJsonArray arr;
        for (const QString &n : images)
            arr.append(n);
        o.insert(QStringLiteral("images"), arr);
        QJsonArray series;
        for (const auto &s : siblings) {
            QJsonObject c;
            c.insert(QStringLiteral("id"), s.first);
            c.insert(QStringLiteral("name"), s.second);
            series.append(c);
        }
        o.insert(QStringLiteral("series"), series);
        ChapterRule &r = EnsureRule(id);
        r.body = QJsonDocument(o).toJson(QJsonDocument::Compact);
        r.encrypt = true;
        r.status = 200;
        r.contentType = QByteArrayLiteral("application/json");
        r.delayMs = delayMs;
    }

    void SetChapterRaw(const QString &id, const QByteArray &rawBody,
                       const QByteArray &contentType = QByteArrayLiteral("application/json"),
                       int status = 200)
    {
        ChapterRule &r = EnsureRule(id);
        r.body = rawBody;
        r.encrypt = false;
        r.status = status;
        r.contentType = contentType;
    }

    void SetChapterDelay(const QString &id, int delayMs) { EnsureRule(id).delayMs = delayMs; }

    void SetPage(const QString &chapterId, const QString &fileName, const QByteArray &body,
                 int delayMs = 0, int status = 200)
    {
        Page p;
        p.body = body;
        p.delayMs = delayMs;
        p.status = status;
        pages_.insert(PagePath(chapterId, fileName), p);
    }

    int Count(const QString &path) const { return counts_.value(path); }
    int ChapterCount(const QString &id) const { return chapterCounts_.value(id); }
    int PageTotal(const QString &chapterId) const { return pageChapterCounts_.value(chapterId); }
    int TemplateCount() const { return templateCount_; }
    bool SawValidToken() const { return sawValidToken_; }
    bool TemplateTokenOk() const { return templateTokenOk_; }
    bool SawImageHeaders() const { return sawImageHeaders_; }
    int MaxActivePages() const { return maxActivePages_; }
    void ResetMaxActive() { maxActivePages_ = activePages_; }

private:
    struct Page
    {
        QByteArray body;
        int delayMs = 0;
        int status = 200;
    };

    struct ChapterRule
    {
        bool configured = false;
        bool encrypt = true;
        QByteArray body;
        QByteArray contentType = QByteArrayLiteral("application/json");
        int status = 200;
        int delayMs = 0;
    };

    static QByteArray EmptyChapterJson(const QString &id)
    {
        QJsonObject o;
        o.insert(QStringLiteral("id"), id);
        o.insert(QStringLiteral("name"), QString());
        o.insert(QStringLiteral("images"), QJsonArray());
        o.insert(QStringLiteral("series"), QJsonArray());
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }

    ChapterRule &EnsureRule(const QString &id)
    {
        ChapterRule &r = chapters_[id];
        if (!r.configured) {
            r.configured = true;
            r.encrypt = true;
            r.body = EmptyChapterJson(id);
        }
        return r;
    }

    void AttachSocket(QSslSocket *sock)
    {
        buffers_.insert(sock, QByteArray());
        connect(sock, &QTcpSocket::readyRead, this, [this, sock] { OnReadyRead(sock); });
        connect(sock, &QTcpSocket::disconnected, this, [this, sock] { buffers_.remove(sock); });
        // TLS 握手完成前到达的应用数据会缓冲在 QSslSocket 里，encrypted 之后可能
        // 已经可读而不再触发 readyRead，这里先主动消费一次。
        if (sock->bytesAvailable() > 0)
            OnReadyRead(sock);
    }

    void OnReadyRead(QTcpSocket *sock)
    {
        if (!buffers_.contains(sock))
            return;
        QByteArray &buf = buffers_[sock];
        buf += sock->readAll();
        const int headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;
        const QByteArray head = buf.left(headEnd);
        buf.remove(0, headEnd + 4);
        const QList<QByteArray> lines = head.split('\n');
        if (lines.isEmpty()) {
            sock->abort();
            return;
        }
        const QList<QByteArray> parts = lines.first().trimmed().split(' ');
        if (parts.size() < 2) {
            sock->abort();
            return;
        }
        QHash<QString, QString> headers;
        for (int i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const int colon = line.indexOf(':');
            if (colon <= 0)
                continue;
            headers.insert(QString::fromLatin1(line.left(colon)).trimmed().toLower(),
                           QString::fromLatin1(line.mid(colon + 1)).trimmed());
        }
        Handle(sock, QString::fromLatin1(parts.at(1)), headers);
    }

    void Handle(QTcpSocket *sock, const QString &target,
                const QHash<QString, QString> &headers)
    {
        if (sock->state() != QAbstractSocket::ConnectedState)
            return;
        const int q = target.indexOf(QLatin1Char('?'));
        const QString path = q >= 0 ? target.left(q) : target;
        const QString query = q >= 0 ? target.mid(q + 1) : QString();
        counts_[path] += 1;

        const bool isPage = path.startsWith(QLatin1String("/media/photos/"));
        if (isPage) {
            const QStringList segs = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            const QString cid = segs.value(2);
            pageChapterCounts_[cid] += 1;
            ++activePages_;
            if (activePages_ > maxActivePages_)
                maxActivePages_ = activePages_;
            if (headers.contains(QStringLiteral("referer"))
                && headers.contains(QStringLiteral("x-requested-with"))
                && headers.contains(QStringLiteral("accept-language")))
                sawImageHeaders_ = true;
        }

        if (path == QLatin1String("/chapter")) {
            QString id = QStringLiteral("0");
            for (const QString &kv : query.split(QLatin1Char('&'), Qt::SkipEmptyParts)) {
                if (kv.startsWith(QLatin1String("id=")))
                    id = kv.mid(3);
            }
            const QString tokenParam = headers.value(QStringLiteral("tokenparam"));
            const QString ts = tokenParam.section(QLatin1Char(','), 0, 0).trimmed();
            if (!ts.isEmpty() && headers.value(QStringLiteral("token")) == JmCrypto::Token(ts))
                sawValidToken_ = true;
            chapterCounts_[id] += 1;
            ChapterRule rule = EnsureRule(id);
            QByteArray body;
            if (rule.encrypt) {
                const QByteArray plain = rule.body.isEmpty() ? EmptyChapterJson(id) : rule.body;
                body = ts.isEmpty() ? QByteArray() : MakeEnvelope(plain, ts);
            } else {
                body = rule.body;
            }
            Send(sock, rule.status, rule.contentType, body, rule.delayMs, false);
            return;
        }
        if (path == QLatin1String("/chapter_view_template")) {
            ++templateCount_;
            const QString ts = headers.value(QStringLiteral("tokenparam"))
                                   .section(QLatin1Char(','), 0, 0)
                                   .trimmed();
            if (!ts.isEmpty()
                && headers.value(QStringLiteral("token"))
                       == JmCrypto::Token(ts,
                                          QString::fromLatin1(JmCrypto::kTokenSecretView)))
                templateTokenOk_ = true;
            Send(sock, 200, QByteArrayLiteral("text/html"),
                 QByteArrayLiteral("var scramble_id = 220980;\n"), 0, false);
            return;
        }
        if (isPage) {
            const auto it = pages_.constFind(path);
            if (it == pages_.constEnd()) {
                Send(sock, 404, QByteArrayLiteral("text/plain"), QByteArrayLiteral("not found"),
                     0, true);
                return;
            }
            Send(sock, it->status, QByteArrayLiteral("image/png"), it->body, it->delayMs, true);
            return;
        }
        Send(sock, 404, QByteArrayLiteral("text/plain"), QByteArrayLiteral("not found"), 0,
             isPage);
    }

    void Send(QTcpSocket *sock, int status, const QByteArray &type, const QByteArray &body,
              int delayMs, bool page)
    {
        QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " X\r\n";
        resp += "Content-Type: " + type + "\r\n";
        resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        resp += "Connection: close\r\n\r\n";
        resp += body;
        if (delayMs <= 0) {
            if (sock->state() == QAbstractSocket::ConnectedState) {
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            }
            if (page)
                --activePages_;
            return;
        }
        QPointer<QTcpSocket> guard(sock);
        QTimer::singleShot(delayMs, this, [this, guard, resp, page] {
            if (guard && guard->state() == QAbstractSocket::ConnectedState) {
                guard->write(resp);
                guard->flush();
                guard->disconnectFromHost();
            }
            if (page)
                --activePages_;
        });
    }

    TlsTcpServer *server_ = nullptr;
    QHash<QTcpSocket *, QByteArray> buffers_;
    QHash<QString, Page> pages_;
    QHash<QString, int> counts_;
    QHash<QString, int> chapterCounts_;
    QHash<QString, int> pageChapterCounts_;
    QHash<QString, ChapterRule> chapters_;
    bool sawValidToken_ = false;
    bool templateTokenOk_ = false;
    bool sawImageHeaders_ = false;
    int templateCount_ = 0;
    int activePages_ = 0;
    int maxActivePages_ = 0;
};

}  // namespace

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_reader_vm"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    // copyImage 需要剪贴板 → 必须用 QGuiApplication（无窗口也能拿到平台剪贴板）
    QGuiApplication app(argc, argv);

    // 在线章节用例的本地 TLS 夹具：先把测试自签证书追加到默认 CA（必须在任何
    // QNAM 建连之前；失败 = 当前环境没有可用 TLS 后端，在线用例整体 SKIP → rc=3）。
    QSslCertificate testCert;
    QSslKey testKey;
    const bool tlsReady = InstallTestCertTrust(&testCert, &testKey);
    // 本地夹具只在 127.0.0.1：不继承宿主系统代理
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    qunsetenv("JM_REGRESS_OFFLINE");

    QTemporaryDir root(QDir(QCoreApplication::applicationDirPath())
                           .filePath(QStringLiteral("tmp-rdr-XXXXXX")));
    if (!root.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp dir\n");
        return 2;
    }
    const QString dataDir = QDir(root.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", QDir(root.path()).filePath(QStringLiteral("cfg")).toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");
    QDir().mkpath(AppPaths::ConfigDir());
    CHECK(QDir(AppPaths::DataDir()).absolutePath() == QDir(dataDir).absolutePath());

    // 在线章节用例（D-07）走本地 TLS 夹具：先关掉 DoH/ECH/H3 预热与高级传输，
    // 避免 AppContext::Init → ProxyConfig::Load 向真实 DoH 服务器发请求；
    // 页缓存目录也隔离到临时目录（PageLoader::CacheRoot 读 JM_PAGE_CACHE）。
    {
        QSettings s(IniPath(), QSettings::IniFormat);
        s.setValue(QStringLiteral("proxy/dohOn"), false);
        s.setValue(QStringLiteral("proxy/enableEch"), false);
        s.setValue(QStringLiteral("proxy/http3On"), false);
        s.setValue(QStringLiteral("proxy/mode"), 0);
        s.sync();
    }
    const QString pageCacheRoot = QDir(root.path()).filePath(QStringLiteral("pagecache"));
    qputenv("JM_PAGE_CACHE", pageCacheRoot.toUtf8());

    // 下载根也要隔离：saveImage 往 DownloadManager::Root()/saved 写
    const QString dlRoot = QDir(root.path()).filePath(QStringLiteral("downloads"));
    QDir().mkpath(dlRoot);
    CHECK(DownloadManager::SetRoot(dlRoot) == true);

    // 本地 TLS 夹具（D-07 在线章节用例）：AppContext 初始化之前就起好，早先那些
    // 只验证本地行为的 r.open(...) 产生的 /chapter 请求也落到它上面（默认回
    // 0 图，快速收口），不会像死端口那样每个连接卡 2s×重试拖慢整轮。
    OnlineFixture srv;
    const bool srvOk = tlsReady && srv.Start(testCert, testKey);

    AppContext::I().Init();
    CHECK(Api() != nullptr);
    const QString quietDomain = srvOk ? srv.HostPort() : QStringLiteral("127.0.0.1:1");
    Api()->SetDomains({quietDomain});
    Api()->SetImageDomains({quietDomain});

    ReaderVm &r = ReaderVm::I();
    QObject::connect(&r, &ReaderVm::srToast, [](QString text, QString tone) {
        g_lastToast = text;
        g_lastToastTone = tone;
        std::printf("   [sr-toast:%s] %s\n", qPrintable(tone), qPrintable(text));
    });
    std::printf("== ReaderVm 行为测试 ==\n");
    std::printf("configDir=%s\ndownloadRoot=%s\n", qPrintable(AppPaths::ConfigDir()),
                qPrintable(DownloadManager::Root()));

    // ======================================================== 本地「全部阅读」
    const QString albumDir = QDir(root.path()).filePath(QStringLiteral("album"));
    const QString ch1 = QDir(albumDir).filePath(QStringLiteral("第1话"));
    const QString ch2 = QDir(albumDir).filePath(QStringLiteral("第2话"));
    const QString ch3 = QDir(albumDir).filePath(QStringLiteral("第3话"));
    const QString chEmpty = QDir(albumDir).filePath(QStringLiteral("空章"));

    Begin("RDR-N01 openLocalMany 按章拼接（页序 = 章序 × 章内文件名序）");
    {
        CHECK(SeedImages(ch1, 3) == 3);
        CHECK(SeedImages(ch2, 2) == 2);
        CHECK(SeedImages(ch3, 1) == 1);
        QDir().mkpath(chEmpty);   // 空目录：没有可读图片

        r.openLocalMany(DirsOf({ch1, ch2, ch3}, {QStringLiteral("第1话"),
                                                QStringLiteral("第2话"),
                                                QStringLiteral("第3话")}));
        CHECK(r.loading() == false);
        CHECK(r.error().isEmpty());
        CHECK(r.pages().size() == 6);        // 3 + 2 + 1
        CHECK(r.total() == 6);
        CHECK(r.localChapters().size() == 3);
        CHECK(r.localChapterIndex() == 0);
        CHECK(r.label() == QStringLiteral("全部阅读"));
        // 章节必须是「有内容的」那三章，空目录被跳过
        CHECK(r.localChapters().at(0).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第1话"));
        CHECK(r.localChapters().at(2).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第3话"));
        // 页序：前 3 页来自第1话，接下来 2 页来自第2话，最后 1 页来自第3话
        if (r.pages().size() == 6) {
            CHECK(r.pages().at(0).contains(QStringLiteral("第1话")));
            CHECK(r.pages().at(2).contains(QStringLiteral("第1话")));
            CHECK(r.pages().at(3).contains(QStringLiteral("第2话")));
            CHECK(r.pages().at(4).contains(QStringLiteral("第2话")));
            CHECK(r.pages().at(5).contains(QStringLiteral("第3话")));
        }
    }

    Begin("RDR-N02 jumpToLocalChapter 返回该章起始页");
    {
        CHECK(r.jumpToLocalChapter(0) == 0);
        CHECK(r.localChapterIndex() == 0);
        CHECK(r.jumpToLocalChapter(1) == 3);   // 第2话从第 4 页（index 3）开始
        CHECK(r.localChapterIndex() == 1);
        CHECK(r.jumpToLocalChapter(2) == 5);   // 第3话从第 6 页（index 5）开始
        CHECK(r.localChapterIndex() == 2);
    }

    Begin("RDR-E04 jumpToLocalChapter 越界返回 -1 且不改状态");
    {
        CHECK(r.jumpToLocalChapter(3) == -1);      // 越上界
        CHECK(r.jumpToLocalChapter(-1) == -1);     // 负数
        CHECK(r.jumpToLocalChapter(99999) == -1);
        CHECK(r.localChapterIndex() == 2);         // 状态未被越界调用改掉
    }

    Begin("RDR-N03 当前页反推所属章节（noteCurrentPage）");
    {
        r.jumpToLocalChapter(0);
        r.noteCurrentPage(0);
        CHECK(r.localChapterIndex() == 0);
        r.noteCurrentPage(2);          // 仍在第1话
        CHECK(r.localChapterIndex() == 0);
        r.noteCurrentPage(3);          // 进入第2话
        CHECK(r.localChapterIndex() == 1);
        r.noteCurrentPage(4);
        CHECK(r.localChapterIndex() == 1);
        r.noteCurrentPage(5);          // 进入第3话
        CHECK(r.localChapterIndex() == 2);
        // 负数页号：落在第 0 章，不能崩
        r.noteCurrentPage(-5);
        CHECK(r.localChapterIndex() == 0);
        // 超大页号：落在最后一章
        r.noteCurrentPage(99999);
        CHECK(r.localChapterIndex() == 2);
    }

    Begin("RDR-E01 openLocalMany 全是空目录 / 不存在的目录");
    {
        const QString ghost = QDir(root.path()).filePath(QStringLiteral("不存在"));
        r.openLocalMany(DirsOf({chEmpty, ghost, QString()}, {QStringLiteral("空章"),
                                                            QStringLiteral("不存在"),
                                                            QString()}));
        CHECK(r.pages().isEmpty());
        CHECK(r.total() == 0);
        CHECK(r.localChapters().isEmpty());
        CHECK(r.localChapterIndex() == -1);
        CHECK(r.error() == QStringLiteral("这些目录里没有可读的图片"));
        CHECK(r.loading() == false);
        // 没有章节时跳章必须安全返回 -1
        CHECK(r.jumpToLocalChapter(0) == -1);
    }

    Begin("RDR-E03 openLocalMany 入参格式错误（空列表 / 缺字段 / 类型错误）");
    {
        r.openLocalMany(QVariantList());
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());
        CHECK(r.error() == QStringLiteral("这些目录里没有可读的图片"));

        // 元素不是 map（直接给字符串）
        r.openLocalMany(QVariantList{QStringLiteral("/tmp"), 12345, true});
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());

        // map 里缺 dir / dir 不是字符串
        r.openLocalMany(QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("x")}},
                                     QVariantMap{{QStringLiteral("dir"), 12345}}});
        CHECK(r.pages().isEmpty());
        CHECK(r.localChapters().isEmpty());
    }

    Begin("RDR-E06 非图片文件被忽略（含 .part / .json / 无扩展名）");
    {
        const QString dir = QDir(root.path()).filePath(QStringLiteral("mixed"));
        CHECK(SeedImages(dir, 2) == 2);
        QFile f(QDir(dir).filePath(QStringLiteral("readme.txt")));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write("not an image");
        f.close();
        QFile f2(QDir(dir).filePath(QStringLiteral("00003.jpg.part")));
        CHECK(f2.open(QIODevice::WriteOnly));
        f2.write("half written");
        f2.close();
        QFile f3(QDir(dir).filePath(QStringLiteral("noext")));
        CHECK(f3.open(QIODevice::WriteOnly));
        f3.write("x");
        f3.close();
        QFile f4(QDir(dir).filePath(QStringLiteral("data.json")));
        CHECK(f4.open(QIODevice::WriteOnly));
        f4.write("{}");
        f4.close();

        r.openLocal(dir);
        CHECK(r.pages().size() == 2);   // 只有两张真图片
        CHECK(r.error().isEmpty());
    }

    Begin("RDR-E13 文件名含 Unicode / 空格 / 特殊字符");
    {
        const QString dir = QDir(root.path()).filePath(QStringLiteral("unicode"));
        CHECK(SeedImages(dir, 1, QStringLiteral("漫画 🎌 第")) == 1);
        CHECK(SeedImages(dir, 1, QStringLiteral("a b&c#d%e")) == 1);
        r.openLocal(dir);
        CHECK(r.pages().size() == 2);
        CHECK(r.error().isEmpty());
        CHECK(r.label() == QStringLiteral("unicode"));
    }

    Begin("RDR-E12 超大章节目录（100 章 × 50 页 = 5000 页）");
    {
        QStringList dirs;
        QStringList names;
        for (int i = 0; i < 100; ++i) {
            const QString d = QDir(root.path()).filePath(QStringLiteral("big/ch%1").arg(i));
            SeedImages(d, 50);
            dirs << d;
            names << QStringLiteral("第%1话").arg(i + 1);
        }
        r.openLocalMany(DirsOf(dirs, names));
        CHECK(r.pages().size() == 5000);
        CHECK(r.localChapters().size() == 100);
        CHECK(r.jumpToLocalChapter(0) == 0);
        CHECK(r.jumpToLocalChapter(1) == 50);
        CHECK(r.jumpToLocalChapter(99) == 4950);
        CHECK(r.jumpToLocalChapter(100) == -1);
        // 第 99 章的最后一页必须落在第 99 章
        r.noteCurrentPage(4999);
        CHECK(r.localChapterIndex() == 99);
    }

    Begin("RDR-N10 openLocal 扫盘与空目录报错");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        CHECK(r.total() == 3);
        CHECK(r.done() == 3);
        CHECK(r.loading() == false);
        CHECK(r.error().isEmpty());
        CHECK(r.localChapters().isEmpty());     // 单目录不是「全部阅读」
        CHECK(r.localChapterIndex() == -1);
        CHECK(r.chapterId().isEmpty());

        r.openLocal(chEmpty);
        CHECK(r.pages().isEmpty());
        CHECK(r.error() == QStringLiteral("这个目录里没有可读的图片"));

        r.openLocal(QDir(root.path()).filePath(QStringLiteral("根本不存在的目录")));
        CHECK(r.pages().isEmpty());
        CHECK(!r.error().isEmpty());
    }

    // ======================================================== 亮度 / 夜间滤镜
    Begin("RDR-N04 亮度落盘与读回");
    {
        r.setBrightness(60);
        CHECK(r.brightness() == 60);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/brightness")).toInt() == 60);
        }
    }

    Begin("RDR-E05 亮度越界夹紧（0 / 负数 / 超大 / 边界值）");
    {
        r.setBrightness(0);
        CHECK(r.brightness() == 10);      // 下限 10
        r.setBrightness(-9999);
        CHECK(r.brightness() == 10);
        r.setBrightness(99999);
        CHECK(r.brightness() == 100);     // 上限 100
        r.setBrightness(10);
        CHECK(r.brightness() == 10);      // 边界值本身可取
        r.setBrightness(100);
        CHECK(r.brightness() == 100);
        r.setBrightness(50);
        CHECK(r.brightness() == 50);
    }

    Begin("RDR-N05 夜间滤镜落盘");
    {
        r.setNightFilter(true);
        CHECK(r.nightFilter() == true);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/nightFilter")).toBool() == true);
        }
        r.setNightFilter(false);
        CHECK(r.nightFilter() == false);
        {
            QSettings s(IniPath(), QSettings::IniFormat);
            CHECK(s.value(QStringLiteral("reader/nightFilter")).toBool() == false);
        }
    }

    Begin("RDR-E15 重复设置短路（不重复落盘）");
    {
        const qint64 before = QFileInfo(IniPath()).lastModified().toMSecsSinceEpoch();
        const int same = r.brightness();
        r.setBrightness(same);            // 同值：不应写盘
        r.setNightFilter(r.nightFilter());
        const qint64 after = QFileInfo(IniPath()).lastModified().toMSecsSinceEpoch();
        CHECK(after == before);           // 没有写盘就没有 mtime 变化
        CHECK(r.brightness() == same);
    }

    // ======================================================== 复制 / 保存图片
    Begin("RDR-N09 copyImage 成功");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        CHECK(r.copyImage(0) == true);
        // 剪贴板里必须真的有一张非空图
        const QImage clip = QGuiApplication::clipboard()->image();
        CHECK(!clip.isNull());
        CHECK(clip.width() == 8);
        CHECK(clip.height() == 8);
    }

    Begin("RDR-E08 copyImage 越界 / 空页 / 非图片文件");
    {
        r.openLocal(ch1);
        CHECK(r.copyImage(-1) == false);
        CHECK(r.copyImage(99) == false);
        CHECK(r.copyImage(r.pages().size()) == false);

        // 目录里只有非图片：pages 为空
        r.openLocal(chEmpty);
        CHECK(r.copyImage(0) == false);

        // 指向一个扩展名合法但内容不是图片的文件：解码必须失败
        const QString badDir = QDir(root.path()).filePath(QStringLiteral("badimg"));
        QDir().mkpath(badDir);
        QFile bad(QDir(badDir).filePath(QStringLiteral("00001.png")));
        CHECK(bad.open(QIODevice::WriteOnly));
        bad.write("this is definitely not a png");
        bad.close();
        r.openLocal(badDir);
        CHECK(r.pages().size() == 1);          // 扩展名合法，收进列表
        CHECK(r.copyImage(0) == false);         // 但解码失败，必须如实返回 false
    }

    Begin("RDR-N08 saveImage 成功并落到下载根 saved/");
    {
        r.openLocal(ch1);
        const QString saved = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
        QDir(saved).removeRecursively();
        CHECK(r.saveImage(0) == true);
        CHECK(QDir(saved).exists());
        const QStringList files = QDir(saved).entryList(QDir::Files);
        CHECK(files.size() == 1);
        if (files.size() == 1)
            CHECK(QFileInfo(QDir(saved).filePath(files.first())).size() > 0);
    }

    Begin("RDR-E07 saveImage 越界 / 源不存在 / 目标已存在时覆盖");
    {
        r.openLocal(ch1);
        CHECK(r.saveImage(-1) == false);
        CHECK(r.saveImage(99) == false);

        // 目标已存在：必须覆盖而不是报错
        const QString saved = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
        const int beforeCount = QDir(saved).entryList(QDir::Files).size();
        CHECK(r.saveImage(0) == true);   // 同一页再存一次
        const int afterCount = QDir(saved).entryList(QDir::Files).size();
        CHECK(afterCount == beforeCount);   // 覆盖同名，不新增

        // 源文件被删：必须如实失败
        const QString tmpDir = QDir(root.path()).filePath(QStringLiteral("vanish"));
        CHECK(SeedImages(tmpDir, 1) == 1);
        r.openLocal(tmpDir);
        const QString victim = r.pages().first();
        QFile::remove(victim);
        CHECK(r.saveImage(0) == false);
        CHECK(r.copyImage(0) == false);
    }

    Begin("RDR-E16 下载根不可写：SetRoot 拒绝且不改原根 / saved 被占位时 saveImage 如实失败");
    {
        // (1) 真实不可写的 badRoot：父路径是普通文件 → AppPaths::IsWritable 必然
        //     false，DownloadManager::SetRoot 如实返回 false 且不改已生效的
        //     downloadDir（download_manager.cpp:195-196）。
        const QString blocked = QDir(root.path()).filePath(QStringLiteral("blocked"));
        QFile blocker(blocked);
        CHECK(blocker.open(QIODevice::WriteOnly));
        blocker.write("x");
        blocker.close();
        const QString badRoot = QDir(blocked).filePath(QStringLiteral("dl"));
        CHECK(DownloadManager::SetRoot(badRoot) == false);   // 真不可写：拒绝
        CHECK(DownloadManager::Root() == dlRoot);            // 失败不改已有下载根

        // (2) 下载根可写，但 saved/ 被同名普通文件占位：saveImage 必须真实走到
        //     失败分支（而不是恒真的死分支），报 danger toast 且不误建目录。
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        const QString savedPath = QDir(DownloadManager::Root()).filePath(QStringLiteral("saved"));
        QDir(savedPath).removeRecursively();
        QFile savedBlocker(savedPath);
        CHECK(savedBlocker.open(QIODevice::WriteOnly));
        savedBlocker.write("not a directory");
        savedBlocker.close();
        CHECK(QFileInfo(savedPath).isFile());

        g_lastToast.clear();
        g_lastToastTone.clear();
        const bool ok = r.saveImage(0);
        CHECK(ok == false);                        // 失败分支真实进入
        CHECK(!QDir(savedPath).exists());          // 没有把占位文件当目录写进去
        CHECK(g_lastToastTone == QStringLiteral("danger"));
        CHECK(QFileInfo(savedPath).isFile());      // 占位文件未被破坏

        // 清掉占位后恢复：下载根仍可用，saveImage 能正常保存。
        CHECK(QFile::remove(savedPath));
        CHECK(r.saveImage(0) == true);
        CHECK(QDir(savedPath).exists());
        CHECK(DownloadManager::SetRoot(dlRoot) == true);   // 还原
        CHECK(DownloadManager::Root() == dlRoot);
    }

    // ======================================================== 跨章节连续阅读
    Begin("RDR-N06 章节列表构建与当前章定位");
    {
        r.open(QStringLiteral("ch-2"), QStringLiteral("第2话"));
        CHECK(r.chapterId() == QStringLiteral("ch-2"));
        CHECK(r.chapters().isEmpty());       // 章节列表要等 ChapterReady
        CHECK(r.chapterIndex() == -1);
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);

        JmChapterDetail detail;
        detail.id = QStringLiteral("ch-2");
        detail.name = QStringLiteral("第2话");
        detail.siblings = Chapters({QStringLiteral("ch-1"), QStringLiteral("ch-2"),
                                    QStringLiteral("ch-3")},
                                   {QStringLiteral("第1话"), QStringLiteral("第2话"),
                                    QStringLiteral("第3话")});
        emit Api()->ChapterReady(true, detail, QString());

        CHECK(r.chapters().size() == 3);
        CHECK(r.chapterIndex() == 1);        // 当前章是第 2 话
        CHECK(r.hasPrevChapter() == true);
        CHECK(r.hasNextChapter() == true);
        CHECK(r.chapters().at(1).toMap().value(QStringLiteral("name")).toString()
              == QStringLiteral("第2话"));
    }

    Begin("RDR-E11 别的章节的 series 晚到不会覆盖当前章");
    {
        JmChapterDetail stale;
        stale.id = QStringLiteral("ch-999");   // 不是当前章
        stale.name = QStringLiteral("别的本子");
        stale.siblings = Chapters({QStringLiteral("x1"), QStringLiteral("x2")},
                                  {QStringLiteral("X1"), QStringLiteral("X2")});
        emit Api()->ChapterReady(true, stale, QString());
        CHECK(r.chapters().size() == 3);       // 仍然是当前章的列表
        CHECK(r.chapterIndex() == 1);

        // 失败的 ChapterReady 也不能污染
        JmChapterDetail failed;
        failed.id = QStringLiteral("ch-2");
        emit Api()->ChapterReady(false, failed, QStringLiteral("加载失败"));
        CHECK(r.chapters().size() == 3);
        CHECK(r.chapterIndex() == 1);
    }

    Begin("RDR-N07 上一章 / 下一章");
    {
        CHECK(r.openPrevChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-1"));
        CHECK(r.loading() == true);           // 走的是在线 open
        // 换章后章节列表被清空，等这一章的 ChapterReady 重建
        CHECK(r.chapters().isEmpty());
        CHECK(r.chapterIndex() == -1);

        JmChapterDetail d1;
        d1.id = QStringLiteral("ch-1");
        d1.name = QStringLiteral("第1话");
        d1.siblings = Chapters({QStringLiteral("ch-1"), QStringLiteral("ch-2"),
                                QStringLiteral("ch-3")},
                               {QStringLiteral("第1话"), QStringLiteral("第2话"),
                                QStringLiteral("第3话")});
        emit Api()->ChapterReady(true, d1, QString());
        CHECK(r.chapterIndex() == 0);
        CHECK(r.hasPrevChapter() == false);   // 已是第一章
        CHECK(r.hasNextChapter() == true);

        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-2"));
        JmChapterDetail d2;
        d2.id = QStringLiteral("ch-2");
        d2.name = QStringLiteral("第2话");
        d2.siblings = d1.siblings;
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapterIndex() == 1);
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("ch-3"));
    }

    Begin("RDR-E10 章节列表未就绪 / 越界时返回 false，不重开第一章");
    {
        r.open(QStringLiteral("ch-x"), QStringLiteral("未就绪"));
        CHECK(r.chapters().isEmpty());
        CHECK(r.chapterIndex() == -1);
        // chapterIndex_ = -1 时不能拿 -1+1 去重开第 0 章
        CHECK(r.openNextChapter() == false);
        CHECK(r.openPrevChapter() == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));   // 没有被改掉

        // 边界：第一章没有上一章，最后一章没有下一章
        JmChapterDetail d;
        d.id = QStringLiteral("ch-x");
        d.name = QStringLiteral("唯一章");
        d.siblings = Chapters({QStringLiteral("ch-x")}, {QStringLiteral("唯一章")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);
        CHECK(r.chapterIndex() == 0);
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);
        CHECK(r.openPrevChapter() == false);
        CHECK(r.openNextChapter() == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));

        // openChapterAt 越界
        CHECK(r.openChapterAt(-1) == false);
        CHECK(r.openChapterAt(1) == false);
        CHECK(r.openChapterAt(99999) == false);
        CHECK(r.chapterId() == QStringLiteral("ch-x"));
    }

    Begin("RDR-E09 series 为空 / 缺当前章 / 混入空 id");
    {
        // series 为空：至少要有当前章，否则界面永远没有章节信息
        r.open(QStringLiteral("solo"), QStringLiteral("单章"));
        JmChapterDetail d;
        d.id = QStringLiteral("solo");
        d.name = QStringLiteral("单章");
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);
        CHECK(r.chapterIndex() == 0);
        CHECK(r.chapters().at(0).toMap().value(QStringLiteral("id")).toString()
              == QStringLiteral("solo"));

        // series 里没有当前章：必须补上，否则「上/下一章」定位会错位
        r.open(QStringLiteral("cur"), QStringLiteral("当前章"));
        JmChapterDetail d2;
        d2.id = QStringLiteral("cur");
        d2.name = QStringLiteral("当前章");
        d2.siblings = Chapters({QStringLiteral("a"), QStringLiteral("b")},
                               {QStringLiteral("A"), QStringLiteral("B")});
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapters().size() == 3);       // a, b + 补上的 cur
        CHECK(r.chapterIndex() == 2);          // 补上的那条排在最后
        CHECK(r.chapters().at(2).toMap().value(QStringLiteral("id")).toString()
              == QStringLiteral("cur"));

        // series 里混进空 id：必须丢弃
        r.open(QStringLiteral("mix"), QStringLiteral("混合"));
        JmChapterDetail d3;
        d3.id = QStringLiteral("mix");
        d3.name = QStringLiteral("混合");
        d3.siblings = Chapters({QStringLiteral("ok1"), QString(), QStringLiteral("ok2")},
                               {QStringLiteral("OK1"), QStringLiteral("空"), QStringLiteral("OK2")});
        emit Api()->ChapterReady(true, d3, QString());
        CHECK(r.chapters().size() == 3);       // ok1, ok2, mix（空 id 被丢）
        for (const QVariant &v : r.chapters()) {
            CHECK(!v.toMap().value(QStringLiteral("id")).toString().isEmpty());
        }
    }

    Begin("RDR-E14 连续跳章（幂等与越界）");
    {
        r.open(QStringLiteral("c1"), QStringLiteral("C1"));
        JmChapterDetail d;
        d.id = QStringLiteral("c1");
        d.name = QStringLiteral("C1");
        d.siblings = Chapters({QStringLiteral("c1"), QStringLiteral("c2"), QStringLiteral("c3")},
                              {QStringLiteral("C1"), QStringLiteral("C2"), QStringLiteral("C3")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapterIndex() == 0);

        // 连跳两次「下一章」：第二次因为列表被 open() 清空而返回 false（安全）
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("c2"));
        CHECK(r.openNextChapter() == false);   // 列表未重建，不能盲目再跳
        CHECK(r.chapterId() == QStringLiteral("c2"));

        // 重建列表后可以继续
        JmChapterDetail d2 = d;
        d2.id = QStringLiteral("c2");
        emit Api()->ChapterReady(true, d2, QString());
        CHECK(r.chapterIndex() == 1);
        CHECK(r.openNextChapter() == true);
        CHECK(r.chapterId() == QStringLiteral("c3"));

        // 重复 open 同一章（幂等）
        r.open(QStringLiteral("c3"), QStringLiteral("C3"));
        JmChapterDetail d3 = d;
        d3.id = QStringLiteral("c3");
        emit Api()->ChapterReady(true, d3, QString());
        CHECK(r.chapterIndex() == 2);
        CHECK(r.hasNextChapter() == false);
        CHECK(r.openNextChapter() == false);
    }

    Begin("RDR-E17 换成本地阅读时清掉在线章节列表");
    {
        r.open(QStringLiteral("online"), QStringLiteral("在线"));
        JmChapterDetail d;
        d.id = QStringLiteral("online");
        d.name = QStringLiteral("在线");
        d.siblings = Chapters({QStringLiteral("online")}, {QStringLiteral("在线")});
        emit Api()->ChapterReady(true, d, QString());
        CHECK(r.chapters().size() == 1);

        r.openLocal(ch1);
        CHECK(r.chapters().isEmpty());       // 本地不是在线章节
        CHECK(r.chapterIndex() == -1);
        CHECK(r.chapterId().isEmpty());
        CHECK(r.hasPrevChapter() == false);
        CHECK(r.hasNextChapter() == false);

        r.openLocalMany(DirsOf({ch1}, {QStringLiteral("第1话")}));
        CHECK(r.chapters().isEmpty());
        CHECK(r.localChapters().size() == 1);
    }

    Begin("RDR-N11 close 后状态收口");
    {
        r.openLocal(ch1);
        CHECK(r.pages().size() == 3);
        r.close();
        CHECK(r.loading() == false);
        CHECK(r.srBusy() == false);
    }

    // ======================================================== 超分（真实推理）
    // 需要 onnxruntime + 模型文件（JM_ORT_DIR / JM_SR_MODEL_DIR，或程序目录）。
    // 没有就跳过：这一段只验证接线与状态机，不验证推理本身能否跑通。
    Begin("SR-00 超分可用性探测");
    QString srWhy;
    const bool srReady = SrEngine::CanAttempt(&srWhy);
    std::printf("   CanAttempt=%d why='%s' model='%s' scale=%d\n", int(srReady),
                qPrintable(srWhy), qPrintable(SrEngine::CurrentModel()), r.srScale());
    std::printf("   backend: %s\n", qPrintable(SrEngine::BackendReport()));
    if (!srReady) {
        std::printf("SKIP: 超分不可用（%s）\n", qPrintable(srWhy));
        // 这些用例依赖真实推理；缺 ORT / 模型时不执行，逐项记 SKIP（整体 ENV=3）。
        static const char *const kSrCases[] = {
            "SR-N01", "SR-N02", "SR-N03", "SR-N04", "SR-E01",
            "SR-E02", "SR-N06", "SR-N07", "SR-N08",
        };
        for (const char *id : kSrCases)
            Skip(id, srWhy);
    } else {
        const QString srDir = QDir(root.path()).filePath(QStringLiteral("srpages"));
        CHECK(SeedImages(srDir, 2) == 2);
        const int scale = qMax(1, r.srScale());

        Begin("SR-N01 本张超分：真实推理并顶替原图");
        {
            r.openLocal(srDir);
            CHECK(r.pages().size() == 2);
            g_lastToast.clear();
            g_lastToastTone.clear();
            r.toggleSr(0);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 180000));
            CHECK(r.srActive(0));
            CHECK(!r.srPaths().value(0).isEmpty());
            CHECK(r.srPending(0) == false);
            const QImage up(r.srPaths().value(0));
            CHECK(!up.isNull());
            CHECK(up.width() == 8 * scale && up.height() == 8 * scale);
            CHECK(g_lastToastTone == QStringLiteral("success"));
            std::printf("   sr path=%s status=%s\n", qPrintable(r.srPaths().value(0)),
                        qPrintable(SrEngine::Status()));
            std::printf("   backend detail: %s\n", qPrintable(SrEngine::BackendDetail()));
        }

        Begin("SR-N02 再次触发同一页 = 取消并回到原图");
        {
            r.toggleSr(0);
            CHECK(r.srActive(0) == false);
            CHECK(r.srPaths().value(0).isEmpty());
            CHECK(r.srBusy() == false);
        }

        Begin("SR-N03 取消后重发命中缓存（同一模型/倍数/页序不重算）");
        {
            r.toggleSr(0);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 180000));
            CHECK(r.srActive(0));
            const QString cached = r.srPaths().value(0);
            CHECK(!cached.isEmpty());
            CHECK(QFileInfo::exists(cached));
        }

        Begin("SR-N04 自动超分：已到货的页全部排队跑完");
        {
            r.cancelSrAll();
            CHECK(r.srAnyActive() == false);
            r.setAutoSr(true);
            const bool all = WaitFor(
                [&r] { return r.srActive(0) && r.srActive(1) && !r.srBusy(); }, 240000);
            CHECK(all);
            CHECK(r.srActive(0) && r.srActive(1));
            r.setAutoSr(false);
            r.cancelSrAll();
            CHECK(r.srAnyActive() == false);
        }

        Begin("SR-E01 越界页号：空操作，不崩不改状态");
        {
            r.openLocal(srDir);
            const QStringList pagesBefore = r.pages();
            r.toggleSr(-1);
            r.toggleSr(99);
            r.toggleSr(pagesBefore.size());
            CHECK(r.srBusy() == false);
            CHECK(r.srAnyActive() == false);
            CHECK(r.pages() == pagesBefore);
        }

        Begin("SR-E02 源文件缺失：如实失败，不写超分路径");
        {
            r.openLocal(srDir);
            CHECK(r.pages().size() == 2);
            const QString victim = r.pages().at(1);
            QFile::remove(victim);
            g_lastToast.clear();
            g_lastToastTone.clear();
            r.toggleSr(1);
            CHECK(WaitFor([&r] { return !r.srBusy(); }, 60000));
            CHECK(r.srActive(1) == false);
            CHECK(r.srPaths().value(1).isEmpty());
            CHECK(g_lastToastTone == QStringLiteral("danger"));
        }

        Begin("SR-N06 webp 源图能超分（Qt 无 qwebp 插件，走内嵌解码器）");
        {
            const QString src = RepoFile(QStringLiteral("docs/testdata/cover.webp"));
            const QString dir = QDir(root.path()).filePath(QStringLiteral("srwebp"));
            QDir().mkpath(dir);
            const QString dst = QDir(dir).filePath(QStringLiteral("cover.webp"));
            const bool copied = QFileInfo::exists(src) && QFile::copy(src, dst);
            CHECK(copied);
            if (copied) {
                r.openLocal(dir);
                CHECK(r.pages().size() == 1);
                g_lastToast.clear();
                g_lastToastTone.clear();
                r.toggleSr(0);
                CHECK(WaitFor([&r] { return !r.srBusy(); }, 300000));
                CHECK(r.srActive(0));
                const QImage up(r.srPaths().value(0));
                CHECK(!up.isNull());
                CHECK(g_lastToastTone == QStringLiteral("success"));
                r.cancelSrAll();
            }
        }

        Begin("SR-N07 偏好模型没装时回退到已安装模型（不把超分判成不可用）");
        {
            // 只留一个模型文件的目录：声明表里的其它模型在这里都"没装"
            const QString only = QDir(root.path()).filePath(QStringLiteral("only-model"));
            QDir().mkpath(only);
            const QString cur = SrEngine::ModelPath();
            const bool copied = !cur.isEmpty()
                                && QFile::copy(cur, QDir(only).filePath(QFileInfo(cur).fileName()));
            CHECK(copied);
            if (copied) {
                const QByteArray prevDir = qgetenv("JM_SR_MODEL_DIR");
                qputenv("JM_SR_MODEL_DIR", QDir::toNativeSeparators(only).toUtf8());
                {
                    QSettings s(IniPath(), QSettings::IniFormat);
                    // 声明表里有、这个目录里没有的模型
                    s.setValue(QStringLiteral("ui/srModelName"),
                               QStringLiteral("Real-ESRGAN x4plus 4x"));
                    s.sync();
                }
                SrEngine::ReleaseForIdle();   // 清掉进程内已选模型，回到"只读 ui.ini"
                QString why;
                CHECK(SrEngine::CanAttempt(&why) == true);
                CHECK(SrEngine::CurrentModel() != QStringLiteral("Real-ESRGAN x4plus 4x"));
                bool installed = false;
                const QVector<SrEngine::ModelInfo> cat = SrEngine::Catalog();
                for (const SrEngine::ModelInfo &m : cat) {
                    if (m.name == SrEngine::CurrentModel() && m.installed)
                        installed = true;
                }
                CHECK(installed);
                std::printf("   fallback model='%s' why='%s'\n",
                            qPrintable(SrEngine::CurrentModel()), qPrintable(why));
                {
                    QSettings s(IniPath(), QSettings::IniFormat);
                    s.remove(QStringLiteral("ui/srModelName"));
                    s.sync();
                }
                if (prevDir.isEmpty())
                    qunsetenv("JM_SR_MODEL_DIR");
                else
                    qputenv("JM_SR_MODEL_DIR", prevDir);
            }
        }

        Begin("SR-N08 选模型落盘 ui.ini（重启 / 释放会话后仍生效）");
        {
            const QString model = SrEngine::CurrentModel();
            CHECK(SrEngine::SetModel(model) == true);
            {
                QSettings s(IniPath(), QSettings::IniFormat);
                CHECK(s.value(QStringLiteral("ui/srModelName")).toString() == model);
                s.remove(QStringLiteral("ui/srModelName"));
                s.sync();
            }
        }
    }

    // ======================================================== D-07 在线章节与换章竞态
    // 本地 TLS 夹具（真实 FetchChapter 解密 + ParseChapterPayload + PageLoader QNAM）：
    // 页图全部测试内确定性生成，不依赖 gitignored 的 tools/e2e/testdata；
    // pages_long / pages_huge 语义参考 tools/e2e/gen_testdata.py 契约（多页长章 /
    // 大尺寸页），为控制运行时长分别取 40 页与 3×1600x2400。
    Begin("OL-00 在线用例前置：既有队列排空 + 本地 TLS 夹具启动");
    PageLoader *loader = AppContext::I().pages();
    CHECK(loader != nullptr);
    r.close();                 // 取消既有在线用例遗留的 PageLoader 挂起状态
    if (!srvOk) {
        static const char *const kOnlineCases[] = {
            "OL-N01", "OL-N02", "OL-N03", "OL-N04", "OL-N05",
            "OL-E01", "OL-E02", "OL-E03", "OL-E04", "OL-E05",
            "OL-E06", "OL-E07", "OL-E08", "OL-E09", "OL-E10", "OL-E11",
        };
        for (const char *id : kOnlineCases)
            Skip(id, QStringLiteral("本地 TLS 夹具不可用（backend=%1）")
                          .arg(QSslSocket::activeBackend()));
    } else {
        CHECK(srv.HostPort().startsWith(QStringLiteral("127.0.0.1:")));
        const bool preIdle = WaitFor([] { return Api()->Idle(); }, 15000);
        CHECK(preIdle);
        r.openLocal(ch1);          // 复位 ReaderVm（不残留上一段的在线章节状态）
        Api()->SetDomains({srv.HostPort()});
        Api()->SetImageDomains({srv.HostPort()});

        struct FinEv
        {
            bool ok;
            QString label;
            QStringList files;
            QString error;
        };
        struct ProgEv
        {
            int done;
            int total;
        };
        struct ReadyEv
        {
            int index;
            int total;
            QString path;
        };
        QVector<FinEv> fin;
        QVector<ProgEv> prog;
        QVector<ReadyEv> ready;
        QStringList events;   // P:done/total / R:index / F:ok，用于断言信号顺序
        QObject::connect(loader, &PageLoader::Finished, loader,
                         [&](bool ok, const QString &label, const QStringList &files,
                             const QString &error) {
                             fin.append(FinEv{ok, label, files, error});
                             events << QStringLiteral("F:%1").arg(ok ? 1 : 0);
                         });
        QObject::connect(loader, &PageLoader::Progress, loader,
                         [&](int done, int total) {
                             prog.append(ProgEv{done, total});
                             events << QStringLiteral("P:%1/%2").arg(done).arg(total);
                         });
        QObject::connect(loader, &PageLoader::PageReady, loader,
                         [&](int index, int total, const QString &path) {
                             ready.append(ReadyEv{index, total, path});
                             events << QStringLiteral("R:%1").arg(index);
                         });
        auto ResetEvents = [&] {
            fin.clear();
            prog.clear();
            ready.clear();
            events.clear();
        };
        auto WaitFinished = [&](int timeoutMs) {
            return WaitFor([&] { return !fin.isEmpty(); }, timeoutMs);
        };
        auto ChapterDir = [&](const QString &cid) {
            return QDir(pageCacheRoot).filePath(QStringLiteral("v2/") + cid);
        };
        auto JpgsIn = [](const QString &dir) {
            return QDir(dir).entryList(QStringList{QStringLiteral("*.jpg")}, QDir::Files,
                                       QDir::Name);
        };
        using SiblingList = QVector<QPair<QString, QString>>;
        auto AddChapter = [&](const QString &cid, int pages, int w, int h, int seedBase,
                              const SiblingList &series, int pageDelayMs) {
            QStringList names;
            for (int i = 1; i <= pages; ++i)
                names << PageFileName(i);
            srv.SetChapter(cid, names, series);
            for (int i = 1; i <= pages; ++i)
                srv.SetPage(cid, PageFileName(i), MakePngBytes(w, h, seedBase + i),
                            pageDelayMs);
        };
        auto ProgressMonotonic = [&](int total, int *finalDone) {
            int prev = -1;
            bool mono = true;
            for (const ProgEv &e : prog) {
                if (e.total != total)
                    continue;
                if (e.done < prev)
                    mono = false;
                prev = e.done;
            }
            if (finalDone)
                *finalDone = prev;
            return mono;
        };

        // ---------------------------------------------------- OL-N01 在线章节成功
        Begin("OL-N01 在线章节成功：真实 FetchChapter → 页图下载 → 落盘缓存 → 信号序列");
        {
            const QString cid = QStringLiteral("7001");
            AddChapter(cid, 3, 160, 120, 1,
                       SiblingList{{cid, QStringLiteral("第1话")},
                                   {QStringLiteral("7002"), QStringLiteral("第2话")}},
                       0);
            const int tplBefore = srv.TemplateCount();
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("第1话"));
            CHECK(r.loading() == true);
            CHECK(r.chapterId() == cid);
            CHECK(r.pages().isEmpty());
            const bool done = WaitFinished(15000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                const FinEv ev = fin.first();
                CHECK(ev.ok == true);
                CHECK(ev.label == QStringLiteral("第1话"));
                CHECK(ev.files.size() == 3);
                CHECK(ev.error.isEmpty());
                // /chapter 走真实 TLS + token + AES 解密；第二跳取 scramble_id
                CHECK(srv.ChapterCount(cid) == chBefore + 1);
                CHECK(srv.TemplateCount() == tplBefore + 1);
                CHECK(srv.SawValidToken());
                CHECK(srv.TemplateTokenOk());
                // 页图请求带 Referer / 图床头，每页只下一次
                CHECK(srv.SawImageHeaders());
                for (int i = 1; i <= 3; ++i) {
                    CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(i))) == 1);
                }
                // ReaderVm 收口
                CHECK(r.loading() == false);
                CHECK(r.error().isEmpty());
                CHECK(r.pages().size() == 3);
                CHECK(r.total() == 3);
                CHECK(r.done() == 3);
                // 章节列表来自真实 /chapter 的 series（autoNextChapter 的前提）
                CHECK(r.chapters().size() == 2);
                CHECK(r.chapterIndex() == 0);
                CHECK(r.hasNextChapter() == true);
                // 落盘缓存：路径、数量、可解码、尺寸与源页一致
                const QString dir = ChapterDir(cid);
                CHECK(QFileInfo::exists(QDir(dir).filePath(QStringLiteral(".scramble-v"))));
                CHECK(JpgsIn(dir).size() == 3);
                for (int i = 1; i <= 3; ++i) {
                    const QString p = QDir(dir).filePath(
                        QStringLiteral("%1.jpg").arg(i, 5, 10, QLatin1Char('0')));
                    CHECK(r.pages().value(i - 1) == p);
                    const QFileInfo fi(p);
                    CHECK(fi.exists() && fi.size() > 1024);
                    const QImage img(p);
                    CHECK(!img.isNull() && img.width() == 160 && img.height() == 120);
                }
                // PageReady 恰好 3 次（索引 0..2 各一次）；Progress 单调且终值 (3,3)
                CHECK(ready.size() == 3);
                int seenMask = 0;
                for (const ReadyEv &e : ready) {
                    if (e.index >= 0 && e.index < 3)
                        seenMask |= (1 << e.index);
                    CHECK(e.total == 3);
                    CHECK(e.path.startsWith(dir));
                }
                CHECK(seenMask == 7);
                int finalDone = -1;
                CHECK(ProgressMonotonic(3, &finalDone));
                CHECK(finalDone == 3);
                CHECK(!prog.isEmpty() && prog.last().done == 3 && prog.last().total == 3);
                // 单页先交付：PageReady 都在 Finished 之前，Finished 是最后一个事件
                CHECK(!events.isEmpty() && events.last() == QStringLiteral("F:1"));
                const int finishIdx = events.indexOf(QStringLiteral("F:1"));
                int readyAfter = 0;
                for (int i = finishIdx + 1; i < events.size(); ++i) {
                    if (events.at(i).startsWith(QLatin1String("R:")))
                        ++readyAfter;
                }
                CHECK(readyAfter == 0);
            }
        }

        // ---------------------------------------------------- OL-N02 缓存命中
        Begin("OL-N02 缓存命中不重下，done 不超 total（缓存页不重复计数）");
        {
            const QString cid = QStringLiteral("7001");
            const int chBefore = srv.ChapterCount(cid);
            int reqBefore[3] = {0, 0, 0};
            for (int i = 1; i <= 3; ++i)
                reqBefore[i - 1] =
                    srv.Count(OnlineFixture::PagePath(cid, PageFileName(i)));
            ResetEvents();
            r.open(cid, QStringLiteral("第1话"));
            const bool done = WaitFinished(8000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == true);
                CHECK(fin.first().files.size() == 3);
                CHECK(fin.first().error.isEmpty());
                // 页图不再请求（/chapter 仍会重新取一次）
                for (int i = 1; i <= 3; ++i) {
                    CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(i)))
                          == reqBefore[i - 1]);
                }
                CHECK(srv.ChapterCount(cid) == chBefore + 1);
                CHECK(r.pages().size() == 3);
                CHECK(r.total() == 3);
                CHECK(r.done() == 3);   // 修复点：曾因 Progress+PageReady 二次计数变成 6
                CHECK(ready.size() == 3);
                // 缓存命中页在 StartImages 就交付：先 Progress(3,3)，再 PageReady，最后 Finished
                const int p33 = events.indexOf(QStringLiteral("P:3/3"));
                const int r0 = events.indexOf(QStringLiteral("R:0"));
                CHECK(p33 >= 0);
                CHECK(r0 > p33);
                CHECK(events.last() == QStringLiteral("F:1"));
                CHECK(events.count(QStringLiteral("F:1")) == 1);
            }
        }

        // ---------------------------------------------------- OL-N03 跨章 autoNextChapter
        Begin("OL-N03 跨章 autoNextChapter 链路：series → hasNextChapter → openChapterAt");
        {
            const SiblingList series{
                {QStringLiteral("7020"), QStringLiteral("第1话")},
                {QStringLiteral("7021"), QStringLiteral("第2话")},
                {QStringLiteral("7022"), QStringLiteral("第3话")}};
            AddChapter(QStringLiteral("7020"), 2, 160, 120, 600, series, 0);
            AddChapter(QStringLiteral("7021"), 2, 160, 120, 610, series, 0);
            AddChapter(QStringLiteral("7022"), 2, 160, 120, 620, series, 0);

            ResetEvents();
            r.open(QStringLiteral("7020"), QStringLiteral("第1话"));
            CHECK(WaitFinished(12000));
            CHECK(fin.size() == 1 && fin.first().ok && fin.first().files.size() == 2);
            CHECK(r.chapters().size() == 3);
            CHECK(r.chapterIndex() == 0);
            CHECK(r.hasNextChapter() == true);
            CHECK(r.pages().size() == 2);

            // QML PageReader.qml autoNextChapter 的在线分支：
            // if (!Reader.hasNextChapter) return false; return openChapter(Reader.chapterIndex + 1)
            ResetEvents();
            CHECK(r.openChapterAt(r.chapterIndex() + 1) == true);
            CHECK(r.chapterId() == QStringLiteral("7021"));
            CHECK(r.loading() == true);
            CHECK(r.chapters().isEmpty() && r.chapterIndex() == -1);   // 等新章响应重建
            CHECK(WaitFinished(12000));
            CHECK(fin.size() == 1);
            if (!fin.isEmpty()) {
                CHECK(fin.first().ok == true);
                CHECK(fin.first().label == QStringLiteral("第2话"));
                CHECK(fin.first().files.size() == 2);
            }
            CHECK(r.chapterIndex() == 1);
            CHECK(r.hasNextChapter() == true);
            CHECK(r.pages().size() == 2);
            CHECK(r.pages().value(0).contains(QStringLiteral("/7021/")));

            // 第三章（最后一章）
            ResetEvents();
            CHECK(r.openChapterAt(r.chapterIndex() + 1) == true);
            CHECK(r.chapterId() == QStringLiteral("7022"));
            CHECK(WaitFinished(12000));
            CHECK(fin.size() == 1 && fin.first().ok);
            CHECK(r.chapterIndex() == 2);
            CHECK(r.hasNextChapter() == false);

            // 已到最后一章：autoNextChapter 的 !hasNextChapter 守卫不触发；
            // 直接拿 chapterIndex+1 调 openChapterAt / openNextChapter 必须安全返回 false 且不循环
            const int chCountBefore = srv.ChapterCount(QStringLiteral("7022"));
            CHECK(r.openChapterAt(r.chapterIndex() + 1) == false);
            CHECK(r.openNextChapter() == false);
            CHECK(r.chapterId() == QStringLiteral("7022"));
            CHECK(r.loading() == false);
            PumpFor(200);
            CHECK(srv.ChapterCount(QStringLiteral("7022")) == chCountBefore);
            CHECK(r.chapterId() == QStringLiteral("7022"));
        }

        // ---------------------------------------------------- OL-N04 大量图（pages_long）
        Begin("OL-N04 大量图（pages_long 语义 40 页）：并发受限、Progress 单调、无死锁");
        {
            const QString cid = QStringLiteral("7010");
            AddChapter(cid, 40, 160, 120, 100,
                       SiblingList{{cid, QStringLiteral("长篇")}}, 25);
            srv.ResetMaxActive();
            ResetEvents();
            QElapsedTimer timer;
            timer.start();
            r.open(cid, QStringLiteral("长篇"));
            const bool done = WaitFinished(30000);
            const qint64 elapsed = timer.elapsed();
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                if (!fin.isEmpty()) {
                    CHECK(fin.first().ok == true);
                    CHECK(fin.first().files.size() == 40);
                    CHECK(fin.first().error.isEmpty());
                }
                CHECK(r.loading() == false);
                CHECK(r.error().isEmpty());
                CHECK(r.pages().size() == 40);
                CHECK(r.total() == 40);
                CHECK(r.done() == 40);
                const QString dir = ChapterDir(cid);
                CHECK(JpgsIn(dir).size() == 40);
                int decodable = 0;
                for (int i = 0; i < 40; ++i) {
                    const QImage img(r.pages().value(i));
                    if (!img.isNull() && img.width() == 160 && img.height() == 120)
                        ++decodable;
                }
                CHECK(decodable == 40);
                // 每页恰好请求一次；没有逃逸请求
                int reqOnce = 0;
                for (int i = 1; i <= 40; ++i) {
                    if (srv.Count(OnlineFixture::PagePath(cid, PageFileName(i))) == 1)
                        ++reqOnce;
                }
                CHECK(reqOnce == 40);
                CHECK(srv.PageTotal(cid) == 40);
                // 并发受限：观察到真实并发（>=2）且不超过 6（当前实现 kMaxInFlight=3）
                CHECK(srv.MaxActivePages() >= 2);
                CHECK(srv.MaxActivePages() <= 6);
                std::printf("   peak concurrent pages=%d elapsed=%lldms\n",
                            srv.MaxActivePages(), static_cast<long long>(elapsed));
                // PageReady 覆盖 0..39 各一次
                CHECK(ready.size() == 40);
                QVector<int> cnt(40, 0);
                for (const ReadyEv &e : ready) {
                    if (e.index >= 0 && e.index < 40)
                        cnt[e.index] += 1;
                }
                bool eachOnce = true;
                for (int c : cnt) {
                    if (c != 1)
                        eachOnce = false;
                }
                CHECK(eachOnce);
                int finalDone = -1;
                CHECK(ProgressMonotonic(40, &finalDone));
                CHECK(finalDone == 40);
                CHECK(events.last() == QStringLiteral("F:1"));
            }
        }

        // ---------------------------------------------------- OL-N05 大页（pages_huge）
        Begin("OL-N05 大页（pages_huge 语义 3 页 1600x2400）：解码/落盘/缓存复用");
        {
            const QString cid = QStringLiteral("7011");
            const int w = 1600;
            const int h = 2400;
            AddChapter(cid, 3, w, h, 500, SiblingList{}, 0);
            ResetEvents();
            r.open(cid, QStringLiteral("大页章"));
            const bool done = WaitFinished(60000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                if (!fin.isEmpty()) {
                    CHECK(fin.first().ok == true);
                    CHECK(fin.first().files.size() == 3);
                    CHECK(fin.first().error.isEmpty());
                }
                CHECK(r.pages().size() == 3);
                CHECK(r.total() == 3);
                CHECK(r.done() == 3);
                CHECK(JpgsIn(ChapterDir(cid)).size() == 3);
                int okDims = 0;
                for (int i = 0; i < 3; ++i) {
                    const QString p = r.pages().value(i);
                    CHECK(QFileInfo(p).size() > 1024);
                    const QImage img(p);
                    if (!img.isNull() && img.width() == w && img.height() == h)
                        ++okDims;
                }
                CHECK(okDims == 3);
                // 再次加载命中缓存：大页不重下
                const int req1 = srv.Count(OnlineFixture::PagePath(cid, PageFileName(1)));
                ResetEvents();
                r.open(cid, QStringLiteral("大页章"));
                CHECK(WaitFinished(12000));
                CHECK(fin.size() == 1 && fin.first().ok && fin.first().files.size() == 3);
                CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(1))) == req1);
            }
        }

        // ---------------------------------------------------- OL-E01 /chapter 失败
        Begin("OL-E01 /chapter 失败（HTTP 500）：Finished(false) 带错误，不建缓存");
        {
            const QString cid = QStringLiteral("7003");
            srv.SetChapterRaw(cid, QByteArrayLiteral("maintenance"),
                              QByteArrayLiteral("text/plain"), 500);
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("失败章"));
            const bool done = WaitFinished(8000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().label == QStringLiteral("失败章"));
                CHECK(fin.first().files.isEmpty());
                CHECK(!fin.first().error.isEmpty());
                CHECK(fin.first().error.contains(QStringLiteral("500")));
                CHECK(srv.ChapterCount(cid) == chBefore + 1);
                CHECK(srv.PageTotal(cid) == 0);
                CHECK(ready.isEmpty());
                CHECK(JpgsIn(ChapterDir(cid)).isEmpty());
                CHECK(r.loading() == false);
                CHECK(r.error() == fin.first().error);
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
            }
        }

        // ---------------------------------------------------- OL-E02 页图全失败
        Begin("OL-E02 页图全失败：404 / 解码失败 / 连接失败 → Finished(false)，不留半成品");
        {
            // (a) 页 404（未注册页图规则）
            const QString cid = QStringLiteral("7004");
            srv.SetChapter(cid, QStringList{PageFileName(1), PageFileName(2)});
            ResetEvents();
            r.open(cid, QStringLiteral("全404"));
            const bool done404 = WaitFinished(8000);
            CHECK(done404);
            if (done404) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().files.isEmpty());
                CHECK(!fin.first().error.isEmpty());
                CHECK(fin.first().error != QStringLiteral("decode failed"));
                CHECK(ready.isEmpty());
                for (int i = 1; i <= 2; ++i) {
                    CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(i))) == 1);
                }
                CHECK(JpgsIn(ChapterDir(cid)).isEmpty());
                CHECK(r.loading() == false);
                CHECK(r.error() == fin.first().error);
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
            }
            // (b) 200 但内容不是图片 → decode failed
            const QString cidBad = QStringLiteral("7007");
            const QByteArray garbage = QByteArrayLiteral("<html><body>")
                                       + QByteArray(400, 'x') + QByteArrayLiteral("</body></html>");
            srv.SetChapter(cidBad, QStringList{PageFileName(1), PageFileName(2)});
            srv.SetPage(cidBad, PageFileName(1), garbage);
            srv.SetPage(cidBad, PageFileName(2), garbage);
            ResetEvents();
            r.open(cidBad, QStringLiteral("坏图章"));
            const bool doneDecode = WaitFinished(8000);
            CHECK(doneDecode);
            if (doneDecode) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().files.isEmpty());
                CHECK(fin.first().error == QStringLiteral("decode failed"));
                CHECK(ready.isEmpty());
                CHECK(JpgsIn(ChapterDir(cidBad)).isEmpty());
                CHECK(r.loading() == false);
                CHECK(r.error() == QStringLiteral("decode failed"));
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
            }
            // (c) 连接失败：/chapter 正常，页图 URL 指向本机死端口
            const QString cidConn = QStringLiteral("7005");
            srv.SetChapter(cidConn, QStringList{PageFileName(1), PageFileName(2)});
            Api()->SetImageDomains({QStringLiteral("127.0.0.1:1")});
            ResetEvents();
            r.open(cidConn, QStringLiteral("连接失败章"));
            const bool doneConn = WaitFinished(12000);
            Api()->SetImageDomains({srv.HostPort()});   // 还原图床域
            CHECK(doneConn);
            if (doneConn) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().files.isEmpty());
                CHECK(!fin.first().error.isEmpty());
                CHECK(ready.isEmpty());
                CHECK(JpgsIn(ChapterDir(cidConn)).isEmpty());
                CHECK(r.loading() == false);
                CHECK(r.error() == fin.first().error);
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
            }
        }

        // ---------------------------------------------------- OL-E03 部分失败 + 占位摘除
        Begin("OL-E03 页图部分失败：坏图页不占位，Finished(ok, 缺 1 页)，列表紧凑");
        {
            const QString cid = QStringLiteral("7006");
            srv.SetChapter(cid, QStringList{PageFileName(1), PageFileName(2), PageFileName(3)});
            srv.SetPage(cid, PageFileName(1), MakePngBytes(160, 120, 901));
            // 页 2：200 但内容不是图片（>128B，走解码失败分支）
            srv.SetPage(cid, PageFileName(2),
                        QByteArrayLiteral("<html><body>") + QByteArray(400, 'x')
                            + QByteArrayLiteral("</body></html>"));
            srv.SetPage(cid, PageFileName(3), MakePngBytes(160, 120, 903));
            ResetEvents();
            r.open(cid, QStringLiteral("部分失败章"));
            const bool done = WaitFinished(12000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == true);
                CHECK(fin.first().files.size() == 2);
                CHECK(fin.first().error == QStringLiteral("缺 1 页"));
                // PageReady 只交付成功的 0/2 页；失败页 1 不占位
                CHECK(ready.size() == 2);
                for (const ReadyEv &e : ready) {
                    CHECK(e.index != 1);
                }
                CHECK(r.loading() == false);
                CHECK(r.error().isEmpty());
                // 占位摘除：pages 只剩两张有效图（没有空串占位），索引紧凑
                CHECK(r.pages().size() == 2);
                CHECK(r.total() == 2);
                CHECK(r.done() == 2);
                for (const QString &p : r.pages()) {
                    CHECK(!p.isEmpty());
                    const QImage img(p);
                    CHECK(!img.isNull() && img.width() == 160 && img.height() == 120);
                }
                CHECK(r.pages().value(0).endsWith(QStringLiteral("00001.jpg")));
                CHECK(r.pages().value(1).endsWith(QStringLiteral("00003.jpg")));
                const QString dir = ChapterDir(cid);
                CHECK(JpgsIn(dir).size() == 2);
                CHECK(!QFileInfo::exists(QDir(dir).filePath(QStringLiteral("00002.jpg"))));
                CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(2))) == 1);
                // 进度终值反映成功 2/3（不是 3/3）
                CHECK(!prog.isEmpty() && prog.last().done == 2 && prog.last().total == 3);
            }
        }

        // ---------------------------------------------------- OL-E04 零图章节 / 空 id
        Begin("OL-E04 零图章节：images=[] → 明确失败不崩不挂起；空 chapter id 直接拒绝");
        {
            const QString cid = QStringLiteral("7008");
            srv.SetChapter(cid, QStringList(), SiblingList{{cid, QStringLiteral("空章")}});
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("空章"));
            const bool done = WaitFinished(8000);
            CHECK(done);
            if (done) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().error == QStringLiteral("该章节没有可读页面"));
                CHECK(fin.first().files.isEmpty());
                CHECK(srv.ChapterCount(cid) == chBefore + 1);
                CHECK(srv.PageTotal(cid) == 0);
                CHECK(ready.isEmpty());
                CHECK(JpgsIn(ChapterDir(cid)).isEmpty());
                CHECK(r.loading() == false);
                CHECK(r.error() == QStringLiteral("该章节没有可读页面"));
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
                CHECK(r.chapters().isEmpty());   // 失败响应不建章节列表
                CHECK(r.chapterIndex() == -1);
                CHECK(r.hasNextChapter() == false);
                CHECK(r.openNextChapter() == false);
            }
            // 空 chapter id：Load 立即同步拒绝，不进入 busy、不发请求
            ResetEvents();
            loader->Load(QString(), QStringLiteral("空id"));
            CHECK(fin.size() == 1);
            if (fin.size() == 1) {
                CHECK(fin.first().ok == false);
                CHECK(fin.first().error == QStringLiteral("章节 id 为空"));
                CHECK(fin.first().files.isEmpty());
            }
            CHECK(loader->IsBusy() == false);
        }

        // ---------------------------------------------------- OL-E05 autoNext 边界
        Begin("OL-E05 autoNextChapter 边界：/chapter 失败与 0 图不自动进下一章、不循环");
        {
            // 失败章：series 的列表根本不建（ChapterReady ok=false 被丢弃）
            const QString cid = QStringLiteral("7023");
            srv.SetChapterRaw(cid, QByteArrayLiteral("maintenance"),
                              QByteArrayLiteral("text/plain"), 500);
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("失败章"));
            CHECK(WaitFinished(8000));
            CHECK(fin.size() == 1 && fin.first().ok == false);
            CHECK(r.chapters().isEmpty() && r.chapterIndex() == -1);
            CHECK(r.hasNextChapter() == false);
            CHECK(r.openNextChapter() == false);
            CHECK(r.openChapterAt(0) == false);
            PumpFor(300);
            CHECK(srv.ChapterCount(cid) == chBefore + 1);   // 没有重试循环
            CHECK(r.chapterId() == cid);
            CHECK(r.loading() == false);

            // 0 图章：ChapterReady ok=false（即使带 series），同样不进入下一章
            const QString cidEmpty = QStringLiteral("7024");
            srv.SetChapter(cidEmpty, QStringList(),
                           SiblingList{{QStringLiteral("7024"), QStringLiteral("空章")},
                                       {QStringLiteral("7025"), QStringLiteral("下一话")}});
            ResetEvents();
            r.open(cidEmpty, QStringLiteral("空章"));
            CHECK(WaitFinished(8000));
            CHECK(fin.size() == 1 && fin.first().ok == false
                  && fin.first().error == QStringLiteral("该章节没有可读页面"));
            CHECK(r.chapters().isEmpty() && r.chapterIndex() == -1);
            CHECK(r.hasNextChapter() == false);
            CHECK(r.loading() == false);
            PumpFor(200);
            CHECK(srv.ChapterCount(cidEmpty) == 1);
            CHECK(srv.PageTotal(cidEmpty) == 0);
            CHECK(srv.ChapterCount(QStringLiteral("7025")) == 0);   // 没自动打开下一章
        }

        // ---------------------------------------------------- OL-E06 换章竞态（延迟页图）
        Begin("OL-E06 换章竞态：A 页图延迟中切 B，A 的迟到页回调被 generation 丢弃");
        {
            const QString a = QStringLiteral("7035");
            const QString b = QStringLiteral("7036");
            // A：3 页 160x120，延迟 180ms；B：2 页 200x150，延迟 450ms
            // （A 的迟到回包落在 B 的下载窗口内，验证 B 的进度/落盘不被污染）
            AddChapter(a, 3, 160, 120, 700, SiblingList{}, 180);
            AddChapter(b, 2, 200, 150, 710, SiblingList{}, 450);
            ResetEvents();
            r.open(a, QStringLiteral("A章"));
            const bool aStarted = WaitFor(
                [&] { return srv.Count(OnlineFixture::PagePath(a, PageFileName(1))) >= 1; },
                8000);
            CHECK(aStarted);
            CHECK(r.chapterId() == a);
            CHECK(r.loading() == true);

            ResetEvents();
            r.open(b, QStringLiteral("B章"));   // PageLoader::Load(B) → Cancel(A) + generation++
            CHECK(r.chapterId() == b);
            CHECK(r.loading() == true);
            const bool bDone = WaitFinished(15000);
            CHECK(bDone);
            PumpFor(600);   // 等 A 的迟到回包全部到达并被丢弃
            if (bDone) {
                // B 只完成一次、内容正确；A 没有 Finished 混入
                CHECK(fin.size() == 1);
                const FinEv ev = fin.first();
                CHECK(ev.ok == true);
                CHECK(ev.label == QStringLiteral("B章"));
                CHECK(ev.files.size() == 2);
                CHECK(ev.error.isEmpty());
                int aReady = 0;
                int bReady = 0;
                for (const ReadyEv &e : ready) {
                    if (e.path.contains(QStringLiteral("/") + a + QStringLiteral("/")))
                        ++aReady;
                    if (e.path.contains(QStringLiteral("/") + b + QStringLiteral("/")))
                        ++bReady;
                }
                CHECK(aReady == 0);        // A 的页回调没有写进 B 的结果
                CHECK(bReady == 2);
                CHECK(ready.size() == 2);
                // B 落盘正确（尺寸 200x150）；A 的缓存目录没有任何页
                CHECK(JpgsIn(ChapterDir(b)).size() == 2);
                CHECK(JpgsIn(ChapterDir(a)).isEmpty());
                for (const QString &p : r.pages()) {
                    const QImage img(p);
                    CHECK(!img.isNull() && img.width() == 200 && img.height() == 150);
                }
                // ReaderVm 状态属于 B，未被 A 的迟到回调污染
                CHECK(r.chapterId() == b);
                CHECK(r.loading() == false);
                CHECK(r.error().isEmpty());
                CHECK(r.pages().size() == 2);
                CHECK(r.total() == 2);
                CHECK(r.done() == 2);
                int finalDone = -1;
                CHECK(ProgressMonotonic(2, &finalDone));
                CHECK(finalDone == 2);
                // A 的页请求确实发出过（在途被作废而不是没发）；B 每页只请求一次
                CHECK(srv.PageTotal(a) >= 1);
                CHECK(srv.Count(OnlineFixture::PagePath(b, PageFileName(1))) == 1);
                CHECK(srv.Count(OnlineFixture::PagePath(b, PageFileName(2))) == 1);
            }
        }

        // ---------------------------------------------------- OL-E07 换章竞态（延迟 /chapter）
        Begin("OL-E07 换章竞态：A 的 /chapter 迟到响应被 id 守卫丢弃，不启动 A 下载");
        {
            const QString a = QStringLiteral("7033");
            const QString b = QStringLiteral("7034");
            // A：/chapter 延迟 150ms；B：/chapter 延迟 400ms（保证 A 的响应到达时
            // PageLoader 正处在 B 的等待章节响应态，必须靠 ch.id != chapterId_ 丢弃）
            AddChapter(a, 2, 160, 120, 720, SiblingList{}, 0);
            srv.SetChapterDelay(a, 150);
            AddChapter(b, 2, 160, 120, 730, SiblingList{}, 0);
            srv.SetChapterDelay(b, 400);
            ResetEvents();
            r.open(a, QStringLiteral("A章"));
            const bool aRequested = WaitFor(
                [&] { return srv.ChapterCount(a) >= 1; }, 5000);
            CHECK(aRequested);
            CHECK(r.chapterId() == a);

            ResetEvents();
            r.open(b, QStringLiteral("B章"));
            CHECK(r.chapterId() == b);
            CHECK(WaitFinished(15000));
            PumpFor(500);   // 确保 A 的迟到 /chapter 已到达且被丢弃
            CHECK(fin.size() == 1);
            if (!fin.isEmpty()) {
                CHECK(fin.first().ok == true);
                CHECK(fin.first().label == QStringLiteral("B章"));
                CHECK(fin.first().files.size() == 2);
            }
            CHECK(srv.ChapterCount(a) == 1);
            CHECK(srv.ChapterCount(b) == 1);
            CHECK(srv.PageTotal(a) == 0);              // A 的页图一次都没被启动
            CHECK(JpgsIn(ChapterDir(a)).isEmpty());
            CHECK(r.chapterId() == b);
            CHECK(r.pages().size() == 2);
            CHECK(r.loading() == false);
            CHECK(r.error().isEmpty());
            for (const ReadyEv &e : ready) {
                CHECK(e.path.contains(QStringLiteral("/") + b + QStringLiteral("/")));
            }
            CHECK(ready.size() == 2);
        }

        // ---------------------------------------------------- OL-E08 Cancel 取消
        Begin("OL-E08 Cancel 取消：在途页回调被丢弃，不落盘不触发 Finished");
        {
            const QString a = QStringLiteral("7032");
            AddChapter(a, 2, 160, 120, 740, SiblingList{}, 350);
            ResetEvents();
            r.open(a, QStringLiteral("取消章"));
            CHECK(WaitFor([&] { return srv.PageTotal(a) >= 1; }, 8000));
            CHECK(loader->IsBusy() == true);
            ResetEvents();
            r.close();   // ReaderVm::close → PageLoader::Cancel()
            CHECK(loader->IsBusy() == false);
            CHECK(r.loading() == false);
            PumpFor(800);   // 等延迟回包全部到达（应被 generation/busy 守卫丢弃）
            CHECK(fin.isEmpty());
            CHECK(ready.isEmpty());
            CHECK(JpgsIn(ChapterDir(a)).isEmpty());
            CHECK(r.pages().isEmpty());
            CHECK(srv.PageTotal(a) <= 2);
        }

        // ---------------------------------------------------- OL-E09 缓存 schema 失效
        Begin("OL-E09 缓存 schema 失效：旧 .scramble-v / 无标记缓存作废重下并覆盖");
        {
            const QByteArray oldJpg = MakeJpgBytes(64, 64, 7);
            CHECK(oldJpg.size() > 1024);
            // (a) 旧 schema 标记 "1" + 旧图（64x64）
            const QString cid = QStringLiteral("7040");
            AddChapter(cid, 2, 160, 120, 800, SiblingList{}, 0);
            const QString dir = ChapterDir(cid);
            QDir().mkpath(dir);
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral("00001.jpg")), oldJpg));
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral("00002.jpg")), oldJpg));
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral(".scramble-v")),
                             QByteArrayLiteral("1")));
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("旧schema"));
            CHECK(WaitFinished(12000));
            CHECK(fin.size() == 1 && fin.first().ok && fin.first().files.size() == 2);
            CHECK(fin.first().error.isEmpty());
            // 旧缓存整体作废（不请求旧文件），两页都被重新下载
            CHECK(srv.ChapterCount(cid) == chBefore + 1);
            for (int i = 1; i <= 2; ++i) {
                CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(i))) == 1);
            }
            for (int i = 0; i < 2; ++i) {
                const QImage img(r.pages().value(i));
                CHECK(!img.isNull() && img.width() == 160 && img.height() == 120);
            }
            QFile stamp(QDir(dir).filePath(QStringLiteral(".scramble-v")));
            CHECK(stamp.open(QIODevice::ReadOnly));
            CHECK(stamp.readAll().trimmed() == QByteArrayLiteral("2"));
            stamp.close();

            // (b) 没有 .scramble-v 标记的目录同样整体作废重下
            const QString cid2 = QStringLiteral("7041");
            AddChapter(cid2, 1, 160, 120, 810, SiblingList{}, 0);
            const QString dir2 = ChapterDir(cid2);
            QDir().mkpath(dir2);
            CHECK(WriteBytes(QDir(dir2).filePath(QStringLiteral("00001.jpg")), oldJpg));
            ResetEvents();
            r.open(cid2, QStringLiteral("无标记旧缓存"));
            CHECK(WaitFinished(12000));
            CHECK(fin.size() == 1 && fin.first().ok && fin.first().files.size() == 1);
            CHECK(srv.Count(OnlineFixture::PagePath(cid2, PageFileName(1))) == 1);
            const QImage img2(r.pages().value(0));
            CHECK(!img2.isNull() && img2.width() == 160 && img2.height() == 120);
            QFile stamp2(QDir(dir2).filePath(QStringLiteral(".scramble-v")));
            CHECK(stamp2.open(QIODevice::ReadOnly));
            CHECK(stamp2.readAll().trimmed() == QByteArrayLiteral("2"));
            stamp2.close();
        }

        // ---------------------------------------------------- OL-E10 损坏图片占位摘除
        Begin("OL-E10 损坏图片占位摘除：坏缓存被摘掉重下，不把坏图当成功");
        {
            // (a) 当前 schema（标记 "2"）但页 1 缓存文件损坏（>1KB 垃圾）：
            //     必须摘除并重下覆盖；页 2 是有效缓存，不应重下。
            const QString cid = QStringLiteral("7042");
            AddChapter(cid, 2, 160, 120, 820, SiblingList{}, 0);
            const QString dir = ChapterDir(cid);
            QDir().mkpath(dir);
            const QByteArray garbage =
                QByteArrayLiteral("not an image ") + QByteArray(2048, 'Z');
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral(".scramble-v")),
                             QByteArrayLiteral("2")));
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral("00001.jpg")), garbage));
            const QByteArray goodJpg = MakeJpgBytes(160, 120, 830);
            CHECK(goodJpg.size() > 1024);
            CHECK(WriteBytes(QDir(dir).filePath(QStringLiteral("00002.jpg")), goodJpg));
            ResetEvents();
            r.open(cid, QStringLiteral("坏缓存章"));
            CHECK(WaitFinished(12000));
            if (!fin.isEmpty()) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == true);
                CHECK(fin.first().files.size() == 2);
                CHECK(fin.first().error.isEmpty());
                CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(1))) == 1);
                CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(2))) == 0);
                const QImage p1(r.pages().value(0));
                CHECK(!p1.isNull() && p1.width() == 160 && p1.height() == 120);
                CHECK(ready.size() == 2);
                QFile f(QDir(dir).filePath(QStringLiteral("00001.jpg")));
                CHECK(f.open(QIODevice::ReadOnly));
                CHECK(f.readAll() != garbage);   // 坏缓存已被有效图覆盖
                f.close();
            }
            // (b) 坏缓存摘除后页图也下载失败：不能把坏图当成功，最终 Finished(false)
            const QString cid2 = QStringLiteral("7044");
            srv.SetChapter(cid2, QStringList{PageFileName(1)});   // 未注册页图 → 404
            const QString dir2 = ChapterDir(cid2);
            QDir().mkpath(dir2);
            CHECK(WriteBytes(QDir(dir2).filePath(QStringLiteral(".scramble-v")),
                             QByteArrayLiteral("2")));
            CHECK(WriteBytes(QDir(dir2).filePath(QStringLiteral("00001.jpg")), garbage));
            ResetEvents();
            r.open(cid2, QStringLiteral("坏缓存且404"));
            CHECK(WaitFinished(12000));
            if (!fin.isEmpty()) {
                CHECK(fin.size() == 1);
                CHECK(fin.first().ok == false);
                CHECK(fin.first().files.isEmpty());
                CHECK(!fin.first().error.isEmpty());
                CHECK(fin.first().error != QStringLiteral("decode failed"));
                CHECK(srv.Count(OnlineFixture::PagePath(cid2, PageFileName(1))) == 1);
                CHECK(JpgsIn(dir2).isEmpty());   // 坏图被摘除，不冒充占位
                CHECK(r.loading() == false);
                CHECK(r.pages().isEmpty());
                CHECK(r.total() == 0);
                CHECK(r.done() == 0);
                CHECK(!r.error().isEmpty());
            }
        }

        // ---------------------------------------------------- OL-E11 同章重复 Load
        Begin("OL-E11 同章连续 Load：重复 ChapterReady 只消费一次，不重复启动下载");
        {
            const QString cid = QStringLiteral("7050");
            AddChapter(cid, 2, 160, 120, 840, SiblingList{}, 300);
            srv.SetChapterDelay(cid, 120);
            const int chBefore = srv.ChapterCount(cid);
            ResetEvents();
            r.open(cid, QStringLiteral("同章A"));
            r.open(cid, QStringLiteral("同章A"));   // 第二次立刻切同一章（两个 /chapter 在途）
            CHECK(WaitFinished(15000));
            PumpFor(500);   // 确保第二个迟到的 /chapter 响应已到达且被丢弃
            CHECK(fin.size() == 1);
            if (!fin.isEmpty()) {
                CHECK(fin.first().ok == true);
                CHECK(fin.first().files.size() == 2);
                CHECK(fin.first().error.isEmpty());
            }
            CHECK(srv.ChapterCount(cid) == chBefore + 2);
            CHECK(srv.PageTotal(cid) == 2);   // 只启动了一轮页图下载
            CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(1))) == 1);
            CHECK(srv.Count(OnlineFixture::PagePath(cid, PageFileName(2))) == 1);
            CHECK(ready.size() == 2);
            CHECK(r.pages().size() == 2);
            CHECK(r.loading() == false);
        }
    }

    std::printf("\nPASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
    if (g_fail > 0)
        return 1;
    return g_skip > 0 ? 3 : 0;   // 有 SKIP（环境不足）→ ENV 3，不得 exit 0
}
