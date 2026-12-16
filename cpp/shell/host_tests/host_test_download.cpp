// 下载器 E2E（宿主）：链接真实的 download_manager.cpp / jm_api.cpp。
//
// 覆盖：
//   /chapter 经真实 JmApi::FetchChapter 走完整 HTTPS + token + AES 解密 +
//     ParseChapterPayload + /chapter_view_template 接线 -> ChapterReady -> 下载
//   入队 -> /chapter 页表 -> 2 页落盘 -> Done；页文件字节与同参数重编码一致
//   暂停（页 2 在途）-> 继续：页 1 不重下、页 2 重新请求、最终 Done
//   Fetching（/chapter 在途）中暂停 -> 迟到页表被丢弃 -> 继续后重新取页表并完成
//   重复入队（同一 key 两次/两次调用）不产生重复任务、不重复下载页
//   页 404 换 CDN；200 非图片字节按失败页计数并收敛为 Failed
//   运行中取消（UI 取消 = Remove(deleteFiles=true)）：任务移除、文件清理、在途响应不再落盘
//   >1KB 但内容损坏的页在续传/恢复时不被信任，会被重新下载覆盖
//   meta 损坏 / 截断 / 缺 chapterId / 类型异常 / Done 与磁盘不一致的恢复
//   同名章节目录消歧（同 album 同名章、不同 album 同名作品同名章）
//   /chapter 坏密文 / 非 JSON / 缺 images / 缺 data -> ChapterReady ok=false -> 任务 Failed
//
// 本地夹具（TlsHttpFixture）：
//   真实 FetchChapter 硬编码 https://<domain>/chapter 且校验 TLS 证书，所以测试
//   起一个本地 QSslSocket TLS 服务端（自签测试证书，仅测试用；运行前把该证书追加
//   到 QSslConfiguration 默认 CA 列表）。服务端按请求头 tokenparam 里的 ts 用
//   md5(ts + kDataSecret) 做 AES-256-ECB 加密并包成 {"code":200,"data":...}，
//   与产品 JmApi::Unwrap/DecodeRespData 的协议逐字节一致。图片 CDN 也指向本地
//   两个 TLS 端口（api.SetImageDomains），测试全程不触网，且设置
//   JM_REGRESS_OFFLINE=1 关闭 DoH/ECH/H3 预热与探测。
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QImage>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>

#include "app_paths.h"
#include "download_manager.h"
#include "jm_api.h"
#include "jm_crypto.h"

namespace {

int g_pass = 0;
int g_fail = 0;
int g_skip = 0;

void Check(const QString &name, bool ok, const QString &detail = QString())
{
    if (ok) {
        ++g_pass;
        std::printf("[PASS] %s\n", name.toUtf8().constData());
    } else {
        ++g_fail;
        std::printf("[FAIL] %s  <- %s\n", name.toUtf8().constData(),
                    detail.toUtf8().constData());
    }
    std::fflush(stdout);
}

void Skip(const QString &name, const QString &detail)
{
    ++g_skip;
    std::printf("[SKIP] %s  <- %s\n", name.toUtf8().constData(), detail.toUtf8().constData());
    std::fflush(stdout);
}

void PumpFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool WaitUntil(const std::function<bool()> &pred, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (!pred()) {
        if (t.elapsed() > timeoutMs)
            return false;
        PumpFor(20);
    }
    return true;
}

bool ReadFileBytes(const QString &path, QByteArray *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    *out = f.readAll();
    return true;
}

bool WriteFileBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(data) == data.size();
}

bool JpegPreferred()
{
    static const bool jpeg = [] {
        const QList<QByteArray> fmts = QImageWriter::supportedImageFormats();
        return fmts.contains("jpg") || fmts.contains("jpeg");
    }();
    return jpeg;
}

QString PageSuffix()
{
    return JpegPreferred() ? QStringLiteral("jpg") : QStringLiteral("png");
}

// 与 DownloadManager 完全相同的编码参数：JPG q=92，否则 PNG。
QByteArray EncodeLikeDownloader(const QImage &img)
{
    QByteArray out;
    QBuffer buf(&out);
    if (!buf.open(QIODevice::WriteOnly))
        return QByteArray();
    const bool ok = JpegPreferred() ? img.save(&buf, "JPG", 92) : img.save(&buf, "PNG");
    return ok ? out : QByteArray();
}

QByteArray EncodePng(const QImage &img)
{
    QByteArray out;
    QBuffer buf(&out);
    if (!buf.open(QIODevice::WriteOnly))
        return QByteArray();
    return img.save(&buf, "PNG") ? out : QByteArray();
}

struct PageImage
{
    QByteArray png;       // 服务端下发
    QByteArray expected;  // 下载器按自己的格式/质量重编码后应有的字节
};

PageImage MakePage(int seed)
{
    QImage img(160, 120, QImage::Format_RGB32);
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const int r = (x * 255 / (img.width() - 1) + seed * 37) % 256;
            const int g = (y * 255 / (img.height() - 1) + seed * 73) % 256;
            const int b = ((x / 16 + y / 16) % 2) * 120 + seed * 11 % 256;
            img.setPixel(x, y, qRgb(r, g, b));
        }
    }
    PageImage p;
    p.png = EncodePng(img);
    QImage decoded = QImage::fromData(p.png, "PNG");
    p.expected = EncodeLikeDownloader(decoded);
    return p;
}

QString StateOf(const DownloadTask &t)
{
    return t.StateName() + QStringLiteral("(state=%1)").arg(int(t.state));
}

// ---------------------------------------------------------------- 测试端 AES-256-ECB 加密
// 产品只带 AES 解密（jm_crypto.cpp）；这里仅测试需要按产品协议构造 /chapter 密文。
// 表与 KeyExpansion 与 jm_crypto.cpp 同一套 AES-256，自检见 main() 里的互通断言。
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
// 只用于本地回环 TLS 夹具，不用于任何真实服务。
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

// 把测试证书追加到默认 CA，并构造 TLS 夹具用的服务端配置。失败返回 false（缺 TLS 环境）。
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

// 本地确定性 HTTPS 服务：/chapter 按请求 ts 加密回显，页图按路径取字节。
// 另带 /chapter_view_template（返回 scramble_id，走真实 FetchChapter 的第二跳）。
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

class TlsHttpFixture : public QObject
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

    QString Base() const
    {
        return QStringLiteral("https://127.0.0.1:%1").arg(server_->serverPort());
    }

    QString HostPort() const
    {
        return QStringLiteral("127.0.0.1:%1").arg(server_->serverPort());
    }

    void SetPage(int chapterId, int page, const QByteArray &body, int delayMs = 0)
    {
        Page p;
        p.body = body;
        p.delayMs = delayMs;
        pages_.insert(PagePath(chapterId, page), p);
    }

    static QString PagePath(int chapterId, int page)
    {
        return QStringLiteral("/media/photos/%1/%2.png")
            .arg(chapterId)
            .arg(page, 5, 10, QLatin1Char('0'));
    }

    int Count(const QString &path) const { return counts_.value(path); }
    int ChapterCount(const QString &id) const { return chapterCounts_.value(id); }
    int TemplateCount() const { return counts_.value(QStringLiteral("/chapter_view_template")); }
    bool SawValidToken() const { return sawValidToken_; }

    QByteArray ChapterJson(const QString &id) const
    {
        QJsonObject o;
        o.insert(QStringLiteral("id"), id);
        o.insert(QStringLiteral("name"), QStringLiteral("Chapter ") + id);
        o.insert(QStringLiteral("images"),
                 QJsonArray{QStringLiteral("00001.png"), QStringLiteral("00002.png")});
        o.insert(QStringLiteral("series"), QJsonArray());
        return QJsonDocument(o).toJson(QJsonDocument::Compact);
    }

    // /chapter 正常响应：plainJson 用请求 ts 加密后包成 envelope
    void SetChapterPlain(const QString &id, const QByteArray &plainJson)
    {
        ChapterRule &r = EnsureRule(id);
        r.body = plainJson;
        r.encrypt = true;
        r.status = 200;
        r.contentType = QByteArrayLiteral("application/json");
    }

    // /chapter 异常响应：原样返回 rawBody（不加密，用于坏密文/非 JSON/缺字段）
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

    void SetChapterDelay(const QString &id, int delayMs)
    {
        EnsureRule(id).delayMs = delayMs;
    }

private:
    struct Page
    {
        QByteArray body;
        int delayMs = 0;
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

    ChapterRule &EnsureRule(const QString &id)
    {
        ChapterRule &r = chapters_[id];
        if (!r.configured) {
            r.configured = true;
            r.encrypt = true;
            r.body = ChapterJson(id);
        }
        return r;
    }

    void AttachSocket(QSslSocket *sock)
    {
        buffers_.insert(sock, QByteArray());
        connect(sock, &QTcpSocket::readyRead, this, [this, sock] { OnReadyRead(sock); });
        connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
            buffers_.remove(sock);
        });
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
        const QByteArray firstLine = lines.first().trimmed();
        const QList<QByteArray> parts = firstLine.split(' ');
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

        if (path == QLatin1String("/chapter")) {
            QString id = QStringLiteral("0");
            for (const QString &kv : query.split(QLatin1Char('&'), Qt::SkipEmptyParts)) {
                if (kv.startsWith(QLatin1String("id=")))
                    id = kv.mid(3);
            }
            const QString tokenParam = headers.value(QStringLiteral("tokenparam"));
            const QString ts = tokenParam.section(QLatin1Char(','), 0, 0).trimmed();
            const QString token = headers.value(QStringLiteral("token"));
            if (!ts.isEmpty() && token == JmCrypto::Token(ts))
                sawValidToken_ = true;
            chapterCounts_[id] += 1;
            ChapterRule rule = EnsureRule(id);
            QByteArray body;
            if (rule.encrypt) {
                const QByteArray plain = rule.body.isEmpty() ? ChapterJson(id) : rule.body;
                body = ts.isEmpty() ? QByteArray() : MakeEnvelope(plain, ts);
            } else {
                body = rule.body;
            }
            Send(sock, rule.status, rule.contentType, body, rule.delayMs);
            return;
        }
        if (path == QLatin1String("/chapter_view_template")) {
            // 与真实接口同形：明文 HTML，FetchChapter 用正则取 scramble_id。
            // 数值取默认兜底 220980；测试章节 id 均 < 220980，不会触发分块还原。
            Send(sock, 200, QByteArrayLiteral("text/html"),
                 QByteArrayLiteral("var scramble_id = 220980;\n"), 0);
            return;
        }
        const auto it = pages_.constFind(path);
        if (it == pages_.constEnd()) {
            Send(sock, 404, QByteArrayLiteral("text/plain"),
                 QByteArrayLiteral("not found"), 0);
            return;
        }
        Send(sock, 200, QByteArrayLiteral("image/png"), it->body, it->delayMs);
    }

    void Send(QTcpSocket *sock, int status, const QByteArray &type, const QByteArray &body,
              int delayMs)
    {
        QByteArray resp = "HTTP/1.1 " + QByteArray::number(status) + " X\r\n";
        resp += "Content-Type: " + type + "\r\n";
        resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        resp += "Connection: close\r\n\r\n";
        resp += body;
        if (delayMs <= 0) {
            sock->write(resp);
            sock->flush();
            sock->disconnectFromHost();
            return;
        }
        // 延迟整包响应：用于"页 2 在途时暂停/取消"与服务端延迟页表的确定性窗口。
        QTimer::singleShot(delayMs, sock, [sock, resp] {
            if (sock->state() == QAbstractSocket::ConnectedState) {
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            }
        });
    }

    TlsTcpServer *server_ = nullptr;
    QHash<QTcpSocket *, QByteArray> buffers_;
    QHash<QString, Page> pages_;
    QHash<QString, int> counts_;
    QHash<QString, int> chapterCounts_;
    QHash<QString, ChapterRule> chapters_;
    bool sawValidToken_ = false;
};

struct ChapterEvent
{
    bool seen = false;
    bool ok = false;
    QString id;
    QString error;
    int images = 0;
    QStringList urls;
};

}  // namespace

int main(int argc, char *argv[])
{
    // 配置/数据隔离：必须在任何 AppPaths / ProxyConfig / UiPrefs 访问前设好，
    // 防止读写真实 ui.ini / 数据目录。TLS 夹具与事件循环都在本地，不触网。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_download"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    // 本地夹具 E2E：置离线硬开关，关闭 DoH/ECH/H3 预热与 UDP 探测（不装死端口代理工厂）。
    qputenv("JM_REGRESS_OFFLINE", "1");
    QCoreApplication app(argc, argv);
    // 宿主可能配置了系统代理；本测试只连 127.0.0.1。
    QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));

    auto Finish = []() -> int {
        std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
        std::printf("PASS %d / FAIL %d / SKIP %d\n", g_pass, g_fail, g_skip);
        std::fflush(stdout);
        return g_fail > 0 ? 1 : (g_skip > 0 ? 3 : 0);
    };
    // 全局超时保护：任何等待卡死都在 120s 强制收口，避免挂住 runner。
    QTimer::singleShot(120000, [] {
        std::printf("\n[FAIL] 全局超时（>120s），强制退出\n");
        std::fflush(stdout);
        std::_Exit(1);
    });

    QTemporaryDir tmp(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-host-download-XXXXXX")));
    if (!tmp.isValid()) {
        Skip(QStringLiteral("临时目录创建"), QStringLiteral("QTemporaryDir failed"));
        return Finish();
    }
    const QString cfgDir = tmp.filePath(QStringLiteral("config"));
    const QString dataDir = tmp.filePath(QStringLiteral("data"));
    QDir().mkpath(cfgDir);
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");

    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const bool isolated = !gotCfg.isEmpty() && !gotData.isEmpty()
        && gotCfg == QDir(cfgDir).absolutePath()
        && gotData == QDir(dataDir).absolutePath()
        && gotCfg.startsWith(tmpBase, Qt::CaseInsensitive)
        && gotData.startsWith(tmpBase, Qt::CaseInsensitive);
    Check(QStringLiteral("配置/数据目录隔离到临时目录"), isolated,
          QStringLiteral("config=%1 data=%2").arg(gotCfg, gotData));
    if (!isolated)
        return Finish();

    QSslCertificate testCert;
    QSslKey testKey;
    if (!InstallTestCertTrust(&testCert, &testKey)) {
        Skip(QStringLiteral("本地 TLS 夹具可用性"),
             QStringLiteral("cert/key/ssl backend unavailable: %1")
                 .arg(QSslSocket::activeBackend()));
        return Finish();
    }

    TlsHttpFixture server;
    TlsHttpFixture cdn2;
    const PageImage pg1 = MakePage(1);
    const PageImage pg2 = MakePage(2);
    Check(QStringLiteral("本地 HTTPS 服务启动（API/主 CDN）"), server.Start(testCert, testKey),
          QStringLiteral("listen failed"));
    Check(QStringLiteral("本地 HTTPS 服务启动（备用 CDN）"), cdn2.Start(testCert, testKey),
          QStringLiteral("listen failed"));
    if (g_fail > 0)
        return Finish();
    Check(QStringLiteral("测试图片编码可用"), !pg1.expected.isEmpty() && !pg2.expected.isEmpty()
              && pg1.expected != pg2.expected,
          QStringLiteral("suffix=%1").arg(PageSuffix()));

    server.SetPage(1234, 1, pg1.png);
    server.SetPage(1234, 2, pg2.png, 300);   // 页 2 慢：保证能观察到页表到达后的 Running
    server.SetPage(1235, 1, pg1.png);
    server.SetPage(1235, 2, pg2.png, 1200);   // 页 2 慢：留出暂停窗口
    server.SetPage(1236, 1, pg1.png);
    server.SetPage(1236, 2, pg2.png);
    server.SetPage(3001, 1, pg1.png);
    server.SetPage(3001, 2, pg2.png);
    // 4001：主 CDN 缺页 1（404），备用 CDN 有页 1；验证页失败换 CDN
    server.SetPage(4001, 2, pg2.png);
    cdn2.SetPage(4001, 1, pg1.png);
    // 4002：页 1 返回 200 但内容不是图片
    server.SetPage(4002, 1, QByteArrayLiteral("<html><body>") + QByteArray(256, 'x')
                                 + QByteArrayLiteral("</body></html>"));
    server.SetPage(4002, 2, pg2.png);
    // 4003：运行中取消（页 2 在途）
    server.SetPage(4003, 1, pg1.png);
    server.SetPage(4003, 2, pg2.png, 1000);
    // 4004：Fetching 中暂停（/chapter 延迟 700ms）
    server.SetPage(4004, 1, pg1.png);
    server.SetPage(4004, 2, pg2.png);
    server.SetChapterDelay(QStringLiteral("4004"), 700);
    // 4005：>1KB 损坏页续传
    server.SetPage(4005, 1, pg1.png);
    server.SetPage(4005, 2, pg2.png);
    // 同名章节消歧
    for (int cid : {5001, 5002, 5003, 5004}) {
        server.SetPage(cid, 1, pg1.png);
        server.SetPage(cid, 2, pg2.png);
    }

    const QString root = tmp.filePath(QStringLiteral("dlroot"));
    const bool rootOk = DownloadManager::SetRoot(root);
    Check(QStringLiteral("SetRoot 生效"), rootOk
              && QFileInfo(DownloadManager::Root()).absoluteFilePath()
                     == QFileInfo(root).absoluteFilePath(),
          QStringLiteral("want=%1 got=%2").arg(QFileInfo(root).absoluteFilePath(),
                                               DownloadManager::Root()));

    NetClient net;
    JmApi api(&net);
    api.SetDomains({server.HostPort()});
    const auto UseImageDomains = [&] {
        api.SetImageDomains({server.HostPort(), cdn2.HostPort()});
    };
    UseImageDomains();

    QHash<QString, ChapterEvent> chapterEvents;
    QObject::connect(&api, &JmApi::ChapterReady, &api,
                     [&](bool ok, const JmChapterDetail &ch, const QString &error) {
                         ChapterEvent e;
                         e.seen = true;
                         e.ok = ok;
                         e.id = ch.id;
                         e.error = error;
                         e.images = ch.images.size();
                         e.urls = ch.images;
                         chapterEvents.insert(ch.id, e);
                     });

    // ---- 测试端加解密互通 + /chapter 纯解析契约 ----
    {
        const QString ts = QStringLiteral("1700000000");
        const QByteArray plain = server.ChapterJson(QStringLiteral("1234"));
        const QByteArray env = MakeEnvelope(plain, ts);
        const QJsonObject o = QJsonDocument::fromJson(env).object();
        const QByteArray dec = JmCrypto::DecodeRespData(
            o.value(QStringLiteral("data")).toString().toLatin1(), ts);
        Check(QStringLiteral("测试端 AES 加密与产品 DecodeRespData 互通"), dec == plain,
              QStringLiteral("envSize=%1 decSize=%2").arg(env.size()).arg(dec.size()));

        const JmChapterDetail parsed =
            JmApi::ParseChapterPayload(plain, QStringLiteral("1234"), server.HostPort());
        Check(QStringLiteral("ParseChapterPayload: id/页数"), parsed.id == QLatin1String("1234")
                  && parsed.images.size() == 2,
              QStringLiteral("id=%1 images=%2").arg(parsed.id).arg(parsed.images.size()));
        Check(QStringLiteral("ParseChapterPayload: 页名保真"),
              parsed.images.value(0).endsWith(QLatin1String("/media/photos/1234/00001.png"))
                  && parsed.images.value(1).endsWith(
                      QLatin1String("/media/photos/1234/00002.png")),
              parsed.images.join(QLatin1Char(',')));
    }

    DownloadManager dm(&api);
    QString lastKey;
    bool lastOk = false;
    QString lastMsg;
    QHash<QString, int> finishedCounts;
    QHash<QString, bool> finishedOk;
    QHash<QString, QString> finishedMsg;
    QObject::connect(&dm, &DownloadManager::TaskFinished, &dm,
                     [&](const QString &key, bool ok, const QString &msg) {
                         lastKey = key;
                         lastOk = ok;
                         lastMsg = msg;
                         finishedCounts[key] += 1;
                         finishedOk[key] = ok;
                         finishedMsg[key] = msg;
                     });

    const QString suffix = PageSuffix();

    // ================================================== 1) 真实 FetchChapter -> 入队 -> 完成
    {
        const QString key = QStringLiteral("1000/1234");
        const QString dir = QDir(root).filePath(QStringLiteral("E2EAlbum/Ch1"));
        UseImageDomains();
        chapterEvents.remove(QStringLiteral("1234"));
        dm.EnqueueChapters(QStringLiteral("1000"), QStringLiteral("E2EAlbum"),
                           {QStringLiteral("1234")}, {QStringLiteral("Ch1")}, QString());
        DownloadTask t = dm.Task(key);
        Check(QStringLiteral("入队后任务存在并进入 Fetching"),
              !t.key.isEmpty() && t.state == DownloadTask::Fetching, StateOf(t));

        const bool running = WaitUntil([&] {
            const DownloadTask cur = dm.Task(key);
            return cur.total == 2 && cur.state == DownloadTask::Running;
        }, 8000);
        t = dm.Task(key);
        Check(QStringLiteral("页表到达: total=2 / Running"),
              running && t.total == 2 && t.state == DownloadTask::Running, StateOf(t));
        const ChapterEvent ev = chapterEvents.value(QStringLiteral("1234"));
        Check(QStringLiteral("真实 JmApi::FetchChapter 解密后发出 ChapterReady ok=true"),
              ev.seen && ev.ok && ev.id == QLatin1String("1234") && ev.images == 2,
              QStringLiteral("seen=%1 ok=%2 id=%3 images=%4 err=%5")
                  .arg(ev.seen).arg(ev.ok).arg(ev.id).arg(ev.images).arg(ev.error));
        Check(QStringLiteral("/chapter 请求带合法 token/tokenparam 且经 TLS 到达"),
              server.SawValidToken() && server.ChapterCount(QStringLiteral("1234")) == 1,
              QStringLiteral("token=%1 chapterCount=%2")
                  .arg(server.SawValidToken())
                  .arg(server.ChapterCount(QStringLiteral("1234"))));
        Check(QStringLiteral("FetchChapter 第二跳 /chapter_view_template 已请求"),
              server.TemplateCount() == 1,
              QStringLiteral("count=%1").arg(server.TemplateCount()));
        Check(QStringLiteral("页图 URL 由真实解析器按当前图床域拼出"),
              ev.urls.size() == 2
                  && ev.urls.at(0).startsWith(
                      QStringLiteral("https://%1/media/photos/1234/").arg(server.HostPort())),
              ev.urls.join(QLatin1Char(',')));

        const bool idle = dm.WaitIdle(15000);
        t = dm.Task(key);
        Check(QStringLiteral("入队 -> 完成 (Done 2/2)"),
              idle && t.state == DownloadTask::Done && t.done == 2 && t.failed == 0,
              QStringLiteral("%1 done=%2 failed=%3").arg(StateOf(t)).arg(t.done).arg(t.failed));
        Check(QStringLiteral("TaskFinished ok=true"), lastKey == key && lastOk, lastMsg);

        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);
        QByteArray b1;
        QByteArray b2;
        const bool r1 = ReadFileBytes(f1, &b1);
        const bool r2 = ReadFileBytes(f2, &b2);
        Check(QStringLiteral("页文件 00001/00002 已落盘 (>1024B)"),
              r1 && r2 && b1.size() > 1024 && b2.size() > 1024,
              QStringLiteral("sizes=%1/%2").arg(b1.size()).arg(b2.size()));
        Check(QStringLiteral("页 1 字节与产品重编码一致"), r1 && b1 == pg1.expected,
              QStringLiteral("got=%1 want=%2").arg(b1.size()).arg(pg1.expected.size()));
        Check(QStringLiteral("页 2 字节与产品重编码一致"), r2 && b2 == pg2.expected,
              QStringLiteral("got=%1 want=%2").arg(b2.size()).arg(pg2.expected.size()));
        Check(QStringLiteral("页 1 只请求一次"),
              server.Count(TlsHttpFixture::PagePath(1234, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1234, 1))));
        Check(QStringLiteral("页 2 只请求一次"),
              server.Count(TlsHttpFixture::PagePath(1234, 2)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1234, 2))));
        Check(QStringLiteral("不留下 .part"),
              !QFileInfo::exists(f1 + QStringLiteral(".part"))
                  && !QFileInfo::exists(f2 + QStringLiteral(".part")));
    }

    // ================================================== 2) 暂停 -> 继续
    {
        const QString key = QStringLiteral("1001/1235");
        const QString dir = QDir(root).filePath(QStringLiteral("PauseAlbum/Ch1"));
        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);

        UseImageDomains();
        dm.EnqueueChapters(QStringLiteral("1001"), QStringLiteral("PauseAlbum"),
                           {QStringLiteral("1235")}, {QStringLiteral("Ch1")}, QString());
        const bool running = WaitUntil([&] {
            const DownloadTask cur = dm.Task(key);
            return cur.state == DownloadTask::Running && cur.total == 2;
        }, 8000);
        DownloadTask t = dm.Task(key);
        Check(QStringLiteral("暂停前处于 Running"),
              running && t.state == DownloadTask::Running && t.total == 2, StateOf(t));

        const bool firstLanded = WaitUntil([&] {
            return QFileInfo::exists(f1) && QFileInfo(f1).size() > 1024;
        }, 8000);
        Check(QStringLiteral("暂停前页 1 已落盘（续传依据）"), firstLanded);

        dm.Pause(key);
        t = dm.Task(key);
        Check(QStringLiteral("暂停后 state=Paused"),
              t.state == DownloadTask::Paused, StateOf(t));
        Check(QStringLiteral("暂停点 done=1/total=2"), t.done == 1 && t.total == 2,
              QStringLiteral("done=%1 total=%2").arg(t.done).arg(t.total));

        PumpFor(300);   // 页 2 仍在服务端延迟窗口内
        t = dm.Task(key);
        Check(QStringLiteral("暂停期间不判完成、不落页 2"),
              t.state == DownloadTask::Paused && !QFileInfo::exists(f2), StateOf(t));
        Check(QStringLiteral("暂停期间页 1 未被重复请求"),
              server.Count(TlsHttpFixture::PagePath(1235, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1235, 1))));

        dm.Resume(key);
        t = dm.Task(key);
        Check(QStringLiteral("继续后重新进入 Fetching"),
              t.state == DownloadTask::Fetching, StateOf(t));

        const bool idle = dm.WaitIdle(15000);
        t = dm.Task(key);
        Check(QStringLiteral("暂停 -> 继续后完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        Check(QStringLiteral("续传未重下页 1"),
              server.Count(TlsHttpFixture::PagePath(1235, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1235, 1))));
        Check(QStringLiteral("暂停中断的页 2 在继续后被重新请求"),
              server.Count(TlsHttpFixture::PagePath(1235, 2)) == 2,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1235, 2))));
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("续传页文件字节一致"),
              ReadFileBytes(f1, &b1) && ReadFileBytes(f2, &b2) && b1 == pg1.expected
                  && b2 == pg2.expected);
    }

    // ================================================== 3) 重复入队
    {
        const QString key = QStringLiteral("1002/1236");
        const QStringList ids{QStringLiteral("1236"), QStringLiteral("1236")};
        const QStringList names{QStringLiteral("Ch1"), QStringLiteral("Ch1")};
        const int tasksBefore = dm.Tasks().size();
        UseImageDomains();
        dm.EnqueueChapters(QStringLiteral("1002"), QStringLiteral("DupAlbum"), ids, names,
                           QString());
        dm.EnqueueChapters(QStringLiteral("1002"), QStringLiteral("DupAlbum"), ids, names,
                           QString());

        int sameKey = 0;
        for (const DownloadTask &t : dm.Tasks()) {
            if (t.key == key)
                ++sameKey;
        }
        Check(QStringLiteral("重复入队只保留 1 条任务"),
              sameKey == 1 && dm.Tasks().size() == tasksBefore + 1,
              QStringLiteral("keyCount=%1 tasks=%2 before=%3")
                  .arg(sameKey).arg(dm.Tasks().size()).arg(tasksBefore));

        const bool idle = dm.WaitIdle(15000);
        const DownloadTask t = dm.Task(key);
        Check(QStringLiteral("重复入队后正常完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        Check(QStringLiteral("重复入队不重复下载页 1"),
              server.Count(TlsHttpFixture::PagePath(1236, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1236, 1))));
        Check(QStringLiteral("重复入队不重复下载页 2"),
              server.Count(TlsHttpFixture::PagePath(1236, 2)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(1236, 2))));
    }

    // ================================================== 4) LoadPersisted：损坏/异常 meta
    {
        const QString dirBroken = QDir(root).filePath(QStringLiteral("LoadA/ChX"));
        const QString dirNoId = QDir(root).filePath(QStringLiteral("LoadB/ChY"));
        const QString dirRun = QDir(root).filePath(QStringLiteral("LoadC/ChZ"));
        const QString dirTrunc = QDir(root).filePath(QStringLiteral("LoadE/ChT"));
        const QString dirArray = QDir(root).filePath(QStringLiteral("LoadF/ChA"));
        const QString dirWeird = QDir(root).filePath(QStringLiteral("LoadG/ChW"));
        const QString dirDoneBad = QDir(root).filePath(QStringLiteral("LoadD/ChMissing"));
        QDir().mkpath(dirBroken);
        QDir().mkpath(dirNoId);
        QDir().mkpath(dirRun);
        QDir().mkpath(dirTrunc);
        QDir().mkpath(dirArray);
        QDir().mkpath(dirWeird);
        QDir().mkpath(dirDoneBad);
        Check(QStringLiteral("构造损坏/截断/缺字段 meta 文件"),
              WriteFileBytes(QDir(dirBroken).filePath(QStringLiteral(".jm-download.json")),
                             QByteArrayLiteral("{ this is not json "))
                  && WriteFileBytes(QDir(dirNoId).filePath(QStringLiteral(".jm-download.json")),
                                    QByteArrayLiteral("{\"albumId\":\"9\",\"total\":2,"
                                                      "\"state\":\"running\"}"))
                  && WriteFileBytes(QDir(dirTrunc).filePath(QStringLiteral(".jm-download.json")),
                                    QByteArrayLiteral("{\"albumId\":\"9\",\"chapterId\":\"2002\","
                                                      "\"total\":2,\"done\":1"))
                  && WriteFileBytes(QDir(dirArray).filePath(QStringLiteral(".jm-download.json")),
                                    QByteArrayLiteral("[1,2,3]")));

        QJsonObject run;
        run.insert(QStringLiteral("albumId"), QStringLiteral("8"));
        run.insert(QStringLiteral("chapterId"), QStringLiteral("2001"));
        run.insert(QStringLiteral("albumTitle"), QStringLiteral("LoadC"));
        run.insert(QStringLiteral("chapterName"), QStringLiteral("ChZ"));
        run.insert(QStringLiteral("total"), 2);
        run.insert(QStringLiteral("done"), 1);
        run.insert(QStringLiteral("state"), QStringLiteral("running"));
        const bool wroteRun = WriteFileBytes(
            QDir(dirRun).filePath(QStringLiteral(".jm-download.json")),
            QJsonDocument(run).toJson(QJsonDocument::Compact));
        const bool wrotePage = WriteFileBytes(
            QDir(dirRun).filePath(QStringLiteral("00001.") + suffix), pg1.expected);
        Check(QStringLiteral("构造运行中任务（meta+完整页）"), wroteRun && wrotePage);

        // 未知 state + 字段类型错误：容错不崩，按中断任务恢复
        QJsonObject weird;
        weird.insert(QStringLiteral("albumId"), QStringLiteral("9"));
        weird.insert(QStringLiteral("chapterId"), QStringLiteral("2003"));
        weird.insert(QStringLiteral("albumTitle"), QStringLiteral("LoadG"));
        weird.insert(QStringLiteral("chapterName"), QStringLiteral("ChW"));
        weird.insert(QStringLiteral("total"), QStringLiteral("2"));   // 字符串而非数字
        weird.insert(QStringLiteral("done"), QJsonValue());
        weird.insert(QStringLiteral("state"), QStringLiteral("bogus"));
        weird.insert(QStringLiteral("tags"), QStringLiteral("not-array"));
        const bool wroteWeird = WriteFileBytes(
            QDir(dirWeird).filePath(QStringLiteral(".jm-download.json")),
            QJsonDocument(weird).toJson(QJsonDocument::Compact));

        // meta 说 Done 2/2 但磁盘没有任何页：不能恢复成 Done
        QJsonObject doneBad;
        doneBad.insert(QStringLiteral("albumId"), QStringLiteral("9"));
        doneBad.insert(QStringLiteral("chapterId"), QStringLiteral("2004"));
        doneBad.insert(QStringLiteral("albumTitle"), QStringLiteral("LoadD"));
        doneBad.insert(QStringLiteral("chapterName"), QStringLiteral("ChMissing"));
        doneBad.insert(QStringLiteral("total"), 2);
        doneBad.insert(QStringLiteral("done"), 2);
        doneBad.insert(QStringLiteral("state"), QStringLiteral("done"));
        const bool wroteDoneBad = WriteFileBytes(
            QDir(dirDoneBad).filePath(QStringLiteral(".jm-download.json")),
            QJsonDocument(doneBad).toJson(QJsonDocument::Compact));
        Check(QStringLiteral("构造异常类型/Done 缺页 meta"), wroteWeird && wroteDoneBad);

        DownloadManager dmLoad(&api);
        dmLoad.LoadPersisted();

        bool polluted = false;
        for (const DownloadTask &t : dmLoad.Tasks()) {
            const QString abs = QFileInfo(t.dir).absoluteFilePath();
            for (const QString &badDir : {dirBroken, dirNoId, dirTrunc, dirArray}) {
                if (abs == QFileInfo(badDir).absoluteFilePath())
                    polluted = true;
            }
        }
        Check(QStringLiteral("损坏/截断/缺 chapterId/非对象 meta 被跳过"), !polluted);

        const DownloadTask t = dmLoad.Task(QStringLiteral("8/2001"));
        Check(QStringLiteral("运行中的旧任务恢复为 Interrupted"),
              !t.key.isEmpty() && t.state == DownloadTask::Interrupted, StateOf(t));
        Check(QStringLiteral("恢复时按磁盘页数计入 done=1"),
              t.done == 1 && t.total == 2, QStringLiteral("done=%1 total=%2")
                  .arg(t.done).arg(t.total));
        Check(QStringLiteral("恢复不把未完成任务误判 Done"),
              t.state != DownloadTask::Done && !t.error.isEmpty(), t.error);
        Check(QStringLiteral("已完成的旧任务保持 Done"),
              dmLoad.Task(QStringLiteral("1000/1234")).state == DownloadTask::Done);

        const DownloadTask tw = dmLoad.Task(QStringLiteral("9/2003"));
        Check(QStringLiteral("未知 state/错误字段类型 meta 容错为 Interrupted"),
              !tw.key.isEmpty() && tw.state == DownloadTask::Interrupted
                  && !tw.error.isEmpty() && tw.tags.isEmpty(),
              QStringLiteral("state=%1 tags=%2 err=%3")
                  .arg(StateOf(tw)).arg(tw.tags.size()).arg(tw.error));

        const DownloadTask td = dmLoad.Task(QStringLiteral("9/2004"));
        Check(QStringLiteral("meta 标 Done 但磁盘缺页 -> 降级 Interrupted 且 done=0"),
              !td.key.isEmpty() && td.state == DownloadTask::Interrupted && td.done == 0
                  && !td.error.isEmpty(),
              QStringLiteral("state=%1 done=%2 err=%3")
                  .arg(StateOf(td)).arg(td.done).arg(td.error));
    }

    // ================================================== 5) <1024B 半截图不算完成
    {
        const QString key = QStringLiteral("7/3001");
        const QString dir = QDir(root).filePath(QStringLiteral("HalfShot/Ch1"));
        QDir().mkpath(dir);
        QJsonObject meta;
        meta.insert(QStringLiteral("albumId"), QStringLiteral("7"));
        meta.insert(QStringLiteral("chapterId"), QStringLiteral("3001"));
        meta.insert(QStringLiteral("albumTitle"), QStringLiteral("HalfShot"));
        meta.insert(QStringLiteral("chapterName"), QStringLiteral("Ch1"));
        meta.insert(QStringLiteral("total"), 2);
        meta.insert(QStringLiteral("done"), 0);
        meta.insert(QStringLiteral("state"), QStringLiteral("running"));
        const QString page1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const bool seeded = WriteFileBytes(
                                QDir(dir).filePath(QStringLiteral(".jm-download.json")),
                                QJsonDocument(meta).toJson(QJsonDocument::Compact))
                            && WriteFileBytes(page1, QByteArray(400, 'x'));
        Check(QStringLiteral("构造 400B 半截图 + meta"), seeded);
        const int reqBefore = server.Count(TlsHttpFixture::PagePath(3001, 1));

        DownloadManager dmHalf(&api);
        dmHalf.LoadPersisted();
        DownloadTask t = dmHalf.Task(key);
        Check(QStringLiteral("半截图不进入 done 计数"), !t.key.isEmpty() && t.done == 0,
              StateOf(t));
        Check(QStringLiteral("半截图不会被恢复成 Done"),
              t.state == DownloadTask::Interrupted, StateOf(t));

        UseImageDomains();
        dmHalf.Resume(key);
        const bool idle = dmHalf.WaitIdle(15000);
        t = dmHalf.Task(key);
        Check(QStringLiteral("续传重下截断页并完成"),
              idle && t.state == DownloadTask::Done && t.done == 2, StateOf(t));
        QByteArray b1;
        QByteArray b2;
        const bool ok1 = ReadFileBytes(page1, &b1);
        const bool ok2 = ReadFileBytes(
            QDir(dir).filePath(QStringLiteral("00002.") + suffix), &b2);
        Check(QStringLiteral("半截图被完整页覆盖（>1024B 且字节一致）"),
              ok1 && b1.size() > 1024 && b1 == pg1.expected,
              QStringLiteral("size=%1").arg(b1.size()));
        Check(QStringLiteral("第二页字节一致"), ok2 && b2 == pg2.expected,
              QStringLiteral("size=%1").arg(b2.size()));
        Check(QStringLiteral("半截图对应的页被重新请求"),
              server.Count(TlsHttpFixture::PagePath(3001, 1)) == reqBefore + 1,
              QStringLiteral("count=%1 before=%2")
                  .arg(server.Count(TlsHttpFixture::PagePath(3001, 1))).arg(reqBefore));
    }

    // ================================================== 6) 页 404 换 CDN
    {
        const QString key = QStringLiteral("2001/4001");
        const QString dir = QDir(root).filePath(QStringLiteral("Failover/Ch1"));
        UseImageDomains();
        dm.EnqueueChapters(QStringLiteral("2001"), QStringLiteral("Failover"),
                           {QStringLiteral("4001")}, {QStringLiteral("Ch1")}, QString());
        const bool idle = dm.WaitIdle(15000);
        const DownloadTask t = dm.Task(key);
        Check(QStringLiteral("页 404 换 CDN 后任务完成"),
              idle && t.state == DownloadTask::Done && t.done == 2 && t.failed == 0,
              QStringLiteral("%1 done=%2 failed=%3 err=%4")
                  .arg(StateOf(t)).arg(t.done).arg(t.failed).arg(t.error));
        Check(QStringLiteral("图片域已轮换到备用 CDN"),
              api.ImageDomain() == cdn2.HostPort(),
              QStringLiteral("got=%1 want=%2").arg(api.ImageDomain(), cdn2.HostPort()));
        Check(QStringLiteral("主 CDN 页 1 请求 1 次（404 后不再重复）"),
              server.Count(TlsHttpFixture::PagePath(4001, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(4001, 1))));
        Check(QStringLiteral("备用 CDN 页 1 成功请求 1 次"),
              cdn2.Count(TlsHttpFixture::PagePath(4001, 1)) == 1,
              QStringLiteral("count=%1").arg(cdn2.Count(TlsHttpFixture::PagePath(4001, 1))));
        Check(QStringLiteral("另一页仍从主 CDN 正常下载"),
              server.Count(TlsHttpFixture::PagePath(4001, 2)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(4001, 2))));
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("换 CDN 后的页 1 字节与产品重编码一致"),
              ReadFileBytes(QDir(dir).filePath(QStringLiteral("00001.") + suffix), &b1)
                  && b1 == pg1.expected,
              QStringLiteral("size=%1").arg(b1.size()));
        Check(QStringLiteral("页 2 字节一致"),
              ReadFileBytes(QDir(dir).filePath(QStringLiteral("00002.") + suffix), &b2)
                  && b2 == pg2.expected,
              QStringLiteral("size=%1").arg(b2.size()));
    }

    // ================================================== 7) 200 非图片字节 -> 失败页计数
    {
        const QString key = QStringLiteral("2002/4002");
        const QString dir = QDir(root).filePath(QStringLiteral("BadImage/Ch1"));
        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);
        UseImageDomains();
        dm.EnqueueChapters(QStringLiteral("2002"), QStringLiteral("BadImage"),
                           {QStringLiteral("4002")}, {QStringLiteral("Ch1")}, QString());
        const bool idle = dm.WaitIdle(15000);
        const DownloadTask t = dm.Task(key);
        Check(QStringLiteral("非图片页计为失败并收敛为 Failed"),
              idle && t.state == DownloadTask::Failed && t.total == 2 && t.done == 1
                  && t.failed == 1,
              QStringLiteral("%1 done=%2 failed=%3 err=%4")
                  .arg(StateOf(t)).arg(t.done).arg(t.failed).arg(t.error));
        Check(QStringLiteral("失败原因可见且指明图片解码失败"),
              t.error.contains(QStringLiteral("1 页失败"))
                  && t.error.contains(QStringLiteral("图片解码失败")),
              t.error);
        Check(QStringLiteral("TaskFinished ok=false 且带失败文案"),
              lastKey == key && !lastOk && lastMsg.contains(QStringLiteral("1 页失败")),
              QStringLiteral("key=%1 ok=%2 msg=%3").arg(lastKey).arg(lastOk).arg(lastMsg));
        Check(QStringLiteral("非图片字节不落盘为成功页"),
              !QFileInfo::exists(f1) && !QFileInfo::exists(f1 + QStringLiteral(".part")),
              f1);
        QByteArray b2;
        Check(QStringLiteral("同章正常页仍落盘成功"),
              ReadFileBytes(f2, &b2) && b2 == pg2.expected,
              QStringLiteral("size=%1").arg(b2.size()));
        Check(QStringLiteral("坏页未重试（200 且 >=128B 直接判解码失败）"),
              server.Count(TlsHttpFixture::PagePath(4002, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(4002, 1))));
        QJsonObject meta;
        QFile mf(QDir(dir).filePath(QStringLiteral(".jm-download.json")));
        if (mf.open(QIODevice::ReadOnly)) {
            meta = QJsonDocument::fromJson(mf.readAll()).object();
            mf.close();
        }
        Check(QStringLiteral("失败状态与失败页数写入 meta"),
              meta.value(QStringLiteral("state")).toString() == QLatin1String("failed")
                  && meta.value(QStringLiteral("failed")).toInt() == 1,
              QStringLiteral("state=%1 failed=%2")
                  .arg(meta.value(QStringLiteral("state")).toString())
                  .arg(meta.value(QStringLiteral("failed")).toInt()));
    }

    // ================================================== 8) 运行中取消（Remove(deleteFiles=true)）
    {
        const QString key = QStringLiteral("2003/4003");
        const QString dir = QDir(root).filePath(QStringLiteral("CancelAlbum/Ch1"));
        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);
        UseImageDomains();
        dm.EnqueueChapters(QStringLiteral("2003"), QStringLiteral("CancelAlbum"),
                           {QStringLiteral("4003")}, {QStringLiteral("Ch1")}, QString());
        const bool running = WaitUntil([&] {
            const DownloadTask cur = dm.Task(key);
            return cur.state == DownloadTask::Running && cur.total == 2;
        }, 8000);
        const bool page1Landed = WaitUntil([&] {
            return QFileInfo::exists(f1) && QFileInfo(f1).size() > 1024;
        }, 8000);
        const bool page2Sent = WaitUntil([&] {
            return server.Count(TlsHttpFixture::PagePath(4003, 2)) >= 1;
        }, 4000);
        Check(QStringLiteral("取消前处于 Running 且页 2 在途"),
              running && page1Landed && page2Sent,
              QStringLiteral("running=%1 p1=%2 p2=%3")
                  .arg(running).arg(page1Landed).arg(page2Sent));
        const int p1Before = server.Count(TlsHttpFixture::PagePath(4003, 1));
        const int p2Before = server.Count(TlsHttpFixture::PagePath(4003, 2));

        dm.Remove(key, true);
        Check(QStringLiteral("取消后任务移除且不再占用活动槽"),
              dm.Task(key).key.isEmpty() && dm.ActiveKey().isEmpty(),
              QStringLiteral("taskKey=%1 active=%2").arg(dm.Task(key).key, dm.ActiveKey()));
        Check(QStringLiteral("取消后已落盘页与目录/meta 被清理"),
              !QFileInfo::exists(f1) && !QFileInfo::exists(f2)
                  && !QFileInfo::exists(QDir(dir).filePath(QStringLiteral(".jm-download.json")))
                  && !QFileInfo::exists(dir),
              dir);

        PumpFor(1400);   // 越过服务端页 2 的延迟窗口：在途响应必须被丢弃
        Check(QStringLiteral("取消后在途页响应不落盘"),
              !QFileInfo::exists(f2) && !QFileInfo::exists(dir), f2);
        Check(QStringLiteral("取消后不再发起新请求"),
              server.Count(TlsHttpFixture::PagePath(4003, 1)) == p1Before
                  && server.Count(TlsHttpFixture::PagePath(4003, 2)) == p2Before,
              QStringLiteral("p1=%1->%2 p2=%3->%4")
                  .arg(p1Before).arg(server.Count(TlsHttpFixture::PagePath(4003, 1)))
                  .arg(p2Before).arg(server.Count(TlsHttpFixture::PagePath(4003, 2))));
        Check(QStringLiteral("取消不触发 TaskFinished 且队列空闲"),
              finishedCounts.value(key) == 0 && dm.WaitIdle(1000),
              QStringLiteral("finished=%1").arg(finishedCounts.value(key)));
    }

    // ================================================== 9) Fetching 中暂停 -> 继续
    {
        const QString key = QStringLiteral("2004/4004");
        const QString dir = QDir(root).filePath(QStringLiteral("FetchPause/Ch1"));
        const QString f1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        const QString f2 = QDir(dir).filePath(QStringLiteral("00002.") + suffix);
        UseImageDomains();
        const int tplBefore = server.TemplateCount();
        dm.EnqueueChapters(QStringLiteral("2004"), QStringLiteral("FetchPause"),
                           {QStringLiteral("4004")}, {QStringLiteral("Ch1")}, QString());
        DownloadTask t = dm.Task(key);
        Check(QStringLiteral("Enqueue 后立即进入 Fetching"),
              t.state == DownloadTask::Fetching && t.total == 0, StateOf(t));
        dm.Pause(key);
        t = dm.Task(key);
        Check(QStringLiteral("Fetching 中 Pause -> Paused"),
              t.state == DownloadTask::Paused && dm.ActiveKey().isEmpty(), StateOf(t));

        PumpFor(1200);   // 迟到的 /chapter 响应 + ChapterReady 应被丢弃
        t = dm.Task(key);
        Check(QStringLiteral("暂停期间迟到的页表不启动下载"),
              t.state == DownloadTask::Paused && t.total == 0 && t.done == 0
                  && !QFileInfo::exists(f1) && !QFileInfo::exists(f2),
              QStringLiteral("%1 total=%2 done=%3")
                  .arg(StateOf(t)).arg(t.total).arg(t.done));
        Check(QStringLiteral("暂停前那轮 /chapter 与模板已到达但不触发取页"),
              server.ChapterCount(QStringLiteral("4004")) == 1
                  && server.TemplateCount() == tplBefore + 1
                  && server.Count(TlsHttpFixture::PagePath(4004, 1)) == 0
                  && server.Count(TlsHttpFixture::PagePath(4004, 2)) == 0,
              QStringLiteral("chapter=%1 tpl=%2/%3 pages=%4/%5")
                  .arg(server.ChapterCount(QStringLiteral("4004")))
                  .arg(server.TemplateCount()).arg(tplBefore + 1)
                  .arg(server.Count(TlsHttpFixture::PagePath(4004, 1)))
                  .arg(server.Count(TlsHttpFixture::PagePath(4004, 2))));

        dm.Resume(key);
        t = dm.Task(key);
        Check(QStringLiteral("Fetching 暂停后 Resume 重新进入 Fetching"),
              t.state == DownloadTask::Fetching, StateOf(t));
        const bool running = WaitUntil([&] {
            const DownloadTask cur = dm.Task(key);
            return cur.state == DownloadTask::Running && cur.total == 2;
        }, 8000);
        const bool idle = dm.WaitIdle(15000);
        t = dm.Task(key);
        Check(QStringLiteral("Fetching 暂停 -> 继续后完成"),
              running && idle && t.state == DownloadTask::Done && t.done == 2,
              QStringLiteral("%1 done=%2").arg(StateOf(t)).arg(t.done));
        Check(QStringLiteral("继续后重新请求 /chapter 且页各一次"),
              server.ChapterCount(QStringLiteral("4004")) == 2
                  && server.Count(TlsHttpFixture::PagePath(4004, 1)) == 1
                  && server.Count(TlsHttpFixture::PagePath(4004, 2)) == 1,
              QStringLiteral("chapter=%1 p1=%2 p2=%3")
                  .arg(server.ChapterCount(QStringLiteral("4004")))
                  .arg(server.Count(TlsHttpFixture::PagePath(4004, 1)))
                  .arg(server.Count(TlsHttpFixture::PagePath(4004, 2))));
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("Fetching 暂停续传页字节一致"),
              ReadFileBytes(f1, &b1) && ReadFileBytes(f2, &b2) && b1 == pg1.expected
                  && b2 == pg2.expected);
    }

    // ================================================== 10) >1KB 损坏页不被信任，续传重下
    {
        const QString key = QStringLiteral("2005/4005");
        const QString dir = QDir(root).filePath(QStringLiteral("CorruptResume/Ch1"));
        const QString page1 = QDir(dir).filePath(QStringLiteral("00001.") + suffix);
        QJsonObject meta;
        meta.insert(QStringLiteral("albumId"), QStringLiteral("2005"));
        meta.insert(QStringLiteral("chapterId"), QStringLiteral("4005"));
        meta.insert(QStringLiteral("albumTitle"), QStringLiteral("CorruptResume"));
        meta.insert(QStringLiteral("chapterName"), QStringLiteral("Ch1"));
        meta.insert(QStringLiteral("total"), 2);
        meta.insert(QStringLiteral("done"), 1);
        meta.insert(QStringLiteral("state"), QStringLiteral("running"));
        // 4KB 且带 PNG magic 但后续全坏：旧实现只判 >1024B 会把它当已完成页信任
        QByteArray corrupt = QByteArrayLiteral("\x89PNG\r\n\x1a\n") + QByteArray(4096, 'Q');
        const bool seeded = WriteFileBytes(
                                QDir(dir).filePath(QStringLiteral(".jm-download.json")),
                                QJsonDocument(meta).toJson(QJsonDocument::Compact))
                            && WriteFileBytes(page1, corrupt);
        Check(QStringLiteral("构造 >1KB 损坏页 + meta"), seeded);

        DownloadManager dmCorrupt(&api);
        dmCorrupt.LoadPersisted();
        DownloadTask t = dmCorrupt.Task(key);
        Check(QStringLiteral("损坏页不进入 done 计数"),
              !t.key.isEmpty() && t.done == 0 && t.total == 2,
              QStringLiteral("%1 done=%2 total=%3")
                  .arg(StateOf(t)).arg(t.done).arg(t.total));
        Check(QStringLiteral("损坏页任务恢复为 Interrupted 且不可见 Done"),
              t.state == DownloadTask::Interrupted && !t.error.isEmpty(), StateOf(t));

        UseImageDomains();
        dmCorrupt.Resume(key);
        const bool idle = dmCorrupt.WaitIdle(15000);
        t = dmCorrupt.Task(key);
        Check(QStringLiteral("续传重下损坏页并完成"),
              idle && t.state == DownloadTask::Done && t.done == 2 && t.failed == 0,
              QStringLiteral("%1 done=%2 failed=%3")
                  .arg(StateOf(t)).arg(t.done).arg(t.failed));
        Check(QStringLiteral("损坏页对应的页被重新请求"),
              server.Count(TlsHttpFixture::PagePath(4005, 1)) == 1,
              QStringLiteral("count=%1").arg(server.Count(TlsHttpFixture::PagePath(4005, 1))));
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("损坏页被完整重下覆盖（字节一致）"),
              ReadFileBytes(page1, &b1) && b1 == pg1.expected,
              QStringLiteral("size=%1").arg(b1.size()));
        Check(QStringLiteral("同章另一页字节一致"),
              ReadFileBytes(QDir(dir).filePath(QStringLiteral("00002.") + suffix), &b2)
                  && b2 == pg2.expected,
              QStringLiteral("size=%1").arg(b2.size()));
    }

    // ================================================== 11) 同名章节目录消歧
    {
        UseImageDomains();
        const QString sameAlbumBase = QDir(root).filePath(QStringLiteral("同名测试/第 1 话"));
        dm.EnqueueChapters(QStringLiteral("2006"), QStringLiteral("同名测试"),
                           {QStringLiteral("5001"), QStringLiteral("5002")},
                           {QStringLiteral("第 1 话"), QStringLiteral("第 1 话")}, QString());
        const bool idle1 = dm.WaitIdle(15000);
        const DownloadTask t1 = dm.Task(QStringLiteral("2006/5001"));
        const DownloadTask t2 = dm.Task(QStringLiteral("2006/5002"));
        const QString sameAlbumSecond = sameAlbumBase + QStringLiteral("-5002");
        Check(QStringLiteral("同 album 同名章节目录按章节 id 消歧"),
              idle1 && t1.state == DownloadTask::Done && t2.state == DownloadTask::Done
                  && QFileInfo(t1.dir).absoluteFilePath()
                         == QFileInfo(sameAlbumBase).absoluteFilePath()
                  && QFileInfo(t2.dir).absoluteFilePath()
                         == QFileInfo(sameAlbumSecond).absoluteFilePath()
                  && QFileInfo(t1.dir).absoluteFilePath() != QFileInfo(t2.dir).absoluteFilePath(),
              QStringLiteral("d1=%1 d2=%2").arg(t1.dir, t2.dir));
        QByteArray a1;
        QByteArray a2;
        QByteArray b1;
        QByteArray b2;
        Check(QStringLiteral("同名章节目录各自落盘完整页"),
              ReadFileBytes(QDir(t1.dir).filePath(QStringLiteral("00001.") + suffix), &a1)
                  && ReadFileBytes(QDir(t1.dir).filePath(QStringLiteral("00002.") + suffix), &a2)
                  && ReadFileBytes(QDir(t2.dir).filePath(QStringLiteral("00001.") + suffix), &b1)
                  && ReadFileBytes(QDir(t2.dir).filePath(QStringLiteral("00002.") + suffix), &b2)
                  && a1 == pg1.expected && a2 == pg2.expected && b1 == pg1.expected
                  && b2 == pg2.expected);
        QJsonObject m1;
        QJsonObject m2;
        QFile f1(QDir(t1.dir).filePath(QStringLiteral(".jm-download.json")));
        QFile f2(QDir(t2.dir).filePath(QStringLiteral(".jm-download.json")));
        if (f1.open(QIODevice::ReadOnly)) {
            m1 = QJsonDocument::fromJson(f1.readAll()).object();
            f1.close();
        }
        if (f2.open(QIODevice::ReadOnly)) {
            m2 = QJsonDocument::fromJson(f2.readAll()).object();
            f2.close();
        }
        Check(QStringLiteral("同名章节目录各自 task 键/meta chapterId 不串"),
              t1.key == QLatin1String("2006/5001")
                  && t2.key == QLatin1String("2006/5002")
                  && m1.value(QStringLiteral("chapterId")).toString() == QLatin1String("5001")
                  && m2.value(QStringLiteral("chapterId")).toString() == QLatin1String("5002"),
              QStringLiteral("m1=%1 m2=%2")
                  .arg(m1.value(QStringLiteral("chapterId")).toString(),
                       m2.value(QStringLiteral("chapterId")).toString()));
        Check(QStringLiteral("同名章节各自只下载自己的页"),
              server.Count(TlsHttpFixture::PagePath(5001, 1)) == 1
                  && server.Count(TlsHttpFixture::PagePath(5002, 1)) == 1,
              QStringLiteral("c1=%1 c2=%2")
                  .arg(server.Count(TlsHttpFixture::PagePath(5001, 1)))
                  .arg(server.Count(TlsHttpFixture::PagePath(5002, 1))));

        // 两个 album 同名、章节同名：目录同样用章节 id 区分，任务键用 albumId/chapterId
        const QString sharedBase = QDir(root).filePath(QStringLiteral("同名作品/第 1 话"));
        dm.EnqueueChapters(QStringLiteral("2007"), QStringLiteral("同名作品"),
                           {QStringLiteral("5003")}, {QStringLiteral("第 1 话")}, QString());
        dm.EnqueueChapters(QStringLiteral("2008"), QStringLiteral("同名作品"),
                           {QStringLiteral("5004")}, {QStringLiteral("第 1 话")}, QString());
        const bool idle2 = dm.WaitIdle(15000);
        const DownloadTask t3 = dm.Task(QStringLiteral("2007/5003"));
        const DownloadTask t4 = dm.Task(QStringLiteral("2008/5004"));
        Check(QStringLiteral("不同 album 同名作品同名章节目录消歧且键不同"),
              idle2 && t3.state == DownloadTask::Done && t4.state == DownloadTask::Done
                  && t3.key == QLatin1String("2007/5003")
                  && t4.key == QLatin1String("2008/5004")
                  && QFileInfo(t3.dir).absoluteFilePath()
                         == QFileInfo(sharedBase).absoluteFilePath()
                  && QFileInfo(t4.dir).absoluteFilePath()
                         == QFileInfo(sharedBase + QStringLiteral("-5004")).absoluteFilePath(),
              QStringLiteral("k3=%1 d3=%2 k4=%3 d4=%4")
                  .arg(t3.key, t3.dir, t4.key, t4.dir));
        QByteArray c1;
        QByteArray c2;
        Check(QStringLiteral("两个同名作品目录各自落盘完整页"),
              ReadFileBytes(QDir(t3.dir).filePath(QStringLiteral("00001.") + suffix), &c1)
                  && ReadFileBytes(QDir(t4.dir).filePath(QStringLiteral("00001.") + suffix), &c2)
                  && c1 == pg1.expected && c2 == pg1.expected);

        DownloadManager dmNames(&api);
        dmNames.LoadPersisted();
        const QStringList keys{QStringLiteral("2006/5001"), QStringLiteral("2006/5002"),
                               QStringLiteral("2007/5003"), QStringLiteral("2008/5004")};
        bool restoredOk = true;
        QString restoredDetail;
        for (const QString &k : keys) {
            const DownloadTask rt = dmNames.Task(k);
            if (rt.key != k || rt.state != DownloadTask::Done || rt.done != 2) {
                restoredOk = false;
                restoredDetail += QStringLiteral("%1:%2; ").arg(k, StateOf(rt));
            }
        }
        Check(QStringLiteral("同名消歧后的 4 个任务重启恢复键唯一且 Done"), restoredOk,
              restoredDetail);
    }

    // ================================================== 12) 解密/解析失败路径
    {
        api.SetDomains({server.HostPort()});   // 单域名：空 images 不会换域名重试
        UseImageDomains();

        // 8001：坏密文（data 解 base64 后 3 字节，非 16 字节块）
        QJsonObject badCipherEnv;
        badCipherEnv.insert(QStringLiteral("code"), 200);
        badCipherEnv.insert(QStringLiteral("data"),
                            QString::fromLatin1(QByteArray("bad").toBase64()));
        server.SetChapterRaw(QStringLiteral("8001"),
                             QJsonDocument(badCipherEnv).toJson(QJsonDocument::Compact));
        // 8002：非 JSON 响应
        server.SetChapterRaw(QStringLiteral("8002"),
                             QByteArrayLiteral("<html><body>502 Bad Gateway</body></html>"),
                             QByteArrayLiteral("text/html"));
        // 8003：合法加密但缺 images 字段
        server.SetChapterPlain(QStringLiteral("8003"),
                               QByteArrayLiteral("{\"id\":\"8003\",\"name\":\"Empty\","
                                                 "\"images\":[],\"series\":[]}"));
        // 8004：envelope 缺 data 字段
        server.SetChapterRaw(QStringLiteral("8004"), QByteArrayLiteral("{\"code\":200}"));

        const QStringList ids{QStringLiteral("8001"), QStringLiteral("8002"),
                              QStringLiteral("8003"), QStringLiteral("8004")};
        const QStringList names{QStringLiteral("Ch1"), QStringLiteral("Ch2"),
                                QStringLiteral("Ch3"), QStringLiteral("Ch4")};
        const QStringList wantErr{QStringLiteral("decrypt failed"),
                                  QStringLiteral("bad envelope"),
                                  QStringLiteral("该章节没有可读页面"),
                                  QStringLiteral("empty data")};
        for (const QString &id : ids)
            chapterEvents.remove(id);

        dm.EnqueueChapters(QStringLiteral("2009"), QStringLiteral("DecryptFail"), ids, names,
                           QString());
        const bool idle = dm.WaitIdle(15000);
        Check(QStringLiteral("解密/解析失败队列能继续推进到全部 Failed"), idle);

        for (int i = 0; i < ids.size(); ++i) {
            const QString id = ids.at(i);
            const QString key = QStringLiteral("2009/") + id;
            const DownloadTask t = dm.Task(key);
            Check(QStringLiteral("解密失败[%1] 任务 Failed 且错误可见").arg(id),
                  t.state == DownloadTask::Failed && t.error.contains(wantErr.at(i)),
                  QStringLiteral("%1 err=%2").arg(StateOf(t), t.error));
            const ChapterEvent ev = chapterEvents.value(id);
            Check(QStringLiteral("解密失败[%1] ChapterReady ok=false").arg(id),
                  ev.seen && !ev.ok && ev.id == id && ev.error.contains(wantErr.at(i)),
                  QStringLiteral("seen=%1 ok=%2 id=%3 err=%4")
                      .arg(ev.seen).arg(ev.ok).arg(ev.id).arg(ev.error));
            Check(QStringLiteral("解密失败[%1] TaskFinished ok=false 且未请求页").arg(id),
                  finishedCounts.value(key) == 1 && !finishedOk.value(key)
                      && !finishedMsg.value(key).isEmpty()
                      && server.Count(TlsHttpFixture::PagePath(id.toInt(), 1)) == 0
                      && server.Count(TlsHttpFixture::PagePath(id.toInt(), 2)) == 0,
                  QStringLiteral("fin=%1 ok=%2 msg=%3 pages=%4/%5")
                      .arg(finishedCounts.value(key)).arg(finishedOk.value(key))
                      .arg(finishedMsg.value(key))
                      .arg(server.Count(TlsHttpFixture::PagePath(id.toInt(), 1)))
                      .arg(server.Count(TlsHttpFixture::PagePath(id.toInt(), 2))));
            Check(QStringLiteral("解密失败[%1] /chapter 只请求一次（无静默域名轮换）").arg(id),
                  server.ChapterCount(id) == 1,
                  QStringLiteral("count=%1").arg(server.ChapterCount(id)));
        }

        bool metaOk = true;
        QString metaDetail;
        for (int i = 0; i < ids.size(); ++i) {
            const QString dir = QDir(root).filePath(QStringLiteral("DecryptFail/") + names.at(i));
            QFile mf(QDir(dir).filePath(QStringLiteral(".jm-download.json")));
            QJsonObject o;
            if (mf.open(QIODevice::ReadOnly)) {
                o = QJsonDocument::fromJson(mf.readAll()).object();
                mf.close();
            }
            if (o.value(QStringLiteral("state")).toString() != QLatin1String("failed")
                || o.value(QStringLiteral("error")).toString().isEmpty()) {
                metaOk = false;
                metaDetail += names.at(i) + QStringLiteral("; ");
            }
        }
        Check(QStringLiteral("解密失败任务的 meta 落盘 state=failed 且带 error"), metaOk,
              metaDetail);
    }

    return Finish();
}

