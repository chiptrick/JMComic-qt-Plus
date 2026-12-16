// C3 解密链路的宿主自检：向量由 openssl CLI 独立生成（不是拿被测实现自证）。
//
// 覆盖：
//   1. token = md5(ts+secret)
//   2. base64 -> AES-256-ECB -> 去 PKCS#7 -> 明文（3 组，含 /setting 的 domain-secret 一组）
//   3. 错 ts / 错密文长度必须返回空（不能把垃圾当 JSON 交给上层）
//   4. 图片切割数（四个门槛分支）与横带重排
//   5. Descramble 边界：num<=1 / num>height / 超大 num 原样返回（不越界不 OOM）；
//      1x1 与空图行为；灰度/索引色 stride（行尾对齐填充）整行保真、调色板保留
//   6. 分块数属性：与官方公式（ord(md5 末位) 取模）逐值一致、阈值边界、stem 剥离规则
//   7. 加解密往返属性：测试侧独立实现 AES-256-ECB 加密（FIPS-197 向量钉住），
//      随机密钥/明文/长度/空白注入往返一致；PKCS#7 坏 padding 与非法入参必须拒绝
//
// 退出码：0 = 全 PASS；1 = 有 FAIL；3 = 有 SKIP（当前无 SKIP 场景，保留约定）
#include "jm_crypto.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QImage>
#include <QList>
#include <QPair>
#include <QRgb>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {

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

void CheckEq(const QString &got, const QString &want, const QString &name)
{
    Check(got == want, name, QStringLiteral("got=[%1] want=[%2]").arg(got, want));
}

void CheckEqInt(int got, int want, const QString &name)
{
    Check(got == want, name, QStringLiteral("got=%1 want=%2").arg(got).arg(want));
}

// 确定性 LCG：属性测试可复现，不依赖标准库分布实现差异。
struct Lcg {
    quint32 state = 1;
    quint32 Next() { state = state * 1664525u + 1013904223u; return state; }
    int Range(int n) { return static_cast<int>(Next() % static_cast<quint32>(n)); }
};

// 生成指定尺寸/格式的随机字节图（含行尾对齐填充）。随机铺满整行，
// 这样"按 width 而不是 bytesPerLine 拷贝"的 stride 缺陷会直接暴露。
QImage MakePatternImage(int w, int h, QImage::Format fmt, quint32 seed)
{
    QImage img(w, h, fmt);
    if (img.isNull())
        return img;
    if (fmt == QImage::Format_Indexed8) {
        QList<QRgb> palette;
        palette.reserve(256);
        for (int i = 0; i < 256; ++i)
            palette.append(qRgb(i, 255 - i, (i * 37) & 0xff));
        img.setColorTable(palette);
    }
    Lcg rng{seed};
    const int bpl = img.bytesPerLine();
    uchar *bits = img.bits();
    for (int y = 0; y < h; ++y) {
        uchar *row = bits + y * bpl;
        for (int x = 0; x < bpl; ++x)
            row[x] = static_cast<uchar>(rng.Next() & 0xff);
    }
    return img;
}

// 逐字节比较（含行尾对齐填充），比 QImage::operator== 更严格：
// 行尾填充被漏拷/错拷也算失败，用于验证 8 位灰度/索引色 stride。
bool RawBytesEqual(const QImage &a, const QImage &b)
{
    if (a.size() != b.size() || a.format() != b.format()
        || a.bytesPerLine() != b.bytesPerLine())
        return false;
    for (int y = 0; y < a.height(); ++y) {
        if (std::memcmp(a.constScanLine(y), b.constScanLine(y),
                        static_cast<size_t>(a.bytesPerLine())) != 0)
            return false;
    }
    return true;
}

// 模拟服务端混淆：按"第一条吃掉余数"切 num 条，再把顺序整体反转。
// Descramble 的切法是"最后一条吃掉余数"，所以两者互为逆运算。
QImage ScrambleForTest(const QImage &page, int num)
{
    if (num <= 1)
        return page;
    const int h = page.height();
    const int c = h / num;
    const int rem = h % num;
    if (c <= 0)
        return page;

    QVector<QPair<int, int>> blocks;   // [start, end)
    blocks.reserve(num);
    int top = 0;
    for (int i = 0; i < num; ++i) {
        const int height = c + (i == 0 ? rem : 0);
        blocks.append(qMakePair(top, top + height));
        top += height;
    }

    QImage out(page.size(), page.format());
    if (page.format() == QImage::Format_Indexed8)
        out.setColorTable(page.colorTable());
    int dy = 0;
    for (int i = num - 1; i >= 0; --i) {
        for (int y = blocks.at(i).first; y < blocks.at(i).second; ++y)
            std::memcpy(out.scanLine(dy++), page.constScanLine(y),
                        static_cast<size_t>(page.bytesPerLine()));
    }
    return out;
}

// ---------------------------------------------------------------- 测试侧 AES 加密
// 产品只实现解密（服务端加密、客户端解），往返属性测试需要一份"加密方向"。
// 这里按 FIPS-197 独立实现 AES-256-ECB 加密（S 盒由 GF(2^8) 乘法逆元 + 仿射变换
// 现场生成），并用 FIPS-197 附录 C.3 的标准向量钉住，避免"两边一起错还互相印证"。

unsigned char GfMul(unsigned char a, unsigned char b)
{
    unsigned char r = 0;
    while (b) {
        if (b & 1)
            r ^= a;
        const bool hi = (a & 0x80) != 0;
        a = static_cast<unsigned char>(a << 1);
        if (hi)
            a ^= 0x1b;
        b >>= 1;
    }
    return r;
}

inline unsigned char Rotl8(unsigned char x, int n)
{
    return static_cast<unsigned char>((x << n) | (x >> (8 - n)));
}

void BuildForwardSbox(unsigned char sbox[256])
{
    for (int i = 0; i < 256; ++i) {
        const unsigned char a = static_cast<unsigned char>(i);
        unsigned char inv = 0;
        if (a != 0) {
            // GF(2^8)* 阶为 255：a^254 = a^-1
            int e = 254;
            unsigned char base = a, r = 1;
            while (e) {
                if (e & 1)
                    r = GfMul(r, base);
                base = GfMul(base, base);
                e >>= 1;
            }
            inv = r;
        }
        sbox[i] = static_cast<unsigned char>(inv ^ Rotl8(inv, 1) ^ Rotl8(inv, 2)
                                             ^ Rotl8(inv, 3) ^ Rotl8(inv, 4) ^ 0x63);
    }
}

// AES-256-ECB 加密（输入必须是 16 字节的倍数，key 必须 32 字节）；失败返回空。
QByteArray Aes256EncryptBlocks(const QByteArray &in, const QByteArray &key)
{
    if (key.size() != 32 || in.isEmpty() || (in.size() % 16) != 0)
        return QByteArray();

    unsigned char sbox[256];
    BuildForwardSbox(sbox);

    // 密钥扩展：Nk=8, Nr=14, 轮密钥 15*16 = 240 字节
    unsigned char rk[240];
    std::memcpy(rk, key.constData(), 32);
    unsigned char rcon = 1;
    for (int i = 32; i < 240; i += 4) {
        unsigned char t[4] = {rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1]};
        if (i % 32 == 0) {
            const unsigned char first = t[0];
            t[0] = static_cast<unsigned char>(sbox[t[1]] ^ rcon);
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[first];
            rcon = GfMul(rcon, 2);
        } else if (i % 32 == 16) {
            for (int k = 0; k < 4; ++k)
                t[k] = sbox[t[k]];
        }
        for (int k = 0; k < 4; ++k)
            rk[i + k] = static_cast<unsigned char>(rk[i + k - 32] ^ t[k]);
    }

    QByteArray out = in;
    auto *p = reinterpret_cast<unsigned char *>(out.data());
    for (int off = 0; off < out.size(); off += 16) {
        unsigned char *s = p + off;
        for (int i = 0; i < 16; ++i)
            s[i] ^= rk[i];
        for (int round = 1; round <= 14; ++round) {
            for (int i = 0; i < 16; ++i)
                s[i] = sbox[s[i]];
            // ShiftRows：状态按列优先 s[row + 4*col]，第 row 行循环左移 row 字节
            for (int row = 1; row < 4; ++row) {
                unsigned char t[4];
                for (int col = 0; col < 4; ++col)
                    t[col] = s[row + 4 * ((col + row) % 4)];
                for (int col = 0; col < 4; ++col)
                    s[row + 4 * col] = t[col];
            }
            if (round < 14) {
                for (int col = 0; col < 4; ++col) {
                    unsigned char *c = s + 4 * col;
                    const unsigned char a0 = c[0], a1 = c[1], a2 = c[2], a3 = c[3];
                    c[0] = static_cast<unsigned char>(GfMul(a0, 2) ^ GfMul(a1, 3) ^ a2 ^ a3);
                    c[1] = static_cast<unsigned char>(a0 ^ GfMul(a1, 2) ^ GfMul(a2, 3) ^ a3);
                    c[2] = static_cast<unsigned char>(a0 ^ a1 ^ GfMul(a2, 2) ^ GfMul(a3, 3));
                    c[3] = static_cast<unsigned char>(GfMul(a0, 3) ^ a1 ^ a2 ^ GfMul(a3, 2));
                }
            }
            for (int i = 0; i < 16; ++i)
                s[i] ^= rk[round * 16 + i];
        }
    }
    return out;
}

// PKCS#7 补位（整块时补满 16 字节）
QByteArray PadPkcs7(const QByteArray &plain)
{
    const int pad = 16 - (plain.size() % 16);
    QByteArray out = plain;
    out.append(QByteArray(pad, static_cast<char>(pad)));
    return out;
}

// 在 base64 串里按固定步长插入空白（服务端历史响应带换行/空格）
QByteArray InsertWhitespace(const QByteArray &b64, int step, bool crlf)
{
    QByteArray out;
    out.reserve(b64.size() + (b64.size() / step + 1) * 2);
    for (int i = 0; i < b64.size(); ++i) {
        if (i > 0 && (i % step) == 0)
            out.append(crlf ? "\r\n" : " ");
        out.append(b64.at(i));
    }
    return out;
}

}  // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);

    // ---- 1. token ----
    CheckEq(QString::fromLatin1(JmCrypto::Md5Hex(QStringLiteral("1700566805185Hcomic3PAPP7R"))),
            QStringLiteral("cce2cb071cd0cf371a2e34fd5ad66fd6"),
            QStringLiteral("md5(ts+secret) 与 Python 一致"));
    CheckEq(JmCrypto::Token(QStringLiteral("1700566805")),
            QStringLiteral("cce2cb071cd0cf371a2e34fd5ad66fd6"),
            QStringLiteral("token = md5(ts + 185Hcomic3PAPP7R)"));
    CheckEq(JmCrypto::TokenParam(QStringLiteral("1700566805")),
            QStringLiteral("1700566805,2.1.15"),
            QStringLiteral("tokenparam = \"<ts>,<ver>\""));
    // 独立向量：printf %s 1700566805+18comicAPPContent | openssl md5
    //   = 68afe23a1ff9e7a3f9c0a846bbf87e6f（Python hashlib 复算一致）。
    // 旧写法拿 Md5Hex(ts+secret) 当期望，只验证拼接方式，secret 写错也照样通过。
    CheckEq(JmCrypto::Token(QStringLiteral("1700566805"), QStringLiteral("18comicAPPContent")),
            QStringLiteral("68afe23a1ff9e7a3f9c0a846bbf87e6f"),
            QStringLiteral("view_template 用独立 secret（独立 md5 向量）"));

    // ---- 2. 接口响应解密（openssl enc -aes-256-ecb 生成） ----
    {
        const QByteArray plain = JmCrypto::DecodeRespData(
            "5P6f3Nu3NCJwYLemCYmf21H4DOLlzm7DQDEXE5fPx6U=", QStringLiteral("1700566805"));
        CheckEq(QString::fromUtf8(plain), QStringLiteral("{\"code\":200,\"msg\":\"hello\"}"),
                QStringLiteral("decode #1 (app secret)"));
    }
    {
        const QByteArray plain = JmCrypto::DecodeRespData(
            "TMe1+R1GyYVAG4gM58HWqmnN82qE/DDJrfk3c0KjuPFeJznvHwmZpScDy0BrYPk0",
            QStringLiteral("1751500000"));
        CheckEq(QString::fromUtf8(plain), QStringLiteral("{\"id\":\"441923\",\"name\":\"[MANA] test\"}"),
                QStringLiteral("decode #2 (带中文/引号)"));
    }
    {
        const QByteArray plain = JmCrypto::DecodeRespData(
            "+FOEPX0oB6LPEQ+kxb8k7QSWWlMH3vpkjGSIrj1YZq4=", QStringLiteral("0"),
            QStringLiteral("diosfjckwpqpdfjkvnqQjsik"));
        CheckEq(QString::fromUtf8(plain), QStringLiteral("{\"Server\":[\"www.cdnhjk.net\"]}"),
                QStringLiteral("decode #3 (domain server secret)"));
    }

    // ---- 3. 失败必须显式返回空 ----
    Check(JmCrypto::DecodeRespData("5P6f3Nu3NCJwYLemCYmf21H4DOLlzm7DQDEXE5fPx6U=",
                                   QStringLiteral("1700566806"))
              .isEmpty(),
          QStringLiteral("错 ts 必须解不出（返回空）"));
    Check(JmCrypto::DecodeRespData("abc", QStringLiteral("1700566805")).isEmpty(),
          QStringLiteral("非 16 字节整数倍必须返回空"));
    Check(JmCrypto::DecodeRespData(QByteArray(), QStringLiteral("1")).isEmpty(),
          QStringLiteral("空输入返回空"));

    // ---- 4. 图片切割 ----
    CheckEqInt(JmCrypto::SegmentationNum(100, 220980, QStringLiteral("00001")), 0,
               QStringLiteral("epsId < scrambleId -> 0（原图）"));
    CheckEqInt(JmCrypto::SegmentationNum(250000, 220980, QStringLiteral("00001")), 10,
               QStringLiteral("268850 以下 -> 固定 10 条"));
    CheckEqInt(JmCrypto::SegmentationNum(420000, 220980, QStringLiteral("00003")), 8,
               QStringLiteral("421926 以下 -> %10*2+2"));
    CheckEqInt(JmCrypto::SegmentationNum(1479594, 220980, QStringLiteral("00001")), 12,
               QStringLiteral("421926 以上 -> %8*2+2"));
    CheckEqInt(JmCrypto::SegmentationNum(3000000, 421926, QStringLiteral("00007")), 2,
               QStringLiteral("大 id 分支 #2"));

    {
        // 8 行、每行像素值=行号的图，4 条横带（每条 2 行）反转后应为 6,7,4,5,2,3,0,1
        QImage src(1, 8, QImage::Format_RGB32);
        for (int y = 0; y < 8; ++y)
            src.setPixel(0, y, qRgb(y, y, y));
        const QImage out = JmCrypto::Descramble(src, 4);
        bool ok = (out.height() == 8);
        QVector<int> rows;
        for (int y = 0; ok && y < 8; ++y) {
            const int v = qRed(out.pixel(0, y));
            rows.append(v);
            static const int want[8] = {6, 7, 4, 5, 2, 3, 0, 1};
            ok = (v == want[y]);
        }
        Check(ok, QStringLiteral("横带反转重排"),
              QStringLiteral("rows=[%1]").arg([&rows] {
                  QStringList parts;
                  for (int v : rows) parts << QString::number(v);
                  return parts.join(QLatin1Char(','));
              }()));
    }

    // ---- 4b. Descramble 边界（替换原恒真空图断言，P3-08） ----
    // 原断言 Descramble(QImage(), 4).isNull() 无论守卫是否被删都成立，无法失败。
    // 这里改为对 1x1 / num>height / 超大 num / num<=1 的行为断言，详见各组注释。
    {
        // 1x1 图配 num=4（num > height）：按安全语义原样返回，不能越界/崩
        QImage one(1, 1, QImage::Format_RGB32);
        one.setPixel(0, 0, qRgb(12, 34, 56));
        const QImage out = JmCrypto::Descramble(one, 4);
        Check(!out.isNull() && out.size() == QSize(1, 1)
                  && out.pixel(0, 0) == qRgb(12, 34, 56),
              QStringLiteral("1x1 图 num>height 原样返回（1 像素保留）"));
    }
    {
        // 3x5 图：num=6 / height+1 / height*2+1 都大于 height，必须原样返回
        QImage img = MakePatternImage(3, 5, QImage::Format_RGB32, 0x1111u);
        bool ok = true;
        for (int num : {6, 7, 11, 100, 1000000}) {
            const QImage out = JmCrypto::Descramble(img, num);
            ok = ok && RawBytesEqual(out, img);
        }
        Check(ok, QStringLiteral("num>height（6/7/11/100/1000000）原样返回不越界"));
    }
    {
        // 超大 num 必须在分配 blocks 之前被 copyHeight<=0 守卫拦住：
        // 若守卫被删，blocks.reserve(INT_MAX) 会直接 bad_alloc 崩掉。
        QImage img = MakePatternImage(2, 8, QImage::Format_RGB32, 0x2222u);
        bool ok = true;
        for (int num : {INT_MAX, INT_MAX - 1, 1000000000}) {
            const QImage out = JmCrypto::Descramble(img, num);
            ok = ok && RawBytesEqual(out, img);
        }
        Check(ok, QStringLiteral("num=INT_MAX 等超大值原样返回（不 OOM/不崩）"));
    }
    {
        // num <= 1（1/0/-1/-100/INT_MIN）原样返回
        QImage img = MakePatternImage(5, 9, QImage::Format_RGB32, 0x3333u);
        bool ok = true;
        for (int num : {1, 0, -1, -100, INT_MIN}) {
            const QImage out = JmCrypto::Descramble(img, num);
            ok = ok && RawBytesEqual(out, img);
        }
        Check(ok, QStringLiteral("num<=1（1/0/-1/-100/INT_MIN）原样返回"));
    }
    {
        // 空图：返回空且不崩（即使 num 超大也在任何分配前返回）
        QImage empty;
        Check(JmCrypto::Descramble(empty, 4).isNull()
                  && JmCrypto::Descramble(empty, INT_MAX).isNull(),
              QStringLiteral("空图输入返回空且不崩"));
    }

    // ---- 4c. 灰度/索引色 stride：行尾对齐填充必须整行搬运 ----
    {
        // Format_Grayscale8 宽 5 → bytesPerLine 为 8（Qt 4 字节对齐），即 stride > width。
        // 随机铺满整行（含 3 字节填充）再混淆/还原，比较整行字节：
        // 若实现按 width 而不是 bytesPerLine 拷贝，行尾填充会丢，这里就会失败。
        QImage gray = MakePatternImage(5, 11, QImage::Format_Grayscale8, 0x4444u);
        Check(gray.bytesPerLine() > gray.width(),
              QStringLiteral("灰度夹具确实存在行尾填充（bytesPerLine=%1 > width=%2）")
                  .arg(gray.bytesPerLine()).arg(gray.width()));
        const int num = 3;   // 11 / 3 = 3，rem = 2，覆盖有余数分块
        const QImage restored = JmCrypto::Descramble(ScrambleForTest(gray, num), num);
        Check(restored.format() == QImage::Format_Grayscale8
                  && restored.size() == gray.size() && RawBytesEqual(restored, gray),
              QStringLiteral("灰度图（stride 5→8）混淆/还原整行字节一致"));
        // 像素值本身也要一致（防御只搬了填充没搬像素的假实现）
        bool pxOk = true;
        for (int y = 0; y < gray.height() && pxOk; ++y)
            for (int x = 0; x < gray.width() && pxOk; ++x)
                pxOk = gray.pixelColor(x, y) == restored.pixelColor(x, y);
        Check(pxOk, QStringLiteral("灰度图逐像素一致"));
    }
    {
        // Format_Indexed8：构造 QImage(w,h,Format_Indexed8) 不会带调色板，
        // Descramble 必须从原图复制调色板，否则索引还在、颜色全错。
        QImage idx = MakePatternImage(5, 10, QImage::Format_Indexed8, 0x5555u);
        const int num = 4;   // 10 / 4 = 2，rem = 2
        const QImage restored = JmCrypto::Descramble(ScrambleForTest(idx, num), num);
        Check(restored.format() == QImage::Format_Indexed8
                  && restored.colorTable() == idx.colorTable(),
              QStringLiteral("索引色图 Descramble 保留调色板"));
        Check(RawBytesEqual(restored, idx),
              QStringLiteral("索引色图（stride 5→8）混淆/还原整行字节一致"));
    }

    // ---- 5. 分块数入参：只喂"文件名主干"（回归：带 .webp 会算出另一条分块数） ----
    CheckEq(JmCrypto::ScrambleStem(QStringLiteral("00005.webp")), QStringLiteral("00005"),
            QStringLiteral("stem: 剥扩展名"));
    CheckEq(JmCrypto::ScrambleStem(
                QStringLiteral("https://cdn-msp.jmapiproxy1.cc/media/photos/1446778/00005.webp")),
            QStringLiteral("00005"), QStringLiteral("stem: 整条 URL"));
    CheckEq(JmCrypto::ScrambleStem(QStringLiteral("00005.webp?v=3&t=1")), QStringLiteral("00005"),
            QStringLiteral("stem: 带查询串"));
    CheckEq(JmCrypto::ScrambleStem(QStringLiteral("00005")), QStringLiteral("00005"),
            QStringLiteral("stem: 本来就没有扩展名"));
    {
        // 真机 5/29 实测：正确分块数是 12（md5("1446778"+"00005") 末位 '5'），
        // 喂带扩展名的 "00005.webp" 会落到 6 —— 这就是"图被切成几条、条间错位"的根因。
        const int good = JmCrypto::SegmentationNum(1446778, 220980,
                                                   JmCrypto::ScrambleStem(QStringLiteral("00005.webp")));
        const int bad = JmCrypto::SegmentationNum(1446778, 220980, QStringLiteral("00005.webp"));
        CheckEqInt(good, 12, QStringLiteral("分块数按主干算 -> 12"));
        Check(good != bad, QStringLiteral("带扩展名必须算出不同的分块数（入参门槛）"),
              QStringLiteral("good=%1 bad=%2").arg(good).arg(bad));
    }

    // ---- 5b. 分块数公式属性：与官方 Python 公式（ord(md5 末位) 取模）逐值一致 ----
    {
        // 官方公式（python/src/tools/tool.py:GetSegmentationNum）：
        //   eps < scramble -> 0；eps < 268850 -> 10；
        //   eps > 421926 -> ord(last)%8*2+2；否则 ord(last)%10*2+2
        // 注意是 ASCII 码取模（Python 的 ord()），不是十六进制数值。
        auto officialNum = [](qint64 epsId, qint64 scrambleId, const QString &name) -> int {
            if (epsId < scrambleId)
                return 0;
            if (epsId < 268850)
                return 10;
            const QByteArray hex = JmCrypto::Md5Hex(QString::number(epsId) + name);
            const int ord = static_cast<unsigned char>(hex.at(hex.size() - 1));
            return (epsId > 421926 ? ord % 8 : ord % 10) * 2 + 2;
        };
        const qint64 scramble = 220980;
        const QVector<qint64> ids = {100, 220979, 220980, 268848, 268849, 268850, 268851,
                                     300000, 421925, 421926, 421927, 500000, 1446778, 3000000,
                                     99999999};
        const QStringList names = {QStringLiteral("00001"), QStringLiteral("00005"),
                                   QStringLiteral("00026"), QStringLiteral("00028"),
                                   QStringLiteral("page_07")};
        bool ok = true;
        QString firstFail;
        for (qint64 eps : ids) {
            for (const QString &name : names) {
                const int got = JmCrypto::SegmentationNum(eps, scramble, name);
                const int want = officialNum(eps, scramble, name);
                if (got != want) {
                    ok = false;
                    firstFail = QStringLiteral("eps=%1 name=%2 got=%3 want=%4")
                                    .arg(eps).arg(name).arg(got).arg(want);
                    break;
                }
            }
            if (!ok)
                break;
        }
        Check(ok, QStringLiteral("SegmentationNum 与官方公式逐值一致（含 268850/421926 边界）"),
              firstFail);
    }
    {
        // 两端门槛的精确行为：268850 进 %10 分支；421927 起进 %8 分支；scrambleId=0 不设守卫
        const qint64 epsMid = 421926;   // %10 分支上界
        const QByteArray hex = JmCrypto::Md5Hex(QString::number(epsMid) + QStringLiteral("00001"));
        const int ord = static_cast<unsigned char>(hex.at(hex.size() - 1));
        CheckEqInt(JmCrypto::SegmentationNum(epsMid, 220980, QStringLiteral("00001")),
                   ord % 10 * 2 + 2, QStringLiteral("eps=421926 仍走 %10 分支"));
        const QByteArray hexTop = JmCrypto::Md5Hex(QString::number(epsMid + 1) + QStringLiteral("00001"));
        const int ordTop = static_cast<unsigned char>(hexTop.at(hexTop.size() - 1));
        CheckEqInt(JmCrypto::SegmentationNum(epsMid + 1, 220980, QStringLiteral("00001")),
                   ordTop % 8 * 2 + 2, QStringLiteral("eps=421927 起走 %8 分支"));
        CheckEqInt(JmCrypto::SegmentationNum(268849, 220980, QStringLiteral("00001")), 10,
                   QStringLiteral("eps=268849 仍固定 10 条"));
        Check(JmCrypto::SegmentationNum(268850, 220980, QStringLiteral("00001")) >= 2,
              QStringLiteral("eps=268850 进入 md5 分支（>=2）"));
        CheckEqInt(JmCrypto::SegmentationNum(100, 0, QStringLiteral("00001")), 10,
                   QStringLiteral("scrambleId=0 不设守卫（与 Python 一致，照常分块）"));
    }
    {
        // 值域属性：eps>=scramble 时结果恒为偶数且 ∈ [2,20]（%10 支）或 [2,16]（%8 支）
        Lcg rng{0xBEEF0001u};
        bool ok = true;
        QString firstFail;
        for (int i = 0; i < 200; ++i) {
            const qint64 eps = 220980 + qint64(rng.Next() % 4000000u);
            const QString name = QStringLiteral("%1").arg(rng.Range(100000), 5, 10, QLatin1Char('0'));
            const int num = JmCrypto::SegmentationNum(eps, 220980, name);
            const int upper = eps > 421926 ? 16 : 20;
            if (num < 2 || num > upper || (num % 2) != 0) {
                ok = false;
                firstFail = QStringLiteral("eps=%1 num=%2 upper=%3").arg(eps).arg(num).arg(upper);
                break;
            }
        }
        Check(ok, QStringLiteral("SegmentationNum 值域/奇偶属性（200 组随机 eps）"), firstFail);
    }
    {
        // stem 规则属性：隐藏文件/多段扩展名/空白/查询串
        CheckEq(JmCrypto::ScrambleStem(QStringLiteral(".hidden")), QStringLiteral(".hidden"),
                QStringLiteral("stem: 点开头隐藏文件不剥"));
        CheckEq(JmCrypto::ScrambleStem(QStringLiteral("a.b.c")), QStringLiteral("a.b"),
                QStringLiteral("stem: 只剥最后一段扩展名"));
        CheckEq(JmCrypto::ScrambleStem(QStringLiteral("  00005.webp  ")), QStringLiteral("00005"),
                QStringLiteral("stem: 前后空白先 trim"));
        CheckEq(JmCrypto::ScrambleStem(QStringLiteral("/dir/00005.webp?x=1#f")), QStringLiteral("00005"),
                QStringLiteral("stem: 查询串+目录+扩展名"));
        CheckEq(JmCrypto::ScrambleStem(QString()), QString(), QStringLiteral("stem: 空串"));
        // 扩展名 vs stem：ScrambleStem(带扩展名) 恒等于主干；
        // 带扩展名与主干的分块数按规约不能恒等（允许个别取模碰撞）
        Lcg rng{0xBEEF0002u};
        bool ok = true;
        int collisions = 0;
        for (int i = 0; i < 50; ++i) {
            const qint64 eps = 500000 + qint64(rng.Next() % 3000000u);
            const QString stem = QStringLiteral("%1").arg(1 + i, 5, 10, QLatin1Char('0'));
            const QString withExt = stem + QStringLiteral(".webp");
            if (JmCrypto::ScrambleStem(withExt) != stem) {
                ok = false;
                break;
            }
            const int good = JmCrypto::SegmentationNum(eps, 220980, stem);
            const int bad = JmCrypto::SegmentationNum(eps, 220980, withExt);
            if (good == bad)
                ++collisions;
        }
        Check(ok, QStringLiteral("ScrambleStem(带扩展名) 恒等于主干（50 组）"));
        Check(collisions < 50,
              QStringLiteral("带扩展名与主干的分块数不能恒等（%1/50 组碰撞）").arg(collisions));
    }

    // ---- 6. 端到端：服务端混淆 -> 按主干算 num -> 还原，必须逐像素还原 ----
    {
        // 1367 行、每行颜色唯一，任何一条横带放错位置都会被抓出来
        const int h = 1367;
        QImage page(8, h, QImage::Format_RGB32);
        for (int y = 0; y < h; ++y)
            page.setPixel(0, y, qRgb(y & 0xff, (y >> 8) & 0xff, (y * 7) & 0xff));
        for (int y = 0; y < h; ++y) {
            for (int x = 1; x < 8; ++x)
                page.setPixel(x, y, page.pixel(0, y));
        }
        const QImage scrambled = ScrambleForTest(page, 12);
        Check(scrambled != page, QStringLiteral("混淆后的图必须与原图不同"));
        const int num = JmCrypto::SegmentationNum(
            1446778, 220980, JmCrypto::ScrambleStem(QStringLiteral("00005.webp")));
        Check(JmCrypto::Descramble(scrambled, num) == page,
              QStringLiteral("12 条横带可逐像素还原（rem=11 的余数分块）"));
        Check(JmCrypto::Descramble(scrambled, 6) != page,
              QStringLiteral("错用 6 条还原必须失败（防止入参再退回带扩展名）"));
    }

    // ---- 6b. Descramble 往返属性（多尺寸/多格式/多 num/余数边界） ----
    {
        const QImage::Format formats[] = {
            QImage::Format_RGB32, QImage::Format_ARGB32, QImage::Format_RGB888,
            QImage::Format_Grayscale8, QImage::Format_Indexed8,
        };
        Lcg rng{0x5EED1234u};
        int cases = 0;
        bool ok = true;
        QString firstFail;
        for (int iter = 0; iter < 80 && ok; ++iter) {
            const int w = 1 + rng.Range(9);
            const int h = 1 + rng.Range(97);
            const QImage::Format fmt = formats[iter % 5];
            const QImage page = MakePatternImage(w, h, fmt, rng.Next());
            QVector<int> nums;
            nums << 2 << 3 << qMax(1, h - 1) << h << (h + 1) << (2 * h + 1)
                 << (1 + rng.Range(h + 2));
            for (int num : nums) {
                ++cases;
                if (num <= 1 || num > h) {
                    // num<=1 / num>height：原样返回
                    if (!RawBytesEqual(JmCrypto::Descramble(page, num), page)) {
                        ok = false;
                        firstFail = QStringLiteral("fmt=%1 %2x%3 num=%4 应原样返回")
                                        .arg(int(fmt)).arg(w).arg(h).arg(num);
                        break;
                    }
                    continue;
                }
                const QImage scrambled = ScrambleForTest(page, num);
                // 双向：还原(混淆(page)) == page 且 混淆(还原(page)) == page（互为逆置换）
                if (!RawBytesEqual(JmCrypto::Descramble(scrambled, num), page)
                    || !RawBytesEqual(ScrambleForTest(JmCrypto::Descramble(page, num), num), page)) {
                    ok = false;
                    firstFail = QStringLiteral("fmt=%1 %2x%3 num=%4 往返不一致")
                                    .arg(int(fmt)).arg(w).arg(h).arg(num);
                    break;
                }
            }
        }
        Check(ok, QStringLiteral("Descramble 往返属性（%1 组：5 种格式 × 1..97 行 × 含余数/边界 num）")
                      .arg(cases),
              firstFail);
    }

    // ---- 7. AES-256-ECB 加解密往返属性 ----
    {
        // 测试侧加密器先过 FIPS-197 附录 C.3 的 AES-256 标准向量
        const QByteArray fipsKey = QByteArray::fromHex(
            "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
        const QByteArray fipsPt = QByteArray::fromHex("00112233445566778899aabbccddeeff");
        const QByteArray fipsCt = Aes256EncryptBlocks(fipsPt, fipsKey);
        Check(fipsCt.toHex() == QByteArrayLiteral("8ea2b7ca516745bfeafc49904b496089"),
              QStringLiteral("测试侧 AES-256 加密器符合 FIPS-197 C.3 向量"),
              QStringLiteral("got=%1").arg(QString::fromLatin1(fipsCt.toHex())));
        // 同一标准向量喂产品解密（与 openssl 向量互补校验）
        Check(JmCrypto::Aes256EcbDecrypt(fipsCt, fipsKey) == fipsPt,
              QStringLiteral("产品解密还原 FIPS-197 C.3 向量"));
    }
    {
        // 直接块接口：65 组随机密钥/随机明文（长度 0..64，补位后 16..80 字节）往返；
        // 同时错 key 不得还原原填充明文。
        Lcg rng{0xA110C0DEu};
        bool ok = true;
        QString firstFail;
        int cases = 0;
        for (int len = 0; len <= 64; ++len) {
            QByteArray key(32, '\0');
            for (int i = 0; i < key.size(); ++i)
                key[i] = static_cast<char>(rng.Next() & 0xff);
            QByteArray plain;
            plain.resize(len);
            for (int i = 0; i < len; ++i)
                plain[i] = static_cast<char>(rng.Next() & 0xff);
            const QByteArray padded = PadPkcs7(plain);
            const QByteArray cipher = Aes256EncryptBlocks(padded, key);
            ++cases;
            if (JmCrypto::Aes256EcbDecrypt(cipher, key) != padded) {
                ok = false;
                firstFail = QStringLiteral("len=%1 往返不一致").arg(len);
                break;
            }
            QByteArray otherKey = key;
            otherKey[0] = static_cast<char>(otherKey.at(0) ^ 0x01);
            if (JmCrypto::Aes256EcbDecrypt(cipher, otherKey) == padded) {
                ok = false;
                firstFail = QStringLiteral("len=%1 错 key 还原成功").arg(len);
                break;
            }
        }
        Check(ok, QStringLiteral("Aes256EcbDecrypt 随机往返属性（%1 组密钥/明文体长）").arg(cases),
              firstFail);
    }
    {
        // 完整接口链：key=md5(ts+secret)，随机 ts/secret/明文，base64 注入换行/空格
        const QString secrets[] = {
            QStringLiteral("185Hcomic3PAPP7R"), QStringLiteral("18comicAPPContent"),
            QStringLiteral("diosfjckwpqpdfjkvnqQjsik"), QStringLiteral("random-secret-x"),
        };
        Lcg rng{0xD11D11D1u};
        bool ok = true;
        QString firstFail;
        int cases = 0;
        for (int iter = 0; iter < 48; ++iter) {
            const QString ts = QString::number(1700000000 + rng.Range(100000));
            const QString secret = secrets[iter % 4];
            const QByteArray key = JmCrypto::Md5Hex(ts + secret);
            const int len = 1 + rng.Range(96);
            QByteArray plain;
            plain.resize(len);
            for (int i = 0; i < len; ++i)
                plain[i] = static_cast<char>(rng.Next() & 0xff);
            const QByteArray cipher = Aes256EncryptBlocks(PadPkcs7(plain), key);
            const QByteArray noisy = InsertWhitespace(cipher.toBase64(), 17, (iter % 2) == 0);
            ++cases;
            if (JmCrypto::DecodeRespData(noisy, ts, secret) != plain) {
                ok = false;
                firstFail = QStringLiteral("iter=%1 ts=%2 len=%3").arg(iter).arg(ts).arg(len);
                break;
            }
        }
        Check(ok, QStringLiteral("DecodeRespData 往返属性（%1 组 ts/secret/明文/空白注入）").arg(cases),
              firstFail);
    }
    {
        // PKCS#7 末字节守卫：0x00 / 0x11 / 0xff 必须拒绝；pad=1 / pad=16 正确裁掉
        const QString ts = QStringLiteral("1751500000");
        const QString secret = QStringLiteral("185Hcomic3PAPP7R");
        const QByteArray key = JmCrypto::Md5Hex(ts + secret);
        auto decodeCrafted = [&](const QByteArray &block) {
            return JmCrypto::DecodeRespData(Aes256EncryptBlocks(block, key).toBase64(), ts, secret);
        };
        QByteArray b0(16, 'x');
        b0[15] = '\0';
        QByteArray b17(16, 'x');
        b17[15] = static_cast<char>(0x11);
        QByteArray bff(16, 'x');
        bff[15] = static_cast<char>(0xff);
        Check(decodeCrafted(b0).isEmpty() && decodeCrafted(b17).isEmpty()
                  && decodeCrafted(bff).isEmpty(),
              QStringLiteral("PKCS#7 坏 padding（0x00/0x11/0xff）返回空"));
        QByteArray pad1(16, 'x');
        pad1[15] = static_cast<char>(1);
        Check(decodeCrafted(pad1) == QByteArray(15, 'x'),
              QStringLiteral("PKCS#7 pad=1 正确裁掉"));
        const QByteArray pad16 = QByteArray(16, 'x') + QByteArray(16, static_cast<char>(16));
        Check(decodeCrafted(pad16) == QByteArray(16, 'x'),
              QStringLiteral("PKCS#7 整块填充（pad=16）正确裁掉"));
    }
    {
        // 非法入参：错误 key 长度 / 非 16 字节倍数输入都必须返回空
        const QByteArray key(32, 'k');
        const QByteArray block(16, 'p');
        const QByteArray ct = Aes256EncryptBlocks(block, key);
        Check(!ct.isEmpty(), QStringLiteral("夹具：测试侧 AES 加密可用"));
        bool ok = true;
        for (int len : {0, 1, 15, 16, 31, 33, 64}) {
            const QByteArray badKey(len, 'k');
            if (!JmCrypto::Aes256EcbDecrypt(ct, badKey).isEmpty())
                ok = false;
        }
        Check(ok, QStringLiteral("Aes256EcbDecrypt 非法 key 长度（0/1/15/16/31/33/64）返回空"));
        ok = true;
        for (int len : {0, 1, 15, 17, 31, 33}) {
            const QByteArray badIn(len, 'c');
            if (!JmCrypto::Aes256EcbDecrypt(badIn, key).isEmpty())
                ok = false;
        }
        Check(ok, QStringLiteral("Aes256EcbDecrypt 非 16 字节倍数输入返回空"));
        Check(JmCrypto::Aes256EcbDecrypt(ct, key) == block,
              QStringLiteral("Aes256EcbDecrypt 基本块往返"));
    }

    std::printf("\nPASS %d / FAIL %d / SKIP %d\n", g_passed, g_failed, g_skipped);
    std::printf("%s\n", g_failed == 0 ? "ALL PASS" : "FAILED");
    if (g_failed > 0)
        return 1;
    return g_skipped > 0 ? 3 : 0;
}
