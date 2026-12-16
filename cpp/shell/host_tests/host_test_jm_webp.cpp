// WebP 内嵌解码器的宿主自检。
// 背景：Qt 6.12 不带 qwebp 插件，JM 图片全是 webp，必须自带解码端。
// 构建只链接解码端（libwebp 的 dec/dsp/utils，不含编码器），所以夹具是离线
// 生成后以 base64 内嵌的小图（均用 Pillow/libwebp 编码）：
//   * kWebpB64         lossless 4x2（8 个已知像素）
//   * kLossyB64        有损 VP8 8x8（四象限纯色，quality=80, method=6）
//   * kLosslessAlphaB64 带 alpha 的 lossless 4x2（lossless=True, exact=True）
//   * kLossyAlphaB64   有损 + alpha 4x2（VP8X + ALPH + VP8，alpha_quality=100）
//   * kOnePixelB64     1x1 lossless 最小尺寸边界
// 覆盖：正常解码（无损/有损/alpha 像素保留）、截断到任意长度安全失败、
//       超大尺寸头被 64M 像素上限拒绝（不分配输出缓冲）、空/垃圾/最小尺寸输入不崩。
// 退出码：0 = 全 PASS；1 = 有 FAIL；3 = 有 SKIP（当前无 SKIP 场景，保留约定）
#include "jm_webp.h"

// 直接读内嵌 libwebp 的特征接口：用来证明"超大尺寸头确实被解析出宽高，
// 随后由 JmWebp::Decode 的 64M 像素上限拒绝"，而不是头本身解析失败。
extern "C" {
#include "../3rdparty/libwebp/src/webp/decode.h"
}

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QString>

#include <cstdint>
#include <cstdio>

namespace {

// lossless 4x2，8 个已知像素（见 kWant）
const char *kWebpB64 =
    "UklGRkIAAABXRUJQVlA4TDYAAAAvA0AAAD9AJgwxHcTU/1WDTNomf/3O/giybTaSu93fYfMf9IAcAdJmOwgF0JhMANm0i+h/YAM=";
// 有损 VP8 8x8：左上红 / 右上绿 / 左下蓝 / 右下黄
const char *kLossyB64 =
    "UklGRnAAAABXRUJQVlA4IGQAAADQAgCdASoIAAgAAUAmJbACdEf/7gBvAH9ABXGcvzEAAP72k/0UL+OT+8pBf/GL"
    "/85j3oF09bzs/8H7UX//yP13Zj8//+4ACdf/9Nle/8EIWSu/Cy+zZ/14f/KTwCz/s8HawAAA";
// lossless + alpha 4x2（VP8L alpha bit 置位）
const char *kLosslessAlphaB64 =
    "UklGRk4AAABXRUJQVlA4TEIAAAAvA0AAED9AmG20ORzm+X+nQSZt097zO/slyLbZRA53f4eRiWC8Zmy66L+6CIBkPEQL6W39PwgF0NiKJYGEiuh/kAM=";
// 有损 + alpha 4x2（VP8X flags=0x10 + ALPH + VP8）
const char *kLossyAlphaB64 =
    "UklGRoIAAABXRUJQVlA4WAoAAAAQAAAAAwAAAQAAQUxQSAkAAAAAgABA/zP/AcgAVlA4IFIAAAAwAwCdASoEAAIA"
    "AUAmJagCdHIAqgD+AZQB+gA5yszKcFjwAP7SHM/7jfpkpWNunBvetbQ5qrC/57c8I/+sf4ols0fIX/j/M5i2Z/L/M5it4AAA";
// 1x1 lossless，像素 (10, 200, 30)
const char *kOnePixelB64 =
    "UklGRh4AAABXRUJQVlA4TBEAAAAvAAAAAAdQ5CrUo/+BiOh/AAA=";

struct Pixel { int r, g, b, a; };
const Pixel kWant[8] = {
    {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255},
    {128, 128, 128, 255}, {255, 0, 255, 255}, {0, 255, 255, 255}, {10, 20, 30, 255},
};
// 带 alpha 的 8 个像素：覆盖 alpha=0/1/51/64/128/200/255 与透明像素下的 RGB
const Pixel kWantAlpha[8] = {
    {255, 0, 0, 128}, {0, 255, 0, 0}, {0, 0, 255, 64}, {255, 255, 0, 255},
    {128, 128, 128, 51}, {255, 0, 255, 255}, {0, 255, 255, 1}, {10, 20, 30, 200},
};
const int kWantLossyAlpha[8] = {128, 0, 64, 255, 51, 255, 1, 200};

int g_passed = 0;
int g_failed = 0;
int g_skipped = 0;

void Check(bool ok, const QString &name, const QString &detail = QString())
{
    if (ok) {
        ++g_passed;
        std::printf("[ok]   %s\n", qPrintable(name));
        return;
    }
    ++g_failed;
    std::printf("[FAIL] %s%s%s\n", qPrintable(name),
                detail.isEmpty() ? "" : " -- ", qPrintable(detail));
}

QByteArray DecodeB64(const char *b64)
{
    return QByteArray::fromBase64(QByteArray(b64));
}

QImage DecodeFixture(const char *b64)
{
    return JmWebp::Decode(DecodeB64(b64));
}

// 逐像素比对（含 alpha）
void CheckPixels(const QImage &img, const Pixel *want, int count, const QString &name)
{
    int bad = -1;
    QColor gotBad;
    for (int i = 0; i < count; ++i) {
        const QColor c = img.pixelColor(i % img.width(), i / img.width());
        const Pixel &w = want[i];
        if (c.red() != w.r || c.green() != w.g || c.blue() != w.b || c.alpha() != w.a) {
            bad = i;
            gotBad = c;
            break;
        }
    }
    Check(bad < 0, name,
          bad < 0 ? QString()
                  : QStringLiteral("pixel %1 got rgba(%2,%3,%4,%5) want rgba(%6,%7,%8,%9)")
                        .arg(bad)
                        .arg(gotBad.red()).arg(gotBad.green()).arg(gotBad.blue()).arg(gotBad.alpha())
                        .arg(want[bad].r).arg(want[bad].g).arg(want[bad].b).arg(want[bad].a));
}

// 区域平均色（有损图无法逐像素精确比对）
bool RegionAverage(const QImage &img, int x0, int y0, int x1, int y1, int *r, int *g, int *b)
{
    qint64 sr = 0, sg = 0, sb = 0;
    int n = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const QColor c = img.pixelColor(x, y);
            sr += c.red();
            sg += c.green();
            sb += c.blue();
            ++n;
        }
    }
    if (n == 0)
        return false;
    *r = int(sr / n);
    *g = int(sg / n);
    *b = int(sb / n);
    return true;
}

// 把合法夹具截断到每个前缀长度：解码器不得崩溃，且任何截断流都不得解码成功。
void CheckTruncations(const char *b64, const QString &name)
{
    const QByteArray data = DecodeB64(b64);
    int decodedOk = 0;
    for (int len = 0; len < data.size(); ++len) {
        if (!JmWebp::Decode(data.left(len)).isNull())
            ++decodedOk;
    }
    Check(decodedOk == 0, name,
          QStringLiteral("%1/%2 prefixes decoded non-null")
              .arg(decodedOk).arg(data.size() - 1));
}

void AppendLe32(QByteArray &out, quint32 v)
{
    out.append(static_cast<char>(v & 0xff));
    out.append(static_cast<char>((v >> 8) & 0xff));
    out.append(static_cast<char>((v >> 16) & 0xff));
    out.append(static_cast<char>((v >> 24) & 0xff));
}

// 手工构造 VP8X 头：只带画布声明、不带 VP8/VP8L 位流。
// libwebp 的 WebPGetInfo 在 VP8X 存在且位流数据不足时仍会返回画布宽高，
// 所以它能用来验证"超大画布声明被 JmWebp 的像素上限拦截"。
QByteArray MakeVp8xHeader(int width, int height, quint8 flags)
{
    QByteArray out;
    out.append("RIFF", 4);
    AppendLe32(out, 4 + 8 + 10);   // "WEBP" + chunk header + VP8X payload(10)
    out.append("WEBP", 4);
    out.append("VP8X", 4);
    AppendLe32(out, 10);           // VP8X chunk size 固定 10
    out.append(static_cast<char>(flags));
    out.append(3, '\0');           // reserved
    const quint32 w1 = static_cast<quint32>(width - 1) & 0xffffffu;
    const quint32 h1 = static_cast<quint32>(height - 1) & 0xffffffu;
    out.append(static_cast<char>(w1 & 0xff));
    out.append(static_cast<char>((w1 >> 8) & 0xff));
    out.append(static_cast<char>((w1 >> 16) & 0xff));
    out.append(static_cast<char>(h1 & 0xff));
    out.append(static_cast<char>((h1 >> 8) & 0xff));
    out.append(static_cast<char>((h1 >> 16) & 0xff));
    return out;
}

// 改写 VP8L 头的宽高字段（offset 20 是 0x2f 签名，21..24 是 32 位小端：
//   bit[0..13]=width-1, bit[14..27]=height-1, bit[28]=alpha, bit[29..31]=version）
QByteArray PatchLosslessDims(const QByteArray &src, int width, int height)
{
    if (src.size() < 25 || static_cast<unsigned char>(src.at(20)) != 0x2f)
        return QByteArray();
    QByteArray out = src;
    const quint32 bits = (static_cast<quint32>(width - 1) & 0x3fffu)
                         | ((static_cast<quint32>(height - 1) & 0x3fffu) << 14);
    char *p = out.data();
    p[21] = static_cast<char>(bits & 0xff);
    p[22] = static_cast<char>((bits >> 8) & 0xff);
    p[23] = static_cast<char>((bits >> 16) & 0xff);
    p[24] = static_cast<char>((bits >> 24) & 0xff);
    return out;
}

bool PeekInfo(const QByteArray &data, int *w, int *h)
{
    return WebPGetInfo(reinterpret_cast<const uint8_t *>(data.constData()),
                       static_cast<size_t>(data.size()), w, h)
           != 0;
}

}  // namespace

int main()
{
    const QByteArray data = DecodeB64(kWebpB64);
    Check(JmWebp::IsWebp(data), "RIFF....WEBP magic detected");

    // ---- 无损（既有基线与 1x1 最小尺寸） ----
    const QImage img = JmWebp::Decode(data);
    Check(!img.isNull(), "decode returns image");
    if (!img.isNull()) {
        Check(img.width() == 4 && img.height() == 2, "size is 4x2");
        CheckPixels(img, kWant, 8, "all 8 pixels match (lossless)");
    } else {
        // 首图失败时后面的像素断言全部失败，保证计数如实
        Check(false, "size is 4x2");
        Check(false, "all 8 pixels match (lossless)");
    }

    {
        const QImage one = DecodeFixture(kOnePixelB64);
        Check(!one.isNull() && one.width() == 1 && one.height() == 1,
              "1x1 lossless minimal image decodes");
        if (!one.isNull()) {
            const QColor c = one.pixelColor(0, 0);
            Check(c.red() == 10 && c.green() == 200 && c.blue() == 30 && c.alpha() == 255,
                  "1x1 pixel value preserved",
                  QStringLiteral("got rgba(%1,%2,%3,%4)")
                      .arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha()));
        } else {
            Check(false, "1x1 pixel value preserved");
        }
    }

    // ---- 有损 VP8 ----
    {
        const QImage lossy = DecodeFixture(kLossyB64);
        Check(!lossy.isNull(), "lossy VP8 decode returns image");
        if (!lossy.isNull()) {
            Check(lossy.width() == 8 && lossy.height() == 8, "lossy size is 8x8");
            int avg[4][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
            bool gotAll = true;
            gotAll = RegionAverage(lossy, 0, 0, 4, 4, &avg[0][0], &avg[0][1], &avg[0][2]) && gotAll;
            gotAll = RegionAverage(lossy, 4, 0, 8, 4, &avg[1][0], &avg[1][1], &avg[1][2]) && gotAll;
            gotAll = RegionAverage(lossy, 0, 4, 4, 8, &avg[2][0], &avg[2][1], &avg[2][2]) && gotAll;
            gotAll = RegionAverage(lossy, 4, 4, 8, 8, &avg[3][0], &avg[3][1], &avg[3][2]) && gotAll;
            // 四象限主色：左上红 / 右上绿 / 左下蓝 / 右下黄（有损允许偏差，只判主色占优）
            const bool qok = gotAll
                             && avg[0][0] > 170 && avg[0][1] < 80 && avg[0][2] < 80
                             && avg[1][1] > 180 && avg[1][0] < 100 && avg[1][2] < 80
                             && avg[2][2] > 150 && avg[2][0] < 80 && avg[2][1] < 80
                             && avg[3][0] > 180 && avg[3][1] > 180 && avg[3][2] < 100;
            QString detail = QStringLiteral("TL(%1,%2,%3) TR(%4,%5,%6) BL(%7,%8,%9) BR(%10,%11,%12)");
            detail = detail.arg(avg[0][0]).arg(avg[0][1]).arg(avg[0][2])
                         .arg(avg[1][0]).arg(avg[1][1]).arg(avg[1][2])
                         .arg(avg[2][0]).arg(avg[2][1]).arg(avg[2][2])
                         .arg(avg[3][0]).arg(avg[3][1]).arg(avg[3][2]);
            Check(qok, "lossy 4 quadrants decode to expected dominant colors", detail);
            bool opaque = true;
            for (int y = 0; y < 8 && opaque; ++y)
                for (int x = 0; x < 8 && opaque; ++x)
                    opaque = lossy.pixelColor(x, y).alpha() == 255;
            Check(opaque, "lossy VP8 alpha channel is opaque");
        } else {
            Check(false, "lossy size is 8x8");
            Check(false, "lossy 4 quadrants decode to expected dominant colors");
            Check(false, "lossy VP8 alpha channel is opaque");
        }
    }

    // ---- alpha 保留：lossless 精确 RGBA ----
    {
        const QImage alpha = DecodeFixture(kLosslessAlphaB64);
        Check(!alpha.isNull(), "lossless alpha decode returns image");
        if (!alpha.isNull()) {
            Check(alpha.width() == 4 && alpha.height() == 2, "lossless alpha size is 4x2");
            CheckPixels(alpha, kWantAlpha, 8,
                        "lossless alpha keeps exact rgba (alpha=0/1/51/64/128/200/255)");
        } else {
            Check(false, "lossless alpha size is 4x2");
            Check(false, "lossless alpha keeps exact rgba (alpha=0/1/51/64/128/200/255)");
        }
    }

    // ---- alpha 保留：VP8X + ALPH + VP8（有损 RGB，alpha 通道精确） ----
    {
        const QImage la = DecodeFixture(kLossyAlphaB64);
        Check(!la.isNull(), "VP8X+ALPH lossy alpha decode returns image");
        if (!la.isNull()) {
            Check(la.width() == 4 && la.height() == 2, "lossy alpha size is 4x2");
            int bad = -1;
            int gotAlpha = -1;
            for (int i = 0; i < 8; ++i) {
                const int a = la.pixelColor(i % 4, i / 4).alpha();
                if (a != kWantLossyAlpha[i]) {
                    bad = i;
                    gotAlpha = a;
                    break;
                }
            }
            Check(bad < 0, "VP8X+ALPH alpha channel preserved exactly",
                  bad < 0 ? QString()
                          : QStringLiteral("pixel %1 alpha=%2 want=%3")
                                .arg(bad).arg(gotAlpha).arg(kWantLossyAlpha[bad]));
        } else {
            Check(false, "lossy alpha size is 4x2");
            Check(false, "VP8X+ALPH alpha channel preserved exactly");
        }
    }

    // ---- 截断：合法夹具截到每个前缀长度都不得解码成功/崩溃 ----
    CheckTruncations(kWebpB64, "lossless truncated at every prefix length -> null, no crash");
    CheckTruncations(kLossyB64, "lossy truncated at every prefix length -> null, no crash");
    CheckTruncations(kLosslessAlphaB64,
                     "lossless alpha truncated at every prefix length -> null, no crash");
    CheckTruncations(kLossyAlphaB64,
                     "VP8X+ALPH truncated at every prefix length -> null, no crash");
    CheckTruncations(kOnePixelB64, "1x1 truncated at every prefix length -> null, no crash");

    // ---- 垃圾 / 空输入 / 头边界 ----
    Check(JmWebp::Decode(QByteArray()).isNull(), "empty input returns null");
    Check(JmWebp::Decode("not a webp").isNull(), "garbage input returns null");
    Check(JmWebp::Decode(QByteArray(64, '\0')).isNull(), "all-zero buffer returns null");
    {
        // RIFF size 字段自洽（12），但块是垃圾 "JUNKJUNK"：必须失败不崩
        QByteArray junk = QByteArrayLiteral("RIFF");
        AppendLe32(junk, 12);
        junk.append("WEBP", 4);
        junk.append("JUNKJUNK", 8);
        Check(JmWebp::Decode(junk).isNull(), "RIFF/WEBP with junk chunk returns null");
    }
    {
        // IsWebp 边界：必须完整 12 字节头且有负载（size > 12）；12 字节头不算 webp
        const QByteArray headerOnly = QByteArray::fromHex("524946460000000057454250");  // RIFF....WEBP
        Check(!JmWebp::IsWebp(headerOnly) && JmWebp::Decode(headerOnly).isNull(),
              "12-byte header only rejected (size > 12 boundary)");
        const QByteArray thirteen = headerOnly + QByteArray(1, '\0');
        Check(JmWebp::IsWebp(thirteen) && JmWebp::Decode(thirteen).isNull(),
              "13-byte RIFF/WEBP with zero riff size fails decode");
        Check(!JmWebp::IsWebp(QByteArray::fromHex("524946460000000057454258")),
              "wrong form type WEBX rejected");
    }
    {
        // VP8X 头（画布 10x10）但缺少 VP8/VP8L 位流：特征解析能读出宽高，实际解码失败
        const QByteArray vp8xSmall = MakeVp8xHeader(10, 10, 0);
        int w = 0, h = 0;
        Check(PeekInfo(vp8xSmall, &w, &h) && w == 10 && h == 10,
              "fixture: VP8X-only header exposes canvas 10x10",
              QStringLiteral("info ok=%1 %2x%3").arg(w == 10 && h == 10 ? 1 : 0).arg(w).arg(h));
        Check(JmWebp::Decode(vp8xSmall).isNull(),
              "VP8X header without bitstream returns null");
    }

    // ---- 超大尺寸头：声明像素数超过 64M 上限必须直接拒绝（不分配输出缓冲） ----
    {
        // 1) VP8L 头声明 16384 x 4097 = 67,125,248 像素（> 64Mi，仍在 VP8L 14 位尺寸上限内）。
        //    先用 WebPGetInfo 证明宽高确实被解析出来，再由 Decode 的像素上限拦截；
        //    若守卫缺失，会先 resize 约 268MB 输出缓冲。
        const QByteArray patched = PatchLosslessDims(data, 16384, 4097);
        int w = 0, h = 0;
        const bool info = !patched.isEmpty() && PeekInfo(patched, &w, &h);
        Check(info && w == 16384 && h == 4097,
              "fixture: patched VP8L header declares 16384x4097",
              QStringLiteral("info=%1 %2x%3").arg(info ? 1 : 0).arg(w).arg(h));
        Check(JmWebp::Decode(patched).isNull(),
              "oversized VP8L (16384x4097) rejected without allocation");
    }
    {
        // 2) VP8X 画布声明 100000 x 1000 = 1e8 像素（> 64Mi，且低于 libwebp 自己的
        //    2^32 面积上限，所以 WebPGetInfo 接受；若守卫缺失会先 resize 约 400MB）。
        const QByteArray huge = MakeVp8xHeader(100000, 1000, 0);
        int w = 0, h = 0;
        const bool info = PeekInfo(huge, &w, &h);
        Check(info && w == 100000 && h == 1000,
              "fixture: VP8X header declares 100000x1000",
              QStringLiteral("info=%1 %2x%3").arg(info ? 1 : 0).arg(w).arg(h));
        Check(JmWebp::Decode(huge).isNull(),
              "oversized VP8X (100000x1000) rejected without allocation");
    }

    std::printf("\nPASS %d / FAIL %d / SKIP %d\n", g_passed, g_failed, g_skipped);
    std::printf("%s\n", g_failed == 0 ? "ALL PASS" : "FAILED");
    if (g_failed > 0)
        return 1;
    return g_skipped > 0 ? 3 : 0;
}
