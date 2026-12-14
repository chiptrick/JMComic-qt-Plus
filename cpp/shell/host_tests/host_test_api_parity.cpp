// C3 API 对齐（P0/P1/P2）宿主测试：不联网的纯函数断言 + 真实 NetClient 的重试预算断言。
//
// 覆盖（每项对应 docs/api_gap_vs_upstream_2026-12-13.md 的编号）：
//   P0-1 非幂等写操作不重试：FavoriteAdd / FavoriteFolderAdd / SendComment /
//        BuyAlbum 在传输层失败时只尝试 1 次；GET（Search / FetchAlbum）仍为 2 次。
//   P0-2 tokenparam 兜底版本 = 2.1.15（/setting 覆盖由 QML 启动调用，见源码门禁）。
//   P0-3 图片请求头 = X-Requested-With + Accept-Language（三处下载共用 ImageHeaders）。
//   P1-5 JM 前缀 ID 归一化；P1-6 明文剥 BOM；P1-7 重复打卡文案识别。
//   P2-9 album liked / series_id / 章节 ID 重定向判定。
//
// 用法：host_test_api_parity            # 离线（默认，不触网）
//       host_test_api_parity --live     # 追加真实接口端到端（需要网络）
#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QObject>
#include <QTimer>

#include <cstdio>
#include <functional>

#include "jm_api.h"
#include "jm_crypto.h"
#include "net_client.h"
#include "proxy_config.h"

namespace {

int g_pass = 0;
int g_fail = 0;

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

void Pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// ------------------------------------------------------------------ 纯函数

void RunNormalizeId()
{
    const struct {
        const char *in;
        const char *want;
    } cases[] = {
        {"43210", "43210"},
        {" 43210 ", "43210"},
        {"JM12341", "12341"},
        {"jm12341", "12341"},
        {"Jm777", "777"},
        {"https://18comic.vip/photo/412038", "412038"},
        {"https://18comic.vip/photos/412038/", "412038"},
        {"https://18comic.vip/album/412038", "412038"},
        {"https://18comic.vip/album/?id=412038", "412038"},
        {"https://x/album?id=412038&page=2", "412038"},
        {"not-an-id", "not-an-id"},
        {"JMabc", "JMabc"},
        {"", ""},
    };
    for (const auto &c : cases) {
        const QString got = JmApi::NormalizeId(QString::fromUtf8(c.in));
        Check(QStringLiteral("NormalizeId(\"%1\")").arg(QString::fromUtf8(c.in)),
              got == QString::fromUtf8(c.want),
              QStringLiteral("got=[%1] want=[%2]").arg(got, QString::fromUtf8(c.want)));
    }
}

void RunStripBom()
{
    const QByteArray withBom = QByteArrayLiteral("\xEF\xBB\xBF") + QByteArrayLiteral("{\"a\":1}");
    Check(QStringLiteral("StripBom removes UTF-8 BOM"),
          JmApi::StripBom(withBom) == QByteArrayLiteral("{\"a\":1}"));
    Check(QStringLiteral("StripBom keeps plain"),
          JmApi::StripBom(QByteArrayLiteral("{\"a\":1}")) == QByteArrayLiteral("{\"a\":1}"));
    Check(QStringLiteral("StripBom empty"), JmApi::StripBom(QByteArray()).isEmpty());
    // 只有前缀 BOM 才剥：正文中间的 EF BB BF 是合法 UTF-8 字符，不能动。
    const QByteArray mid = QByteArrayLiteral("{\"a\":\"") + QByteArrayLiteral("\xEF\xBB\xBF")
                           + QByteArrayLiteral("\"}");
    Check(QStringLiteral("StripBom leaves inner U+FEFF"), JmApi::StripBom(mid) == mid);
}

void RunImageHeaders()
{
    const auto headers = JmCrypto::ImageHeaders();
    Check(QStringLiteral("ImageHeaders size == 2"), headers.size() == 2,
          QStringLiteral("got=%1").arg(headers.size()));
    if (headers.size() != 2)
        return;
    Check(QStringLiteral("ImageHeaders X-Requested-With"),
          headers.at(0).first == QByteArrayLiteral("X-Requested-With")
              && headers.at(0).second == QByteArrayLiteral("com.JMComic3.app"),
          QStringLiteral("%1: %2").arg(QString::fromLatin1(headers.at(0).first),
                                       QString::fromLatin1(headers.at(0).second)));
    Check(QStringLiteral("ImageHeaders Accept-Language"),
          headers.at(1).first == QByteArrayLiteral("Accept-Language")
              && headers.at(1).second.startsWith(QByteArrayLiteral("zh-CN")),
          QStringLiteral("%1: %2").arg(QString::fromLatin1(headers.at(1).first),
                                       QString::fromLatin1(headers.at(1).second)));
}

void RunSignKeywords()
{
    const char *yes[] = {
        "今天已經簽到過了", "今天已经签到过了", "已完成打卡", "今天已经签到",
        "今日已完成",       "已簽到",           "簽到過",     "已完成",
        "已签到",           "签到过",
    };
    for (const char *msg : yes) {
        const QString m = QString::fromUtf8(msg);
        Check(QStringLiteral("IsAlreadySignedMsg(%1)").arg(m), JmApi::IsAlreadySignedMsg(m));
    }
    const char *no[] = {"Jcoin:10 EXP:10", "", "签到失败", "未登录"};
    for (const char *msg : no) {
        const QString m = QString::fromUtf8(msg);
        Check(QStringLiteral("!IsAlreadySignedMsg(%1)").arg(m), !JmApi::IsAlreadySignedMsg(m));
    }
}

void RunAlbumFields()
{
    const QByteArray payload = QByteArrayLiteral(
        R"({"id":"412038","name":"n","author":["a"],"liked":true,"series_id":"400222",
            "series":[],"total_photos":1})");
    const JmAlbum a = JmApi::ParseAlbumPayload(payload, QStringLiteral("412038"),
                                              QStringLiteral("cdn.example"));
    Check(QStringLiteral("album.liked"), a.liked);
    Check(QStringLiteral("album.series_id"), a.seriesId == QStringLiteral("400222"), a.seriesId);

    // 字符串形式的布尔/数字也要吃（服务端不同账号形态不一致）
    const QByteArray text = QByteArrayLiteral(
        R"({"id":"1","liked":"true","series_id":400222,"series":[]})");
    const JmAlbum b = JmApi::ParseAlbumPayload(text, QStringLiteral("1"),
                                              QStringLiteral("cdn.example"));
    Check(QStringLiteral("album.liked (string)"), b.liked);
    Check(QStringLiteral("album.series_id (number)"), b.seriesId == QStringLiteral("400222"),
          b.seriesId);

    Check(QStringLiteral("redirect: chapter id -> parent"),
          JmApi::AlbumNeedsRedirect(QStringLiteral("400222"), QStringLiteral("412038")));
    Check(QStringLiteral("redirect: series_id 0 = none"),
          !JmApi::AlbumNeedsRedirect(QStringLiteral("0"), QStringLiteral("1471982")));
    Check(QStringLiteral("redirect: empty = none"),
          !JmApi::AlbumNeedsRedirect(QString(), QStringLiteral("1471982")));
    Check(QStringLiteral("redirect: self = none"),
          !JmApi::AlbumNeedsRedirect(QStringLiteral("1471982"), QStringLiteral("1471982")));
}

void RunVersionConstants()
{
    Check(QStringLiteral("kAppVersion == 2.1.15"),
          QLatin1String(JmCrypto::kAppVersion) == QLatin1String("2.1.15"),
          QString::fromLatin1(JmCrypto::kAppVersion));
    Check(QStringLiteral("TokenParam default carries 2.1.15"),
          JmCrypto::TokenParam(QStringLiteral("1700566805"))
              == QStringLiteral("1700566805,2.1.15"));

    Check(QStringLiteral("CompareVersions 2.1.16 > 2.1.15"),
          JmApi::CompareVersions(QStringLiteral("2.1.16"), QStringLiteral("2.1.15")) == 1);
    Check(QStringLiteral("CompareVersions equal"),
          JmApi::CompareVersions(QStringLiteral("2.1.15"), QStringLiteral("2.1.15")) == 0);
    Check(QStringLiteral("CompareVersions 1 < 2.1.15"),
          JmApi::CompareVersions(QStringLiteral("1"), QStringLiteral("2.1.15")) == -1);
    Check(QStringLiteral("CompareVersions padded length"),
          JmApi::CompareVersions(QStringLiteral("2.1.15.1"), QStringLiteral("2.1.15")) == 1);
    Check(QStringLiteral("CompareVersions numeric not lexical"),
          JmApi::CompareVersions(QStringLiteral("2.10"), QStringLiteral("2.9")) == 1);
    // 账号接口不能走 US 反代（反代不转发 AVS Cookie，会把有效会话误判 401）
    Check(QStringLiteral("NeedsDirectSession /login"), JmApi::NeedsDirectSession("/login"));
    Check(QStringLiteral("NeedsDirectSession /favorite"),
          JmApi::NeedsDirectSession("/favorite"));
    Check(QStringLiteral("NeedsDirectSession /favorite_folder"),
          JmApi::NeedsDirectSession("/favorite_folder"));
    Check(QStringLiteral("NeedsDirectSession /daily_chk"),
          JmApi::NeedsDirectSession("/daily_chk"));
    Check(QStringLiteral("NeedsDirectSession /comment"),
          JmApi::NeedsDirectSession("/comment"));
    Check(QStringLiteral("NeedsDirectSession /watch_list"),
          JmApi::NeedsDirectSession("/watch_list"));
    Check(QStringLiteral("public /setting may use proxy"),
          !JmApi::NeedsDirectSession("/setting"));
    Check(QStringLiteral("public /album may use proxy"),
          !JmApi::NeedsDirectSession("/album"));
}

// ------------------------------------------------------- 重试预算（真实 NetClient）

struct AttemptResult
{
    bool finished = false;
    int attempts = 0;
    QString errorCode;
};

AttemptResult FireAndWait(NetClient &net, const std::function<void()> &fire)
{
    AttemptResult out;
    QMetaObject::Connection c = QObject::connect(
        &net, &NetClient::Finished, [&out](const NetResult &r) {
            out.finished = true;
            out.attempts = r.attempts;
            out.errorCode = r.errorCode;
        });
    fire();
    QElapsedTimer t;
    t.start();
    while (!out.finished && t.elapsed() < 15000)
        Pump(20);
    QObject::disconnect(c);
    Pump(30);  // 让 JmApi 的 handler/Pump 收口
    return out;
}

void RunRetryBudget()
{
    // 关掉 H3：本机死端口上的 UDP 探测会拖慢时序，且与重试次数无关。
    ProxyConfig::SetHttp3Enabled(false);

    NetClient net;
    JmApi api(&net);
    api.SetDomains({QStringLiteral("127.0.0.1:1")});
    api.SetImageDomains({QStringLiteral("127.0.0.1:1")});
    api.RestoreSession(QByteArrayLiteral("avs-for-test"), QStringLiteral("u"));

    // 对照：GET 默认 1 次重试 -> 总尝试 2 次。
    {
        const AttemptResult r = FireAndWait(net, [&] { api.Search(QStringLiteral("x")); });
        Check(QStringLiteral("GET /search attempts == 2 (retries=1)"),
              r.finished && r.attempts == 2,
              QStringLiteral("finished=%1 attempts=%2 code=%3")
                  .arg(r.finished)
                  .arg(r.attempts)
                  .arg(r.errorCode));
    }
    {
        const AttemptResult r = FireAndWait(net, [&] { api.FetchAlbum(QStringLiteral("1")); });
        Check(QStringLiteral("GET /album attempts == 2 (retries=1)"),
              r.finished && r.attempts == 2,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }

    // P0-1：非幂等写操作 retries=0 -> 只尝试 1 次。
    {
        const AttemptResult r = FireAndWait(net, [&] { api.FavoriteAdd(QStringLiteral("123")); });
        Check(QStringLiteral("POST /favorite attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r =
            FireAndWait(net, [&] { api.FavoriteFolderAdd(QStringLiteral("folder")); });
        Check(QStringLiteral("POST /favorite_folder add attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r =
            FireAndWait(net, [&] { api.SendComment(QStringLiteral("123"), QStringLiteral("hi")); });
        Check(QStringLiteral("POST /comment attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    {
        const AttemptResult r = FireAndWait(net, [&] { api.BuyAlbum(QStringLiteral("123")); });
        Check(QStringLiteral("POST /coin_buy_comics attempts == 1 (no retry)"),
              r.finished && r.attempts == 1,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
    // 重命名是幂等的（同一个目标名），保持默认重试 -> 2 次。
    {
        const AttemptResult r = FireAndWait(
            net, [&] { api.FavoriteFolderRename(QStringLiteral("1"), QStringLiteral("n")); });
        Check(QStringLiteral("POST /favorite_folder edit attempts == 2 (idempotent)"),
              r.finished && r.attempts == 2,
              QStringLiteral("attempts=%1").arg(r.attempts));
    }
}

// --------------------------------------------------------------- 真网（--live）

bool WaitFor(int ms, const std::function<bool()> &done)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms)
        Pump(30);
    return done();
}

int RunLive()
{
    NetClient net;
    JmApi api(&net);
    api.SetDomains(JmApi::DefaultDomains());
    api.SetImageDomains(JmApi::DefaultImageDomains());

    // 1) /setting：tokenparam 已用 2.1.15；服务端返回的 jm3_version 覆盖 appVersion。
    bool settingDone = false;
    bool settingOk = false;
    QString settingVer;
    QString settingErr;
    QMetaObject::Connection cs = QObject::connect(
        &api, &JmApi::SettingReady,
        [&](bool ok, const QString &ver, const QString &err) {
            settingDone = true;
            settingOk = ok;
            settingVer = ver;
            settingErr = err;
        });
    api.FetchSetting();
    WaitFor(30000, [&] { return settingDone; });
    QObject::disconnect(cs);
    Check(QStringLiteral("live /setting ok"), settingDone && settingOk,
          QStringLiteral("done=%1 err=%2").arg(settingDone).arg(settingErr));
    Check(QStringLiteral("live jm3_version non-empty"), !settingVer.trimmed().isEmpty(),
          settingVer);
    std::printf("       appVersion=%s\n", qPrintable(api.AppVersion()));
    Check(QStringLiteral("live appVersion not downgraded"),
          api.AppVersion().startsWith(QStringLiteral("2.1")), api.AppVersion());

    // 2) JM 前缀 + 单章节本子：FetchAlbum("JM1471982") 必须归一化后拿到 1471982。
    bool albumDone = false;
    bool albumOk = false;
    JmAlbum album;
    QString albumErr;
    QMetaObject::Connection ca = QObject::connect(
        &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
            albumDone = true;
            albumOk = ok;
            album = a;
            albumErr = err;
        });
    api.FetchAlbum(QStringLiteral("JM1471982"));
    WaitFor(30000, [&] { return albumDone; });
    QObject::disconnect(ca);
    Check(QStringLiteral("live /album JM1471982 ok"), albumDone && albumOk, albumErr);
    Check(QStringLiteral("live album id normalized"), album.id == QStringLiteral("1471982"),
          album.id);
    Check(QStringLiteral("live album has chapters"), !album.chapters.isEmpty(),
          QString::number(album.chapters.size()));
    std::printf("       album='%s' liked=%d series_id=%s chapters=%d\n", qPrintable(album.name),
                int(album.liked), qPrintable(album.seriesId), int(album.chapters.size()));

    // 3) 章节页图 + scramble：真网跑通空图片列表的换域名重试路径（正常情况首发即成功）。
    bool chapterDone = false;
    bool chapterOk = false;
    JmChapterDetail chapter;
    QString chapterErr;
    QMetaObject::Connection cc = QObject::connect(
        &api, &JmApi::ChapterReady,
        [&](bool ok, const JmChapterDetail &c, const QString &err) {
            chapterDone = true;
            chapterOk = ok;
            chapter = c;
            chapterErr = err;
        });
    api.FetchChapter(QStringLiteral("313833"));
    WaitFor(30000, [&] { return chapterDone; });
    QObject::disconnect(cc);
    Check(QStringLiteral("live /chapter ok"), chapterDone && chapterOk, chapterErr);
    Check(QStringLiteral("live chapter images > 0"), !chapter.images.isEmpty(),
          QString::number(chapter.images.size()));
    Check(QStringLiteral("live chapter scramble id"), !chapter.scrambleId.isEmpty(),
          chapter.scrambleId);
    std::printf("       chapter=%s pages=%d scramble=%s\n", qPrintable(chapter.name),
                int(chapter.images.size()), qPrintable(chapter.scrambleId));

    // 4) allow_redirect：313833 是上面那一章的 ID。若 /album 把它识别为章节，
    //    series_id 就是父本子，FetchAlbum 应已自动重定向（album.id != 313833）。
    bool redirDone = false;
    bool redirOk = false;
    JmAlbum redir;
    QString redirErr;
    QMetaObject::Connection cr = QObject::connect(
        &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
            redirDone = true;
            redirOk = ok;
            redir = a;
            redirErr = err;
        });
    api.FetchAlbum(QStringLiteral("313833"));
    WaitFor(30000, [&] { return redirDone; });
    QObject::disconnect(cr);
    Check(QStringLiteral("live /album 313833 ok"), redirDone && redirOk, redirErr);
    std::printf("       redir probe: requested=313833 id=%s series_id=%s chapters=%d\n",
                qPrintable(redir.id), qPrintable(redir.seriesId), int(redir.chapters.size()));
    Check(QStringLiteral("live redirect resolved (id==series_id or series_id==0)"),
          redir.seriesId.trimmed().isEmpty() || redir.seriesId == QLatin1String("0")
              || redir.id == redir.seriesId,
          QStringLiteral("id=%1 series=%2").arg(redir.id, redir.seriesId));

    // 5) 真正拿一个章节 ID 验证 allow_redirect：album 313833 的 series 里的
    //    第一个与父本子不同的 id，用 /album 请求它，应被重定向回 313833。
    QString chapterId;
    for (const JmChapter &c : redir.chapters) {
        if (!c.id.isEmpty() && c.id != redir.id) {
            chapterId = c.id;
            break;
        }
    }
    if (chapterId.isEmpty()) {
        Check(QStringLiteral("live redirect probe has a chapter id"), false,
              QStringLiteral("album %1 series is empty").arg(redir.id));
    } else {
        bool rdDone = false;
        bool rdOk = false;
        JmAlbum rd;
        QString rdErr;
        QMetaObject::Connection crd = QObject::connect(
            &api, &JmApi::AlbumReady, [&](bool ok, const JmAlbum &a, const QString &err) {
                rdDone = true;
                rdOk = ok;
                rd = a;
                rdErr = err;
            });
        api.FetchAlbum(chapterId);
        WaitFor(30000, [&] { return rdDone; });
        QObject::disconnect(crd);
        std::printf("       redirect: chapter %s -> album id=%s series_id=%s\n",
                    qPrintable(chapterId), qPrintable(rd.id), qPrintable(rd.seriesId));
        Check(QStringLiteral("live chapter id redirects to parent album"),
              rdDone && rdOk && rd.id == redir.id && rd.seriesId == redir.id,
              QStringLiteral("err=%1 got id=%2 series=%3 want id=%4")
                  .arg(rdErr, rd.id, rd.seriesId, redir.id));
    }
    return 0;
}

}  // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const bool live = app.arguments().contains(QStringLiteral("--live"));

    std::printf("== API parity (offline) ==\n");
    RunVersionConstants();
    RunNormalizeId();
    RunStripBom();
    RunImageHeaders();
    RunSignKeywords();
    RunAlbumFields();
    RunRetryBudget();

    if (live) {
        std::printf("\n== API parity (live) ==\n");
        RunLive();
    }

    std::printf("\n%s\n", g_fail == 0 ? "ALL PASS" : "FAILED");
    std::printf("PASS %d / FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
