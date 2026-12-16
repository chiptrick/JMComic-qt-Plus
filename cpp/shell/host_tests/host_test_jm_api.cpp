// C3 端到端（真网）：宿主端直接打禁漫移动端接口，验证
//   token/tokenparam 生成 -> HTTPS -> 响应 envelope -> AES 解密 -> JSON 字段解析
// 全链路。失败即说明"网络收编"还没通，不依赖模拟器/真机。
//
// 用法：
//   host_test_jm_api --parse-login      # 离线：/login 明文字段映射（不联网）
//   host_test_jm_api --parse-album      # 离线：/album、/chapter 明文 -> 界面模型（不联网）
//   host_test_jm_api --parse-favorites  # 离线：/favorite 的 folder_list 解析（不联网）
//   host_test_jm_api --parse-items      # 离线：/watch_list 等 {list,total} 作品列表解析（不联网）
//   host_test_jm_api --parse-comments   # 离线：/forum 的 {list,total} 评论解析（不联网）
//   host_test_jm_api --parse-all        # 离线：依次跑上面 5 组解析（不联网，runner 的单入口）
//   host_test_jm_api --live [keyword]   # 真网：做一次真实搜索（必须显式 --live；默认 keyword=test）
//
// 无参数 / 未知参数：打印用法并直接非 0 退出，绝不发任何真网请求。
// 退出码：0 = 通过；1 = 断言失败 / 隔离自检失败；2 = 用法错误（不触网）。
// 离线模式每组都输出 `[offline]` 标记与 `PASS n / FAIL m / SKIP 0` 汇总，供 run_host_tests.sh 断言。
// 配置隔离（C-05）：启动最开始就开 Qt test mode，并把 JM_UI_CONFIG / JM_DATA_DIR 指到
// QDir::tempPath() 下的唯一临时目录；断言不读写默认位置的 ui.ini / session.ini。
#include "jm_api.h"
#include "net_client.h"
#include "app_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>

namespace {

int g_pass = 0;
int g_fail = 0;

// 返回 0=通过 / 1=失败，调用方直接累加即可；同时累计全局 PASS / FAIL 计数。
int CheckInt(const char *what, int got, int want)
{
    const bool ok = got == want;
    std::printf("%s %s: got=%d want=%d\n", ok ? "[ok]  " : "[FAIL]", what, got, want);
    if (ok) {
        ++g_pass;
        return 0;
    }
    ++g_fail;
    return 1;
}

int CheckStr(const char *what, const QString &got, const QString &want)
{
    const bool ok = got == want;
    std::printf("%s %s: got=[%s] want=[%s]\n", ok ? "[ok]  " : "[FAIL]", what,
                qPrintable(got), qPrintable(want));
    if (ok) {
        ++g_pass;
        return 0;
    }
    ++g_fail;
    return 1;
}

int CheckBool(const char *what, bool got, bool want)
{
    const bool ok = got == want;
    std::printf("%s %s: got=%s want=%s\n", ok ? "[ok]  " : "[FAIL]", what,
                got ? "true" : "false", want ? "true" : "false");
    if (ok) {
        ++g_pass;
        return 0;
    }
    ++g_fail;
    return 1;
}

// 纯布尔断言（不带 got/want 数值），同样累计 PASS / FAIL。
int CheckThat(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (ok) {
        ++g_pass;
        return 0;
    }
    ++g_fail;
    return 1;
}

// 登录响应（解密后的 data 段）→ JmUserInfo 的字段映射。
// 之前 C++ 只从里面取 username/uid，把 coin/level/album_favorites 丢掉，
// 界面就只能硬编码 0——这组断言就是钉住"一个字段都不能丢"。
int RunParseLoginTest()
{
    int fails = 0;
    {
        const QByteArray full = R"({"uid":18240,"username":"misaka18240",
            "level_name":"Lv.3","level":3,"coin":120,"album_favorites":7,
            "album_favorites_max":500,"exp":30,"nextLevelExp":100,"s":"avs-token"})";
        const JmUserInfo u = JmApi::ParseLoginPayload(full);
        std::printf("payload#1 name=%s title=%s\n", qPrintable(u.name),
                    qPrintable(u.levelName));
        fails += CheckInt("uid", int(u.uid), 18240);
        fails += CheckInt("level", u.level, 3);
        fails += CheckInt("coin", u.coins, 120);
        fails += CheckInt("album_favorites", u.favorites, 7);
        fails += CheckInt("album_favorites_max", u.favoritesMax, 500);
        fails += CheckInt("exp", u.exp, 30);
        fails += CheckInt("nextLevelExp", u.nextExp, 100);
        fails += CheckInt("hasProfile", int(u.hasProfile), 1);
        const bool nameOk = u.name == QStringLiteral("misaka18240")
                            && u.levelName == QStringLiteral("Lv.3");
        fails += CheckThat(nameOk, "name/level_name");
    }
    {
        // 不同账号类型的数字是字符串：不能解成 0
        const QByteArray str = R"({"uid":"777","username":"strUser","level":"2",
            "coin":"45","album_favorites":"9","album_favorites_max":"300",
            "exp":"1","nextLevelExp":"80"})";
        const JmUserInfo u = JmApi::ParseLoginPayload(str);
        fails += CheckInt("str uid", int(u.uid), 777);
        fails += CheckInt("str level", u.level, 2);
        fails += CheckInt("str coin", u.coins, 45);
        fails += CheckInt("str fav", u.favorites, 9);
        fails += CheckInt("str favMax", u.favoritesMax, 300);
    }
    {
        // 只有会话票据：hasProfile=false，UI 必须保留缓存值而不是写 0
        const JmUserInfo u = JmApi::ParseLoginPayload(R"({"s":"only-token"})");
        fails += CheckInt("minimal hasProfile", int(u.hasProfile), 0);
    }
    return fails == 0 ? 0 : 1;
}

// 详情/章节的离线解析断言：钉住"单章节作品兜底"与"页图按真实文件名拼"。
// 这两个点都出过线上可见的问题：
//   * /album 的 series 为空（整本一张 photo）时不能返回 0 章，否则详情页只剩"暂无章节"；
//   * /chapter 的 images 编号有洞（00027 缺号、末项 00028）时不能按序号生成 URL。
int RunParseAlbumTest()
{
    int fails = 0;
    {
        // 实测 1471982：series=[]、total_photos=13、series_id="0"
        const QByteArray single = R"({"id":"1471982","name":"摸鱼图","author":["kuzlin"],
            "description":"d","tags":["a","b"],"series":[],"images":["00001.webp"],
            "total_photos":13,"series_id":"0"})";
        const JmAlbum a = JmApi::ParseAlbumPayload(single, QStringLiteral("1471982"), QStringLiteral("cdn.example"));
        std::printf("single: id=%s chapters=%d first=%s photos=%d\n", qPrintable(a.id),
                    int(a.chapters.size()),
                    a.chapters.isEmpty() ? "-" : qPrintable(a.chapters.first().id), a.totalPhotos);
        fails += CheckInt("single chapters", int(a.chapters.size()), 1);
        fails += CheckInt("single totalPhotos", a.totalPhotos, 13);
        const bool idOk = !a.chapters.isEmpty()
                          && a.chapters.first().id == QStringLiteral("1471982")
                          && a.chapters.first().name.isEmpty();
        fails += CheckThat(idOk, "single chapter id == album id");
    }
    {
        // 多章节：series 原样映射，顺序与 sort 都不改写
        const QByteArray multi = R"({"id":"313833","name":"n","author":"x",
            "series":[{"id":"313833","name":"","sort":"1"},
                      {"id":"900001","name":"2","sort":"2"}],
            "total_photos":0})";
        const JmAlbum a = JmApi::ParseAlbumPayload(multi, QStringLiteral("313833"), QStringLiteral("cdn.example"));
        fails += CheckInt("multi chapters", int(a.chapters.size()), 2);
        const bool orderOk = a.chapters.size() == 2
                             && a.chapters.at(0).id == QStringLiteral("313833")
                             && a.chapters.at(1).id == QStringLiteral("900001")
                             && a.chapters.at(1).name == QStringLiteral("2");
        fails += CheckThat(orderOk, "multi chapters order/id");
    }
    {
        // 响应缺 id：用请求参数回填，保证详情页的"切作品"判定与单章兜底仍然成立
        const JmAlbum a = JmApi::ParseAlbumPayload(R"({"name":"n","series":[]})",
                                                  QStringLiteral("555"), QStringLiteral("cdn.example"));
        const bool ok = a.id == QStringLiteral("555") && a.chapters.size() == 1
                        && a.chapters.first().id == QStringLiteral("555");
        fails += CheckThat(ok, "album id fallback");
    }
    {
        // 页图：编号有洞时按真实文件名拼，不做 00001..N 的假设
        const QByteArray chap = R"({"id":"313833","name":"n",
            "series":[{"id":"313833","name":"","sort":"1"}],
            "images":["00001.webp","00026.webp","00028.webp"]})";
        const JmChapterDetail c = JmApi::ParseChapterPayload(
            chap, QStringLiteral("313833"), QStringLiteral("cdn.example"));
        std::printf("chapter: pages=%d last=%s\n", int(c.images.size()),
                    c.images.isEmpty() ? "-" : qPrintable(c.images.last()));
        fails += CheckInt("chapter pages", int(c.images.size()), 3);
        const bool urlOk = c.images.size() == 3
                           && c.images.at(0).endsWith(QStringLiteral("/media/photos/313833/00001.webp"))
                           && c.images.at(2).endsWith(QStringLiteral("/media/photos/313833/00028.webp"));
        fails += CheckThat(urlOk, "chapter urls use real filenames");
        fails += CheckInt("chapter siblings", int(c.siblings.size()), 1);
    }
    {
        // 新版 images 是对象数组：取 image 字段，并剥掉可能的路径前缀
        const JmChapterDetail c = JmApi::ParseChapterPayload(
            R"({"id":"7","images":[{"page":1,"image":"/media/photos/7/00001.jpg"}],
                "series":[]})",
            QStringLiteral("7"), QStringLiteral("cdn.example"));
        const bool ok = c.images.size() == 1
                        && c.images.first().endsWith(QStringLiteral("/media/photos/7/00001.jpg"));
        fails += CheckThat(ok, "chapter object images");
    }
    {
        // 缺 id 的章节响应：用请求参数回填，PageLoader 的迟到判定才有依据
        const JmChapterDetail c = JmApi::ParseChapterPayload(
            R"({"images":[],"series":[]})", QStringLiteral("42"), QStringLiteral("cdn.example"));
        const bool ok = c.id == QStringLiteral("42") && c.images.isEmpty();
        fails += CheckThat(ok, "chapter id fallback");
    }
    return fails == 0 ? 0 : 1;
}

// 收藏夹：/favorite 解密明文里的 folder_list（Python ToolUtil.ParseFavoritesReq2）。
// 真实形状：{"folder_list":[{"FID":"0","name":"全部"},...]}，FID/name 用 JStr，
// 数字型 FID 也会转成字符串；FID 缺失/为空的行无法用于移动/删除，实现会丢弃。
int RunParseFavoritesTest()
{
    int fails = 0;
    {
        const QByteArray full = R"({"folder_list":[
            {"FID":"101","name":"default-folder"},
            {"FID":102,"name":"numeric-fid"},
            {"FID":"103"},
            {"name":"missing-fid-dropped"},
            {"FID":"","name":"empty-fid-dropped"}]})";
        const QVector<JmFavoriteFolder> f = JmApi::ParseFavoriteFoldersPayload(full);
        std::printf("favorites#1 count=%d\n", int(f.size()));
        fails += CheckInt("favorites count", int(f.size()), 3);
        if (f.size() == 3) {
            fails += CheckStr("folder[0].id", f[0].id, QStringLiteral("101"));
            fails += CheckStr("folder[0].name", f[0].name, QStringLiteral("default-folder"));
            fails += CheckStr("folder[1].id (numeric FID)", f[1].id, QStringLiteral("102"));
            fails += CheckStr("folder[2].name (missing -> empty)", f[2].name, QString());
        }
    }
    {
        // 空列表：合法响应，解析出 0 条
        const QVector<JmFavoriteFolder> f =
            JmApi::ParseFavoriteFoldersPayload(R"({"folder_list":[]})");
        fails += CheckInt("empty folder_list", int(f.size()), 0);
    }
    {
        // 非法 JSON / 非对象：离线解析只能返回空
        fails += CheckInt("invalid json", int(JmApi::ParseFavoriteFoldersPayload("{not json").size()), 0);
        fails += CheckInt("non-object json", int(JmApi::ParseFavoriteFoldersPayload("[1,2]").size()), 0);
    }
    return fails == 0 ? 0 : 1;
}

// 作品列表：/watch_list、/my_comment、/serialization 共用的 {list,total}。
// item 字段：id/name/author/image/category.title；total 是跨页总数，不能被页内条数覆盖。
int RunParseItemsTest()
{
    int fails = 0;
    {
        const QByteArray full = R"({"list":[
            {"id":441923,"name":"Album A","author":["Author A","Author B"],"image":"",
             "category":{"title":"doujin"}},
            {"id":"441924","name":"Album B","author":"Author C","image":"custom/cover.jpg",
             "category":{"title":"original"}}],
            "total":249})";
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items = JmApi::ParseItemListPayload(full, &total, &ok);
        std::printf("items#1 ok=%d count=%d total=%d\n", int(ok), int(items.size()), total);
        fails += CheckBool("items ok", ok, true);
        fails += CheckInt("items count", int(items.size()), 2);
        fails += CheckInt("items total (pagination)", total, 249);
        if (items.size() == 2) {
            fails += CheckStr("item[0].id (numeric)", items[0].id, QStringLiteral("441923"));
            fails += CheckStr("item[0].author (array)", items[0].author,
                              QStringLiteral("Author A, Author B"));
            fails += CheckStr("item[0].cover fallback", items[0].cover,
                              QStringLiteral("media/albums/441923_3x4.jpg"));
            fails += CheckStr("item[0].category", items[0].category, QStringLiteral("doujin"));
            fails += CheckStr("item[1].author (string)", items[1].author, QStringLiteral("Author C"));
            fails += CheckStr("item[1].cover kept", items[1].cover, QStringLiteral("custom/cover.jpg"));
        }
    }
    {
        // 缺 total：回填为当前页条数，避免分页 UI 拿到 0
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseItemListPayload(R"({"list":[{"id":"9"}]})", &total, &ok);
        std::printf("items#2 ok=%d count=%d total=%d\n", int(ok), int(items.size()), total);
        fails += CheckBool("missing total ok", ok, true);
        fails += CheckInt("missing total backfill", total, 1);
        if (!items.isEmpty()) {
            fails += CheckStr("item[0].name (missing -> empty)", items[0].name, QString());
            fails += CheckStr("item[0].cover fallback for id 9", items[0].cover,
                              QStringLiteral("media/albums/9_3x4.jpg"));
        }
    }
    {
        // 空列表：ok=true、0 条、total=0（不是"未登录"）
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseItemListPayload(R"({"list":[],"total":0})", &total, &ok);
        fails += CheckBool("empty list ok", ok, true);
        fails += CheckInt("empty list count", int(items.size()), 0);
        fails += CheckInt("empty list total", total, 0);
    }
    {
        // 非法 JSON / 非对象 / 401 响应：必须 ok=false，不能当空记录
        int total = -1;
        bool ok = true;
        JmApi::ParseItemListPayload("{not json", &total, &ok);
        fails += CheckBool("invalid json ok", ok, false);
        ok = true;
        JmApi::ParseItemListPayload("[1,2]", &total, &ok);
        fails += CheckBool("non-object json ok", ok, false);
        ok = true;
        const QVector<JmComicItem> items = JmApi::ParseItemListPayload(
            R"({"code":401,"errorMsg":"請先登入會員"})", &total, &ok);
        fails += CheckBool("401 payload ok", ok, false);
        fails += CheckInt("401 payload count", int(items.size()), 0);
    }
    return fails == 0 ? 0 : 1;
}

// 评论：/forum 的 {list,total}，字段与 Python ParseBookComment 对齐。
// 数字字段（CID/UID/likes/addtime/level）可能以字符串下发，两种都要吃；
// replys 子评论与父评论同源，只是不带作品信息。
int RunParseCommentsTest()
{
    int fails = 0;
    {
        const QByteArray full = R"({"list":[
            {"CID":123456,"UID":"777","username":"userA",
             "expinfo":{"level_name":"Lv.5","level":5},
             "content":"great","likes":12,"addtime":"1700000000",
             "AID":"441923","name":"Album A",
             "replys":[{"CID":"123457","UID":778,"username":"userB",
                        "expinfo":{"level_name":"Lv.1","level":"1"},
                        "content":"+1","likes":"2","addtime":1700000100}]},
            {"CID":"123458","content":"missing-fields"}],
            "total":66})";
        int total = -1;
        bool ok = false;
        const QVector<JmComment> items = JmApi::ParseCommentListPayload(full, &total, &ok);
        std::printf("comments#1 ok=%d count=%d total=%d replies=%d\n", int(ok),
                    int(items.size()), total, items.isEmpty() ? -1 : int(items[0].replies.size()));
        fails += CheckBool("comments ok", ok, true);
        fails += CheckInt("comments count", int(items.size()), 2);
        fails += CheckInt("comments total (pagination)", total, 66);
        if (items.size() == 2) {
            fails += CheckStr("comment[0].id (numeric CID)", items[0].id, QStringLiteral("123456"));
            fails += CheckInt("comment[0].uid (string UID)", int(items[0].uid), 777);
            fails += CheckStr("comment[0].user", items[0].user, QStringLiteral("userA"));
            fails += CheckStr("comment[0].levelName", items[0].levelName, QStringLiteral("Lv.5"));
            fails += CheckInt("comment[0].level", items[0].level, 5);
            fails += CheckStr("comment[0].content", items[0].content, QStringLiteral("great"));
            fails += CheckInt("comment[0].likes", items[0].likes, 12);
            fails += CheckStr("comment[0].addtime (string)", QString::number(items[0].addTime),
                              QStringLiteral("1700000000"));
            fails += CheckStr("comment[0].albumId", items[0].albumId, QStringLiteral("441923"));
            fails += CheckStr("comment[0].albumName", items[0].albumName, QStringLiteral("Album A"));
            fails += CheckInt("comment[0].replies", int(items[0].replies.size()), 1);
            if (items[0].replies.size() == 1) {
                const JmCommentReply &r = items[0].replies[0];
                fails += CheckStr("reply.id", r.id, QStringLiteral("123457"));
                fails += CheckInt("reply.uid", int(r.uid), 778);
                fails += CheckStr("reply.user", r.user, QStringLiteral("userB"));
                fails += CheckStr("reply.levelName", r.levelName, QStringLiteral("Lv.1"));
                fails += CheckInt("reply.level (string)", r.level, 1);
                fails += CheckStr("reply.content", r.content, QStringLiteral("+1"));
                fails += CheckInt("reply.likes (string)", r.likes, 2);
                fails += CheckStr("reply.addtime", QString::number(r.addTime),
                                  QStringLiteral("1700000100"));
            }
            fails += CheckInt("comment[1].uid (missing -> 0)", int(items[1].uid), 0);
            fails += CheckStr("comment[1].user (missing -> empty)", items[1].user, QString());
            fails += CheckStr("comment[1].levelName (missing -> empty)", items[1].levelName, QString());
            fails += CheckStr("comment[1].albumId (missing -> empty)", items[1].albumId, QString());
            fails += CheckInt("comment[1].replies (missing -> 0)", int(items[1].replies.size()), 0);
            fails += CheckStr("comment[1].content", items[1].content, QStringLiteral("missing-fields"));
        }
    }
    {
        // 空列表：ok=true、0 条、total=0
        int total = -1;
        bool ok = false;
        const QVector<JmComment> items =
            JmApi::ParseCommentListPayload(R"({"list":[],"total":0})", &total, &ok);
        fails += CheckBool("empty comments ok", ok, true);
        fails += CheckInt("empty comments count", int(items.size()), 0);
        fails += CheckInt("empty comments total", total, 0);
    }
    {
        // 非法 JSON / 非对象 / 401 响应：必须 ok=false
        int total = -1;
        bool ok = true;
        JmApi::ParseCommentListPayload("{not json", &total, &ok);
        fails += CheckBool("invalid json ok", ok, false);
        ok = true;
        JmApi::ParseCommentListPayload("[1,2]", &total, &ok);
        fails += CheckBool("non-object json ok", ok, false);
        ok = true;
        const QVector<JmComment> items = JmApi::ParseCommentListPayload(
            R"({"code":401,"errorMsg":"請先登入會員"})", &total, &ok);
        fails += CheckBool("401 payload ok", ok, false);
        fails += CheckInt("401 payload count", int(items.size()), 0);
    }
    return fails == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- 离线/真网调度

struct OfflineGroup {
    const char *flag;
    const char *title;
    int (*run)();
};

// 离线解析 5 组共用一张表：--parse-* 单跑与 --parse-all 单入口不会各列一份而漂移。
const OfflineGroup kOfflineGroups[] = {
    {"--parse-login", "/login 明文字段映射", RunParseLoginTest},
    {"--parse-album", "/album、/chapter 明文 -> 界面模型", RunParseAlbumTest},
    {"--parse-favorites", "/favorite 的 folder_list 解析", RunParseFavoritesTest},
    {"--parse-items", "/watch_list 等 {list,total} 作品列表解析", RunParseItemsTest},
    {"--parse-comments", "/forum 的 {list,total} 评论解析", RunParseCommentsTest},
};

// 跑一组离线解析：打印 `[offline]` 标记与该组 `PASS n / FAIL m / SKIP 0` 汇总，
// 返回该组失败数（0 = 全过）。
int RunOfflineGroup(const OfflineGroup &g)
{
    std::printf("\n== [offline] %s：%s（不联网）==\n", g.flag, g.title);
    const int passBefore = g_pass;
    const int failBefore = g_fail;
    g.run();
    const int pass = g_pass - passBefore;
    const int fail = g_fail - failBefore;
    std::printf("\n[offline] %s\n", g.flag);
    std::printf("PASS %d / FAIL %d / SKIP 0\n", pass, fail);
    return fail;
}

int RunAllOffline()
{
    std::printf("== [offline] --parse-all：依次运行 %d 组离线解析（不联网）==\n",
                int(sizeof(kOfflineGroups) / sizeof(kOfflineGroups[0])));
    int totalFail = 0;
    for (const OfflineGroup &g : kOfflineGroups)
        totalFail += RunOfflineGroup(g);
    std::printf("\n== [offline] --parse-all 汇总 ==\n");
    std::printf("PASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
    return totalFail == 0 ? 0 : 1;
}

void PrintUsage()
{
    std::printf(
        "用法：host_test_jm_api <mode>\n"
        "  --parse-login              离线：/login 明文字段映射（不联网）\n"
        "  --parse-album              离线：/album、/chapter 明文 -> 界面模型（不联网）\n"
        "  --parse-favorites          离线：/favorite 的 folder_list 解析（不联网）\n"
        "  --parse-items              离线：/watch_list 等 {list,total} 作品列表解析（不联网）\n"
        "  --parse-comments           离线：/forum 的 {list,total} 评论解析（不联网）\n"
        "  --parse-all                离线：依次跑上面 5 组解析（不联网）\n"
        "  --live [keyword]           真网：做一次真实搜索（必须显式 --live；默认 keyword=test）\n"
        "\n无参数 / 未知参数不会发任何网络请求，直接以非 0 退出。\n"
        "退出码：0=通过 1=断言失败 2=用法错误。\n");
}

// 真网搜索：只有显式 `--live` 才会进入这里（避免误触真实站点请求）。
int RunLive(QCoreApplication &app, const QString &keyword)
{
    std::printf("[live] keyword=%s（真实网络请求）\n", qPrintable(keyword));
    NetClient net;
    JmApi api(&net);
    QObject::connect(&api, &JmApi::Log, [](const QString &line) {
        std::printf("[api] %s\n", qPrintable(line));
    });

    int pass = 0;
    int fail = 0;
    bool finished = false;
    QObject::connect(&api, &JmApi::SearchReady,
                     [&](bool ok, const QVector<JmComicItem> &items, int total, int page,
                         const QString &error) {
                         finished = true;
                         if (!ok) {
                             std::printf("[FAIL] search: %s\n", qPrintable(error));
                             ++fail;
                             app.quit();
                             return;
                         }
                         std::printf("[ok]   search '%s' page=%d hits=%d total=%d\n",
                                     qPrintable(keyword), page, int(items.size()), total);
                         for (int i = 0; i < items.size() && i < 3; ++i) {
                             std::printf("       #%s %s | %s | %s\n", qPrintable(items[i].id),
                                         qPrintable(items[i].name.left(48)),
                                         qPrintable(items[i].author.left(24)),
                                         qPrintable(items[i].category));
                         }
                         if (items.isEmpty()) {
                             std::printf("[FAIL] search 返回 0 条结果\n");
                             ++fail;
                         } else {
                             ++pass;
                         }
                         app.quit();
                     });

    QTimer::singleShot(0, &api, [&] { api.FetchSetting(); api.Search(keyword, 1); });
    QTimer::singleShot(60000, &app, [&] {
        if (!finished) {
            std::printf("[FAIL] timeout waiting for search\n");
            ++fail;
        }
        app.quit();
    });

    app.exec();
    if (!finished && fail == 0) {
        std::printf("[FAIL] 事件循环在拿到搜索结论前结束\n");
        ++fail;
    }
    std::printf("\n%s\n", fail == 0 ? "ALL PASS" : "FAILED");
    std::printf("PASS %d / FAIL %d / SKIP 0\n", pass, fail);
    return fail == 0 ? 0 : 1;
}

// ---------------------------------------------------------------- C-05 配置隔离

// 未被 JM_UI_CONFIG / JM_DATA_DIR 覆盖时，AppPaths / SessionStore / ProxyConfig 会
// 落到 Qt 的默认配置/数据位置。开跑前记快照，结束时断言这些 ui.ini / session.ini
// 没有被读写（隔离生效时它们必须保持原样）。
QStringList DefaultConfigGuards()
{
    const QString cfg = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QStringList list{
        QDir(cfg).filePath(QStringLiteral("ui.ini")),
        QDir(cfg).filePath(QStringLiteral("session.ini")),
        QDir(data).filePath(QStringLiteral("ui.ini")),
        QDir(data).filePath(QStringLiteral("session.ini")),
    };
    list.removeDuplicates();
    return list;
}

QStringList GuardSnapshot(const QStringList &paths)
{
    QStringList out;
    for (const QString &p : paths) {
        const QFileInfo fi(p);
        out << QStringLiteral("%1|%2|%3")
                   .arg(fi.exists() ? 1 : 0)
                   .arg(fi.exists() ? fi.size() : -1)
                   .arg(fi.exists() ? fi.lastModified().toMSecsSinceEpoch() : -1);
    }
    return out;
}

}  // namespace

int main(int argc, char **argv)
{
    // C-05：配置隔离在启动最开始生效（任何 AppPaths / QSettings / 网络对象之前）。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("host_test_jm_api"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    // 默认位置的 ui.ini / session.ini 快照：结束时断言未被读写。
    const QStringList guards = DefaultConfigGuards();
    const QStringList guardBefore = GuardSnapshot(guards);

    // 唯一临时目录（QDir::tempPath 下）：JM_UI_CONFIG / JM_DATA_DIR 全部指进去。
    QTemporaryDir iso(QDir(QDir::tempPath()).filePath(QStringLiteral("jm-jm-api-test-XXXXXX")));
    if (!iso.isValid()) {
        std::printf("[FAIL] 无法创建隔离临时目录（%s）\n", qPrintable(QDir::tempPath()));
        return 3;   // ENV：环境不足
    }
    const QString isoCfg = QDir(iso.path()).filePath(QStringLiteral("cfg"));
    const QString isoData = QDir(iso.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(isoCfg);
    QDir().mkpath(isoData);
    qputenv("JM_UI_CONFIG", isoCfg.toUtf8());
    qputenv("JM_DATA_DIR", isoData.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");

    // 隔离自检（不计入离线解析的 PASS/FAIL 计数；失败直接按 FAIL 退出）。
    int isoFails = 0;
    auto isoCheck = [&isoFails](bool ok, const QString &what) {
        std::printf("%s iso: %s\n", ok ? "[ok]  " : "[FAIL]", qPrintable(what));
        if (!ok)
            ++isoFails;
    };
    isoCheck(QStandardPaths::isTestModeEnabled(), QStringLiteral("Qt test mode 已开启"));
    isoCheck(QDir(AppPaths::ConfigDir()).absolutePath() == QDir(isoCfg).absolutePath(),
             QStringLiteral("AppPaths::ConfigDir() 落在隔离目录"));
    isoCheck(QDir(AppPaths::DataDir()).absolutePath() == QDir(isoData).absolutePath(),
             QStringLiteral("AppPaths::DataDir() 落在隔离目录"));
    isoCheck(QDir(QFileInfo(AppPaths::ConfigFile(QStringLiteral("ui.ini"))).absolutePath())
                     .absolutePath()
                 == QDir(isoCfg).absolutePath(),
             QStringLiteral("ui.ini 落在隔离目录"));
    isoCheck(QDir(QFileInfo(AppPaths::ConfigFile(QStringLiteral("session.ini"))).absolutePath())
                     .absolutePath()
                 == QDir(isoCfg).absolutePath(),
             QStringLiteral("session.ini 落在隔离目录"));
    std::printf("[iso] configDir=%s\ndataDir=%s\n", qPrintable(AppPaths::ConfigDir()),
                qPrintable(AppPaths::DataDir()));
    if (isoFails > 0) {
        std::printf("\n[FAIL] 配置隔离自检失败（%d 项）\n", isoFails);
        return 1;
    }

    if (argc <= 1) {
        std::printf("[FAIL] 缺少参数（不会发真网请求）\n\n");
        PrintUsage();
        return 2;
    }

    const QString mode = QString::fromLocal8Bit(argv[1]);
    int rc = 1;
    if (mode == QLatin1String("--live")) {
        if (argc > 3) {
            PrintUsage();
            return 2;
        }
        const QString keyword = argc == 3 ? QString::fromLocal8Bit(argv[2])
                                          : QStringLiteral("test");
        rc = RunLive(app, keyword);
    } else if (argc > 2) {
        // 离线模式不接受多余参数：避免把关键字误当模式，也不允许隐式触网。
        PrintUsage();
        return 2;
    } else if (mode == QLatin1String("--parse-all")) {
        rc = RunAllOffline();
    } else {
        bool found = false;
        for (const OfflineGroup &g : kOfflineGroups) {
            if (mode == QLatin1String(g.flag)) {
                rc = RunOfflineGroup(g) == 0 ? 0 : 1;
                found = true;
                break;
            }
        }
        if (!found) {
            std::printf("[FAIL] 未知参数：%s（不会发真网请求）\n\n", qPrintable(mode));
            PrintUsage();
            return 2;
        }
    }

    // 收尾隔离断言：默认位置的 ui.ini / session.ini 必须与启动前完全一致。
    const QStringList guardAfter = GuardSnapshot(guards);
    int guardChanged = 0;
    for (int i = 0; i < guards.size(); ++i) {
        const bool same = guardAfter.at(i) == guardBefore.at(i);
        std::printf("%s 隔离哨兵未读写：%s\n", same ? "[ok]  " : "[FAIL]",
                    qPrintable(guards.at(i)));
        if (!same)
            ++guardChanged;
    }
    if (guardChanged > 0) {
        std::printf("[FAIL] 隔离断言失败：默认位置的 ui.ini / session.ini 被改动\n");
        rc = 1;
    }
    return rc;
}
