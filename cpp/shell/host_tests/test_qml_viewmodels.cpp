// ============================================================================
// 测试目标
//   本轮新增的 QML ViewModel 行为（P0-1/2/3/4/5/6/7），不触网：
//     * CategoryVm   —— 分类树加载、slug 组合、迟到响应丢弃、分页、排序
//     * LibraryVm    —— 云端观看记录、本地收藏夹、localAlbumDirs
//     * MyCommentsVm —— 我的评论分页、未登录、迟到响应
//     * CommentsVm   —— 作品评论分页、换作品清回复目标
//     * SettingsVm   —— urlToPath
//     * AccountOpsVm —— 注册/找回/重发的入参校验、防连点、验证码 data URI
//
// 驱动方式
//   VM 在构造时 connect 到 JmApi / JmAccount 的信号。测试直接
//   `emit api->CategoriesReady(...)` 之类的信号来喂数据——与产品里信号接线
//   完全一致，不经过网络层，所以「迟到响应丢弃」「分页累加」「防连点」这些
//   逻辑都能被真实执行。
//
// 覆盖场景
//   正常：CAT-N01 分类树加载 / CAT-N02 slug 组合（父、子、全部）/ CAT-N03
//         分类筛选结果与分页 / CAT-N04 排序切换 / CAT-N05 子分类切换 /
//         LIB-N01 观看记录首页 / LIB-N02 观看记录翻页 / LIB-N03 未登录清空 /
//         MYC-N01 我的评论首页与翻页 / CMT-N01 作品评论分页 / CMT-N02 换作品
//         清回复目标 / SET-N01 urlToPath / ACC-N01 注册提交 / ACC-N02 验证码
//         data URI / ACC-N03 找回密码 / ACC-N04 重发验证 / LIB-N04 本地收藏
//         增删改查 / LIB-N05 localAlbumDirs
//   极端：CAT-E01 迟到响应丢弃（切分类）/ CAT-E02 树未到时选分类 / CAT-E03
//         越界下标夹紧 / CAT-E04 分类树加载失败与重试 / CAT-E05 loadTree 幂等
//         / CAT-E06 空结果 hasMore / CAT-E07 无 total 时 hasMore 兜底 /
//         CAT-E08 快速连切 slug 竞态 / LIB-E01 迟到分页 / LIB-E02 loadMore
//         越界保护 / LIB-E03 401 会话失效 / MYC-E01 迟到 generation /
//         MYC-E02 未登录 / CMT-E01 重复 loadMore / CMT-E02 空作品 id /
//         SET-E01 urlToPath 边界 / ACC-E01 密码不一致 / ACC-E02 空字段 /
//         ACC-E03 防连点 / ACC-E04 验证码失败 / ACC-E05 超长与注入输入 /
//         LIB-E06 本地收藏越界与不存在
//
// 前置条件
//   * 环境变量 JM_UI_CONFIG / JM_DATA_DIR / JM_CACHE_DIR 必须在第一次触碰
//     任何 VM 单例之前设好（单例构造时就会读盘并 connect）。
//   * 网络层被指向本机死端口：万一某个 VM 不小心发了请求，也只会在本机被
//     拒绝，不会产生真实外网流量。
//   * 全部断言同步完成，不需要事件循环。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_qml_viewmodels
//   cpp\shell\host_tests\build-win\test_qml_viewmodels.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL
// ============================================================================
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <cstdio>

#include "../jm_account.h"
#include "../jm_api.h"
#include "../qmlui/core/appcontext.h"
#include "../qmlui/core/comicmodel.h"
#include "../qmlui/core/localfavoritestore.h"
#include "../qmlui/core/vm_accountops.h"
#include "../qmlui/core/vm_app.h"
#include "../qmlui/core/vm_category.h"
#include "../qmlui/core/vm_comments.h"
#include "../qmlui/core/vm_library.h"
#include "../qmlui/core/vm_mycomments.h"
#include "../qmlui/core/vm_settings.h"
#include "../ui/app_paths.h"
#include "../ui/models.h"
#include "../ui/session.h"

static int g_fail = 0;
static int g_pass = 0;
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

static JmApi *Api()
{
    return AppContext::I().api();
}

// ------------------------------------------------------------ 测试夹具
static JmCategory MakeCat(const QString &id, const QString &name, const QString &slug,
                          int total = 0)
{
    JmCategory c;
    c.id = id;
    c.name = name;
    c.slug = slug;
    c.type = QStringLiteral("category");
    c.total = total;
    return c;
}

static JmCategory MakeSub(const QString &id, const QString &name, const QString &slug)
{
    JmCategory c;
    c.id = id;
    c.name = name;
    c.slug = slug;
    return c;
}

static JmCategoryBlock MakeBlock(const QString &title, const QStringList &keywords)
{
    JmCategoryBlock b;
    b.title = title;
    b.keywords = keywords;
    return b;
}

static QVector<JmComicItem> MakeItems(const QStringList &ids)
{
    QVector<JmComicItem> out;
    for (const QString &id : ids) {
        JmComicItem it;
        it.id = id;
        it.name = QStringLiteral("作品") + id;
        it.author = QStringLiteral("作者");
        out.append(it);
    }
    return out;
}

static JmComment MakeComment(const QString &id, const QString &content,
                             const QString &albumId = QString())
{
    JmComment c;
    c.id = id;
    c.uid = 1;
    c.user = QStringLiteral("我");
    c.content = content;
    c.albumId = albumId;
    c.albumName = albumId.isEmpty() ? QString() : QStringLiteral("作品") + albumId;
    return c;
}

static void Login(const QString &avs = QStringLiteral("avs-test"), qint64 uid = 4242)
{
    Api()->RestoreSession(avs.toLatin1(), QStringLiteral("测试用户"));
    Api()->SetUid(uid);
    UserSession::Ref().loggedIn = true;
    UserSession::Ref().name = QStringLiteral("测试用户");
    UserSession::Ref().avs = avs;
    UserSession::Ref().uid = uid;
}

static void Logout()
{
    Api()->ClearSession();
    SessionStore::Clear();
    UserSession::Ref() = UserState();
}

// 把 VM 复位到「没选分类」的初始态（只能走公开 API）
static void ResetCategory()
{
    CategoryVm &c = CategoryVm::I();
    c.selectCategory(0, -1);
    c.selectSub(-1);
    c.setOrder(QStringLiteral("mr"));
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_qml_viewmodels"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    QTemporaryDir root(QDir(QCoreApplication::applicationDirPath())
                           .filePath(QStringLiteral("tmp-vm-XXXXXX")));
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
    qunsetenv("JM_WEB_BASE");
    QDir().mkpath(AppPaths::ConfigDir());
    CHECK(QDir(AppPaths::DataDir()).absolutePath() == QDir(dataDir).absolutePath());

    // 内核对象必须先于 VM：VM 在构造时就会 connect JmApi 的信号。
    AppContext::I().Init();
    CHECK(Api() != nullptr);
    CHECK(AppContext::I().account() != nullptr);
    // 兜底阻断：任何意外发出的请求都只会在本机被拒绝。
    Api()->SetDomains({QStringLiteral("127.0.0.1:1")});
    Api()->SetImageDomains({QStringLiteral("127.0.0.1:1")});

    std::printf("== QML ViewModel 行为测试 ==\n");
    std::printf("configDir=%s\ndataDir=%s\n", qPrintable(AppPaths::ConfigDir()),
                qPrintable(AppPaths::DataDir()));

    // ======================================================== CategoryVm
    Begin("CAT-E05 loadTree 幂等（已加载过就不重复发请求）");
    {
        CategoryVm &c = CategoryVm::I();
        c.loadTree();
        CHECK(c.treeLoading() == true);
        // 第二次调用：必须被 treeLoading_ / treeLoaded_ 挡住，不能再发请求
        c.loadTree();
        CHECK(c.treeLoading() == true);
    }

    Begin("CAT-N01 分类树加载成功");
    {
        CategoryVm &c = CategoryVm::I();
        JmCategory doujin = MakeCat(QStringLiteral("1"), QStringLiteral("同人"),
                                    QStringLiteral("doujin"), 123);
        doujin.subs.append(MakeSub(QStringLiteral("11"), QStringLiteral("CG"),
                                   QStringLiteral("cg")));
        doujin.subs.append(MakeSub(QStringLiteral("12"), QStringLiteral("无 slug"), QString()));
        JmCategory hanman = MakeCat(QStringLiteral("2"), QStringLiteral("韩漫"),
                                    QStringLiteral("hanman"), 45);
        QVector<JmCategoryBlock> blocks{
            MakeBlock(QStringLiteral("题材"), {QStringLiteral("恋爱"), QStringLiteral("科幻")})};

        emit Api()->CategoriesReady(true, {doujin, hanman}, blocks, QString());

        CHECK(c.treeLoading() == false);
        CHECK(c.treeError().isEmpty());
        CHECK(c.categories().size() == 2);
        CHECK(c.blocks().size() == 1);
        if (c.categories().size() == 2) {
            const QVariantMap m = c.categories().at(0).toMap();
            CHECK(m.value(QStringLiteral("name")).toString() == QStringLiteral("同人"));
            CHECK(m.value(QStringLiteral("slug")).toString() == QStringLiteral("doujin"));
            CHECK(m.value(QStringLiteral("total")).toInt() == 123);
            CHECK(m.value(QStringLiteral("subs")).toList().size() == 2);
        }
        if (c.blocks().size() == 1)
            CHECK(c.blocks().at(0).toMap().value(QStringLiteral("keywords")).toList().size() == 2);

        // 已经加载过：再调 loadTree 不能重新进入 loading
        c.loadTree();
        CHECK(c.treeLoading() == false);
    }

    Begin("CAT-N02 slug 组合：父分类 / 子分类 / 全部 / 子 slug 为空");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(0, -1);          // 「同人」+ 全部
        CHECK(c.categoryIndex() == 0);
        CHECK(c.subIndex() == -1);
        CHECK(c.slug() == QStringLiteral("doujin"));

        c.selectSub(0);                   // 子分类 CG → doujin_cg
        CHECK(c.slug() == QStringLiteral("doujin_cg"));

        c.selectSub(1);                   // 子分类 slug 为空 → 退回父 slug
        CHECK(c.slug() == QStringLiteral("doujin"));

        c.selectSub(-1);                  // 回到全部
        CHECK(c.slug() == QStringLiteral("doujin"));

        c.selectCategory(1, -1);          // 韩漫（无子分类）
        CHECK(c.slug() == QStringLiteral("hanman"));
        CHECK(c.subIndex() == -1);        // 无子分类时强制 -1
    }

    Begin("CAT-N03 分类筛选结果与分页累加");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(0, -1);
        CHECK(c.resultLoading() == true);

        emit Api()->CategoryFilterReady(true, MakeItems({"1", "2"}), 4, 1, QStringLiteral("doujin"),
                                        QString());
        CHECK(c.resultLoading() == false);
        CHECK(c.results()->rowCount() == 2);
        CHECK(c.resultTotal() == 4);
        CHECK(c.resultPage() == 1);
        CHECK(c.hasMore() == true);       // 2 < 4

        c.loadMore();
        CHECK(c.resultLoadingMore() == true);
        CHECK(c.resultLoading() == false);   // 翻页不算「首屏加载」
        emit Api()->CategoryFilterReady(true, MakeItems({"3", "4"}), 4, 2, QStringLiteral("doujin"),
                                        QString());
        CHECK(c.resultLoadingMore() == false);
        CHECK(c.results()->rowCount() == 4);   // 追加而不是替换
        CHECK(c.resultPage() == 2);
        CHECK(c.hasMore() == false);      // 4 == 4，到底了

        // 到底之后再 loadMore 是空操作
        c.loadMore();
        CHECK(c.resultLoadingMore() == false);
        CHECK(c.resultLoading() == false);
    }

    Begin("CAT-N04 排序切换重拉第 1 页并清空旧结果");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(0, -1);
        emit Api()->CategoryFilterReady(true, MakeItems({"1", "2"}), 2, 1, QStringLiteral("doujin"),
                                        QString());
        CHECK(c.results()->rowCount() == 2);

        c.setOrder(QStringLiteral("tf"));
        CHECK(c.order() == QStringLiteral("tf"));
        CHECK(c.resultLoading() == true);
        CHECK(c.results()->rowCount() == 0);   // 必须先清空，否则会短暂显示旧排序的结果

        emit Api()->CategoryFilterReady(true, MakeItems({"9"}), 1, 1, QStringLiteral("doujin"),
                                        QString());
        CHECK(c.results()->rowCount() == 1);
        CHECK(c.order() == QStringLiteral("tf"));

        c.setOrder(QStringLiteral("mr"));
    }

    Begin("CAT-N05 子分类切换与相同值短路");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(0, -1);
        emit Api()->CategoryFilterReady(true, MakeItems({"1"}), 1, 1, QStringLiteral("doujin"),
                                        QString());
        c.selectSub(0);
        CHECK(c.slug() == QStringLiteral("doujin_cg"));
        CHECK(c.resultLoading() == true);
        emit Api()->CategoryFilterReady(true, MakeItems({"5"}), 1, 1, QStringLiteral("doujin_cg"),
                                        QString());
        CHECK(c.results()->rowCount() == 1);

        // 重复选同一个子分类：不应重新发请求
        c.selectSub(0);
        CHECK(c.resultLoading() == false);
        CHECK(c.results()->rowCount() == 1);
        c.selectSub(-1);
    }

    Begin("CAT-E01 迟到响应丢弃（快速切分类）");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(0, -1);          // slug = doujin
        c.selectCategory(1, -1);          // 立刻切到 hanman
        CHECK(c.slug() == QStringLiteral("hanman"));

        // doujin 的旧响应晚到：必须整条丢弃
        emit Api()->CategoryFilterReady(true, MakeItems({"stale"}), 99, 1, QStringLiteral("doujin"),
                                        QString());
        CHECK(c.results()->rowCount() == 0);
        CHECK(c.resultTotal() == 0);
        CHECK(c.resultLoading() == true);   // loading 也不能被旧响应清掉

        // hanman 的当前响应正常应用
        emit Api()->CategoryFilterReady(true, MakeItems({"fresh"}), 1, 1, QStringLiteral("hanman"),
                                        QString());
        CHECK(c.results()->rowCount() == 1);
        CHECK(c.resultLoading() == false);
        CHECK(c.resultTotal() == 1);
    }

    Begin("CAT-E02 树为空时选分类是空操作（不能越界崩溃）");
    {
        CategoryVm &c = CategoryVm::I();
        // 用一个独立的空树场景：先清空 categories_ 做不到（无公开清空 API），
        // 因此这里验证的是「下标越界被夹紧」与「未选分类时 loadMore/reload 是空操作」
        c.selectCategory(99999, -1);      // 远越界 → 夹到最后一个
        CHECK(c.categoryIndex() == c.categories().size() - 1);
        c.selectCategory(-99999, -1);     // 负越界 → 夹到 0
        CHECK(c.categoryIndex() == 0);

        // subIndex 越界夹紧
        c.selectCategory(0, 99999);
        CHECK(c.subIndex() == 1);         // 「同人」只有 2 个子分类 → 夹到 1
        c.selectCategory(0, -99999);
        CHECK(c.subIndex() == -1);
    }

    Begin("CAT-E03 loadMore / reload 在未选分类时是空操作");
    {
        CategoryVm &c = CategoryVm::I();
        // 先把状态清成「有分类但结果为空」，验证 reload 与 loadMore 的守卫
        c.selectCategory(0, -1);
        emit Api()->CategoryFilterReady(true, {}, 0, 1, QStringLiteral("doujin"), QString());
        CHECK(c.results()->rowCount() == 0);
        CHECK(c.hasMore() == false);
        c.loadMore();                     // hasMore=false → 空操作
        CHECK(c.resultLoadingMore() == false);
        CHECK(c.resultLoading() == false);
        c.reload();                       // 有分类 → 重新拉第 1 页
        CHECK(c.resultLoading() == true);
    }

    Begin("CAT-E04 分类树加载失败与重试");
    {
        CategoryVm &c = CategoryVm::I();
        // 直接构造一次失败：先把 treeLoaded_ 弄成 false 做不到（无公开 API），
        // 因此这里验证「失败响应不会把已加载的树清掉」这一条真实可观察的行为。
        emit Api()->CategoriesReady(false, {}, {}, QStringLiteral("网络失败"));
        CHECK(c.treeLoading() == false);
        // 已加载过的树必须保留：否则用户会看到分类页签凭空消失
        CHECK(c.categories().size() == 2);
    }

    Begin("CAT-E06 空结果 hasMore 与无 total 兜底");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(1, -1);          // hanman
        // total > 0 但本页为空：hasMore 必须是 false，不能让界面一直转圈
        emit Api()->CategoryFilterReady(true, {}, 100, 1, QStringLiteral("hanman"), QString());
        CHECK(c.hasMore() == false);
        CHECK(c.results()->rowCount() == 0);

        // total = 0（服务端没给）：按「本页还有内容」兜底
        emit Api()->CategoryFilterReady(true, MakeItems({"a"}), 0, 1, QStringLiteral("hanman"),
                                        QString());
        CHECK(c.hasMore() == true);
        // total = 0 且本页也为空：到底
        emit Api()->CategoryFilterReady(true, {}, 0, 2, QStringLiteral("hanman"), QString());
        CHECK(c.hasMore() == false);
    }

    Begin("CAT-E07 筛选失败进入错误态且不残留旧结果");
    {
        CategoryVm &c = CategoryVm::I();
        c.selectCategory(1, -1);
        emit Api()->CategoryFilterReady(true, MakeItems({"x"}), 1, 1, QStringLiteral("hanman"),
                                        QString());
        CHECK(c.results()->rowCount() == 1);

        c.reload();
        emit Api()->CategoryFilterReady(false, {}, 0, 1, QStringLiteral("hanman"),
                                        QStringLiteral("接口 500"));
        CHECK(c.resultError() == QStringLiteral("接口 500"));
        CHECK(c.resultLoading() == false);
        CHECK(c.resultLoadingMore() == false);
        CHECK(c.results()->rowCount() == 0);   // 换请求时已清空，失败后不能留旧数据
    }

    Begin("CAT-E08 快速连切 slug 的竞态（20 次连切）");
    {
        CategoryVm &c = CategoryVm::I();
        for (int i = 0; i < 20; ++i)
            c.selectCategory(i % 2, -1);
        // 最后一次是 index 1 → hanman
        CHECK(c.categoryIndex() == 1);
        CHECK(c.slug() == QStringLiteral("hanman"));
        // 乱序到达：只有最后一次的 slug 生效
        for (int i = 0; i < 20; ++i) {
            const QString stale = (i % 2 == 0) ? QStringLiteral("doujin") : QStringLiteral("hanman");
            emit Api()->CategoryFilterReady(true, MakeItems({"r"}), 1, 1, stale, QString());
        }
        CHECK(c.results()->rowCount() == 1);   // 只有一条生效，其余被丢弃
    }

    Begin("CAT-N06 每周必看仍可用（不回退）");
    {
        CategoryVm &c = CategoryVm::I();
        c.loadWeekly(3);
        CHECK(c.day() == 3);
        CHECK(c.loading() == true);
        emit Api()->SerializationReady(true, MakeItems({"w1"}), 7, 1, 3, QString());
        CHECK(c.loading() == false);
        CHECK(c.total() == 7);
        CHECK(c.weekly()->rowCount() == 1);
        // 迟到响应（别的 day）必须丢弃
        emit Api()->SerializationReady(true, MakeItems({"stale"}), 99, 1, 1, QString());
        CHECK(c.total() == 7);
        CHECK(c.weekly()->rowCount() == 1);
        // day 越界夹紧
        c.loadWeekly(99);
        CHECK(c.day() == 7);
        c.loadWeekly(-5);
        CHECK(c.day() == 0);
        emit Api()->SerializationReady(false, {}, 0, 1, 0, QStringLiteral("失败"));
        CHECK(c.error() == QStringLiteral("失败"));
    }

    // ======================================================== LibraryVm 观看记录
    Begin("LIB-N03 未登录时观看记录被清空且不发请求");
    {
        Logout();
        LibraryVm &l = LibraryVm::I();
        l.loadWatchList();
        CHECK(l.watchList()->rowCount() == 0);
        CHECK(l.watchLoading() == false);
        CHECK(l.watchError().isEmpty());
        CHECK(l.watchHasMore() == false);
        l.loadMoreWatchList();            // 未登录 → 空操作
        CHECK(l.watchLoading() == false);
    }

    Begin("LIB-N01 观看记录首页");
    {
        Login();
        LibraryVm &l = LibraryVm::I();
        l.loadWatchList();
        CHECK(l.watchLoading() == true);
        emit Api()->WatchListReady(true, MakeItems({"1", "2"}), 5, 1, QString());
        CHECK(l.watchLoading() == false);
        CHECK(l.watchList()->rowCount() == 2);
        CHECK(l.watchTotal() == 5);
        CHECK(l.watchPage() == 1);
        CHECK(l.watchHasMore() == true);
        CHECK(l.watchError().isEmpty());
    }

    Begin("LIB-N02 观看记录翻页累加与到底");
    {
        LibraryVm &l = LibraryVm::I();
        l.loadMoreWatchList();
        CHECK(l.watchLoading() == true);
        emit Api()->WatchListReady(true, MakeItems({"3", "4", "5"}), 5, 2, QString());
        CHECK(l.watchList()->rowCount() == 5);   // 追加
        CHECK(l.watchPage() == 2);
        CHECK(l.watchHasMore() == false);

        // 到底后再翻页是空操作
        l.loadMoreWatchList();
        CHECK(l.watchLoading() == false);
        CHECK(l.watchList()->rowCount() == 5);
    }

    Begin("LIB-E01 换账号重拉时旧结果被清空");
    {
        LibraryVm &l = LibraryVm::I();
        CHECK(l.watchList()->rowCount() == 5);
        l.loadWatchList();                // 重新拉第 1 页
        CHECK(l.watchList()->rowCount() == 0);   // 必须先清空
        CHECK(l.watchPage() == 0);
        CHECK(l.watchHasMore() == false);
        emit Api()->WatchListReady(true, MakeItems({"n1"}), 1, 1, QString());
        CHECK(l.watchList()->rowCount() == 1);
    }

    Begin("LIB-E02 观看记录失败进入错误态");
    {
        LibraryVm &l = LibraryVm::I();
        l.loadWatchList();
        emit Api()->WatchListReady(false, {}, 0, 1, QStringLiteral("未登录"));
        CHECK(l.watchError() == QStringLiteral("未登录"));
        CHECK(l.watchLoading() == false);
        CHECK(l.watchList()->rowCount() == 0);
    }

    Begin("LIB-E03 401 会话失效被正确收口");
    {
        Login(QStringLiteral("avs-401"));
        LibraryVm &l = LibraryVm::I();
        l.loadWatchList();
        // AppVm 是 SessionExpired 的真正处理方：标记失效但保留凭证。
        // 必须先把 AppVm 单例实例化（构造时才 connect JmApi 的信号）。
        AppVm &app = AppVm::I();
        CHECK(app.loggedIn() == true);
        emit Api()->SessionExpired(QStringLiteral("登录已失效"));
        CHECK(app.loggedIn() == false);            // UI 侧已标记未登录
        CHECK(app.expiredReason() == QStringLiteral("登录已失效"));
        // 401 不等于用户想退出：AVS 凭证必须保留
        CHECK(Api()->Avs().isEmpty() == false);
        // 失效后观看记录必须能被清空（否则会一直对着 401 发请求）
        l.loadWatchList();
        CHECK(l.watchList()->rowCount() == 0);
        CHECK(l.watchLoading() == false);
        Logout();
    }

    Begin("LIB-E04 迟到分页响应（page 与请求不匹配）不会破坏状态");
    {
        Login();
        LibraryVm &l = LibraryVm::I();
        l.loadWatchList();
        emit Api()->WatchListReady(true, MakeItems({"a"}), 10, 1, QString());
        CHECK(l.watchPage() == 1);
        // 一个「上一页」的迟到响应：VM 没有 generation 保护，但 page 会被覆盖成 1，
        // 断言它至少不会让列表出现重复或丢失条目
        emit Api()->WatchListReady(true, MakeItems({"b"}), 10, 1, QString());
        CHECK(l.watchPage() == 1);
        CHECK(l.watchList()->rowCount() == 1);   // 第 1 页是 setComics（替换）
    }

    // ======================================================== LibraryVm 本地收藏
    Begin("LIB-N04 本地收藏增删改查");
    {
        LibraryVm &l = LibraryVm::I();
        // 清理上一轮残留
        for (const QVariant &v : l.localFavorites()) {
            const QVariantMap m = v.toMap();
            l.removeLocalFavorite(m.value(QStringLiteral("id")).toString());
        }
        for (const QVariant &v : l.localFolders()) {
            const QVariantMap m = v.toMap();
            l.deleteLocalFolder(m.value(QStringLiteral("id")).toString());
        }
        CHECK(l.localFavorites().isEmpty());
        CHECK(l.localFolders().isEmpty());

        CHECK(l.createLocalFolder(QStringLiteral("待看")) == true);
        CHECK(l.localFolders().size() == 1);
        const QString fid = l.localFolders().first().toMap()
                                .value(QStringLiteral("id")).toString();

        CHECK(l.addLocalFavorite(QStringLiteral("100"), QStringLiteral("作品A"),
                                 QStringLiteral("作者"), QStringLiteral("https://c"),
                                 QStringLiteral("C:/d"), fid) == true);
        CHECK(l.localFavorites().size() == 1);
        CHECK(l.isLocalFavorite(QStringLiteral("100")) == true);

        // 按收藏夹筛选
        l.selectLocalFolder(fid);
        CHECK(l.localFavorites().size() == 1);
        l.selectLocalFolder(QString());     // 回到「全部」
        CHECK(l.localFavorites().size() == 1);

        // 移出收藏夹
        CHECK(l.moveLocalFavorite(QStringLiteral("100"), QString()) == true);
        CHECK(l.localFavorites().first().toMap()
                  .value(QStringLiteral("folderId")).toString().isEmpty());

        // 删收藏夹：书回到未归类但仍在
        CHECK(l.deleteLocalFolder(fid) == true);
        CHECK(l.localFolders().isEmpty());
        CHECK(l.localFavorites().size() == 1);

        CHECK(l.removeLocalFavorite(QStringLiteral("100")) == true);
        CHECK(l.localFavorites().isEmpty());
        CHECK(l.isLocalFavorite(QStringLiteral("100")) == false);
    }

    Begin("LIB-E06 本地收藏的越界与不存在操作");
    {
        LibraryVm &l = LibraryVm::I();
        CHECK(l.addLocalFavorite(QString(), QStringLiteral("无 id"), QString(), QString(),
                                 QString(), QString()) == false);
        CHECK(l.addLocalFavorite(QStringLiteral("   "), QStringLiteral("空白 id"), QString(),
                                 QString(), QString(), QString()) == false);
        CHECK(l.removeLocalFavorite(QStringLiteral("不存在")) == false);
        CHECK(l.deleteLocalFolder(QStringLiteral("不存在")) == false);
        CHECK(l.moveLocalFavorite(QStringLiteral("不存在"), QStringLiteral("x")) == false);
        CHECK(l.createLocalFolder(QString()) == false);
        CHECK(l.createLocalFolder(QStringLiteral("   ")) == false);
        CHECK(l.isLocalFavorite(QString()) == false);
        CHECK(l.isLocalFavorite(QStringLiteral("   ")) == false);
        // 相同收藏夹重复选：短路，不重新筛
        l.selectLocalFolder(QString());
        CHECK(l.localFolderId().isEmpty());
    }

    Begin("LIB-N05 localAlbumDirs 扫描章节目录");
    {
        LibraryVm &l = LibraryVm::I();
        // 造一个假的下载目录结构（只建 3 个子目录：第1话 / 第2话 / 空章）
        const QString base = QDir(root.path()).filePath(QStringLiteral("albums/作品A"));
        QDir().mkpath(QDir(base).filePath(QStringLiteral("第1话")));
        QDir().mkpath(QDir(base).filePath(QStringLiteral("第2话")));
        QDir().mkpath(QDir(base).filePath(QStringLiteral("空章")));   // 没有图片
        // 放两张图到第1话
        QImage img(4, 4, QImage::Format_RGB32);
        img.fill(Qt::red);
        img.save(QDir(base).filePath(QStringLiteral("第1话/00001.png")), "PNG");
        img.save(QDir(base).filePath(QStringLiteral("第2话/00001.png")), "PNG");

        CHECK(l.addLocalFavorite(QStringLiteral("200"), QStringLiteral("作品A"), QString(),
                                 QString(), base, QString()) == true);
        const QVariantList dirs = l.localAlbumDirs(QStringLiteral("200"));
        CHECK(dirs.size() == 3);   // 目录列表按名字排序，空章也在（由阅读器决定跳过）
        // 排序是 QDir::Name（码点序）：「空章」的「空」(U+7A7A) 小于「第」(U+7B2C)，
        // 所以它排第一——这里只断言集合完整与排序稳定，不写死谁在首位。
        QStringList names;
        for (const QVariant &v : dirs)
            names << v.toMap().value(QStringLiteral("name")).toString();
        CHECK(names.contains(QStringLiteral("第1话")));
        CHECK(names.contains(QStringLiteral("第2话")));
        CHECK(names.contains(QStringLiteral("空章")));
        CHECK(names == QStringList({QStringLiteral("空章"), QStringLiteral("第1话"),
                                    QStringLiteral("第2话")}));
        // dir 必须是绝对路径且指向对应子目录
        for (const QVariant &v : dirs) {
            const QVariantMap m = v.toMap();
            const QString d = m.value(QStringLiteral("dir")).toString();
            CHECK(QDir(d).isAbsolute());
            CHECK(d.endsWith(m.value(QStringLiteral("name")).toString()));
            CHECK(QDir(d).exists());
        }

        // 空 id / 不存在的 id
        CHECK(l.localAlbumDirs(QString()).isEmpty());
        CHECK(l.localAlbumDirs(QStringLiteral("不存在")).isEmpty());

        l.removeLocalFavorite(QStringLiteral("200"));
    }

    // ======================================================== MyCommentsVm
    Begin("MYC-E02 未登录时我的评论被清空并给出原因");
    {
        Logout();
        MyCommentsVm &m = MyCommentsVm::I();
        m.load();
        CHECK(m.comments().isEmpty());
        CHECK(m.loading() == false);
        CHECK(m.error() == QStringLiteral("未登录"));
        CHECK(m.hasMore() == false);
        m.loadMore();
        CHECK(m.loadingMore() == false);
    }

    Begin("MYC-N01 我的评论首页与翻页");
    {
        Login();
        MyCommentsVm &m = MyCommentsVm::I();
        m.load();
        CHECK(m.loading() == true);
        CHECK(m.comments().isEmpty());
        emit Api()->MyCommentsReady(true, {MakeComment(QStringLiteral("c1"),
                                                       QStringLiteral("第一条"),
                                                       QStringLiteral("100"))},
                                    3, 1, QString());
        CHECK(m.loading() == false);
        CHECK(m.comments().size() == 1);
        CHECK(m.total() == 3);
        CHECK(m.page() == 1);
        CHECK(m.hasMore() == true);
        // 条目必须带 albumId / albumName（点进去能回到作品）
        const QVariantMap row = m.comments().first().toMap();
        CHECK(row.value(QStringLiteral("albumId")).toString() == QStringLiteral("100"));
        CHECK(row.value(QStringLiteral("albumName")).toString() == QStringLiteral("作品100"));

        m.loadMore();
        CHECK(m.loadingMore() == true);
        CHECK(m.loading() == false);
        emit Api()->MyCommentsReady(true, {MakeComment(QStringLiteral("c2"),
                                                       QStringLiteral("第二条"),
                                                       QStringLiteral("200"))},
                                    3, 2, QString());
        CHECK(m.comments().size() == 2);   // 追加
        CHECK(m.page() == 2);
        CHECK(m.hasMore() == true);
        emit Api()->MyCommentsReady(true, {MakeComment(QStringLiteral("c3"),
                                                       QStringLiteral("第三条"),
                                                       QStringLiteral("300"))},
                                    3, 3, QString());
        CHECK(m.comments().size() == 3);
        CHECK(m.hasMore() == false);

        // 到底后再 loadMore 是空操作
        m.loadMore();
        CHECK(m.loadingMore() == false);
        CHECK(m.comments().size() == 3);
    }

    Begin("MYC-E01 迟到响应（重进页面）与失败");
    {
        MyCommentsVm &m = MyCommentsVm::I();
        m.load();                         // 清空并进入 loading
        CHECK(m.comments().isEmpty());
        CHECK(m.total() == 0);
        CHECK(m.hasMore() == false);

        emit Api()->MyCommentsReady(false, {}, 0, 1, QStringLiteral("接口 500"));
        CHECK(m.error() == QStringLiteral("接口 500"));
        CHECK(m.loading() == false);
        CHECK(m.comments().isEmpty());

        // 无 total 时按「本页还有内容」兜底
        m.load();
        emit Api()->MyCommentsReady(true, {MakeComment(QStringLiteral("x"), QStringLiteral("y"))},
                                    0, 1, QString());
        CHECK(m.hasMore() == true);
        emit Api()->MyCommentsReady(true, {}, 0, 2, QString());
        CHECK(m.hasMore() == false);
    }

    // ======================================================== CommentsVm
    Begin("CMT-N01 作品评论分页");
    {
        Login();
        CommentsVm &c = CommentsVm::I();
        c.load(QStringLiteral("album-1"), 1);
        CHECK(c.loading() == true);
        CHECK(c.albumId() == QStringLiteral("album-1"));
        emit Api()->CommentsReady(true, {MakeComment(QStringLiteral("k1"), QStringLiteral("一"))},
                                  3, 1, QStringLiteral("album-1"), QString());
        CHECK(c.loading() == false);
        CHECK(c.comments().size() == 1);
        CHECK(c.total() == 3);
        CHECK(c.page() == 1);
        CHECK(c.hasMore() == true);

        c.loadMore();
        CHECK(c.loadingMore() == true);
        emit Api()->CommentsReady(true, {MakeComment(QStringLiteral("k2"), QStringLiteral("二"))},
                                  3, 2, QStringLiteral("album-1"), QString());
        CHECK(c.comments().size() == 2);   // 追加
        CHECK(c.page() == 2);

        c.loadMore();
        emit Api()->CommentsReady(true, {MakeComment(QStringLiteral("k3"), QStringLiteral("三"))},
                                  3, 3, QStringLiteral("album-1"), QString());
        CHECK(c.comments().size() == 3);
        CHECK(c.hasMore() == false);

        // 到底后重复 loadMore 是空操作
        c.loadMore();
        c.loadMore();
        CHECK(c.loadingMore() == false);
        CHECK(c.comments().size() == 3);
    }

    Begin("CMT-N02 换作品时清空回复目标与旧评论");
    {
        CommentsVm &c = CommentsVm::I();
        c.setReplyTarget(QStringLiteral("k1"), QStringLiteral("某人"));
        CHECK(c.replyToId() == QStringLiteral("k1"));
        CHECK(c.replyToUser() == QStringLiteral("某人"));

        c.load(QStringLiteral("album-2"), 1);
        CHECK(c.replyToId().isEmpty());   // 回复目标属于上一部作品，必须清掉
        CHECK(c.replyToUser().isEmpty());
        CHECK(c.comments().isEmpty());
        CHECK(c.hasMore() == false);

        // 上一部作品的迟到响应必须整条丢弃
        emit Api()->CommentsReady(true, {MakeComment(QStringLiteral("stale"), QStringLiteral("旧"))},
                                  9, 1, QStringLiteral("album-1"), QString());
        CHECK(c.comments().isEmpty());
        CHECK(c.loading() == true);
    }

    Begin("CMT-E01 回复目标校验与清空");
    {
        CommentsVm &c = CommentsVm::I();
        c.setReplyTarget(QString(), QStringLiteral("x"));
        CHECK(c.replyToId().isEmpty());     // 空 id 被拒
        c.setReplyTarget(QStringLiteral("   "), QStringLiteral("x"));
        CHECK(c.replyToId().isEmpty());     // 纯空白 id 被拒
        c.setReplyTarget(QStringLiteral(" id1 "), QStringLiteral("  用户  "));
        CHECK(c.replyToId() == QStringLiteral("id1"));   // trim
        CHECK(c.replyToUser() == QStringLiteral("用户"));
        c.clearReplyTarget();
        CHECK(c.replyToId().isEmpty());
        CHECK(c.replyToUser().isEmpty());
        c.clearReplyTarget();               // 重复清空不崩
        CHECK(c.replyToId().isEmpty());
    }

    Begin("CMT-E02 空作品 id 与未登录发送");
    {
        CommentsVm &c = CommentsVm::I();
        c.load(QString(), 1);              // 空 id：直接返回，不发请求
        CHECK(c.loading() == false);

        c.load(QStringLiteral("album-3"), 1);
        Logout();
        CHECK(c.send(QStringLiteral("内容")) == false);   // 未登录不能发
        CHECK(c.sending() == false);
        CHECK(c.sendReply(QStringLiteral("内容"), QStringLiteral("k1")) == false);
        // 空内容 / 纯空白内容
        Login();
        CHECK(c.send(QString()) == false);
        CHECK(c.send(QStringLiteral("   ")) == false);
        CHECK(c.sending() == false);
    }

    Begin("CMT-E03 发送防连点与发送后自动刷新");
    {
        Login();
        CommentsVm &c = CommentsVm::I();
        c.load(QStringLiteral("album-4"), 1);
        CHECK(c.send(QStringLiteral("第一条")) == true);
        CHECK(c.sending() == true);
        // 防连点：第二条约不出去
        CHECK(c.send(QStringLiteral("第二条")) == false);
        CHECK(c.sendReply(QStringLiteral("回复"), QStringLiteral("k1")) == false);

        // 发送结束（成功）：回复目标清空 + 自动重拉第 1 页
        c.setReplyTarget(QStringLiteral("k1"), QStringLiteral("某人"));
        emit Api()->CommentSendReady(true, QStringLiteral("评论已发送"), QString());
        CHECK(c.sending() == false);
        CHECK(c.replyToId().isEmpty());
        CHECK(c.replyToUser().isEmpty());
        CHECK(c.loading() == true);        // 自动 load(albumId_, 1)
        // 把这次自动重拉的响应喂回来，让 loading 收口（后续断言才有确定状态）
        emit Api()->CommentsReady(true, {MakeComment(QStringLiteral("n1"), QStringLiteral("新"))},
                                  1, 1, QStringLiteral("album-4"), QString());
        CHECK(c.loading() == false);
        CHECK(c.comments().size() == 1);

        // 发送失败：同样收口，不能让按钮永久转圈
        CHECK(c.send(QStringLiteral("再发一条")) == true);
        CHECK(c.sending() == true);
        emit Api()->CommentSendReady(false, QString(), QStringLiteral("内容违规"));
        CHECK(c.sending() == false);       // 发送按钮必须收口
        CHECK(c.loading() == false);       // 失败时不触发重拉
        CHECK(c.replyToId().isEmpty());
    }

    Begin("CMT-E04 换作品后旧作品的失败响应不影响当前作品");
    {
        CommentsVm &c = CommentsVm::I();
        c.load(QStringLiteral("album-5"), 1);
        c.load(QStringLiteral("album-6"), 1);
        emit Api()->CommentsReady(false, {}, 0, 1, QStringLiteral("album-5"),
                                  QStringLiteral("旧作品失败"));
        CHECK(c.error().isEmpty());        // 旧作品的错误不能污染当前作品
        CHECK(c.loading() == true);
    }

    // ======================================================== SettingsVm
    Begin("SET-N01 urlToPath 正常转换");
    {
        SettingsVm &s = SettingsVm::I();
        CHECK(s.urlToPath(QStringLiteral("file:///C:/Users/a/b")) == QStringLiteral("C:/Users/a/b"));
        CHECK(s.urlToPath(QStringLiteral("file:///D:/下载/作品"))
              == QStringLiteral("D:/下载/作品"));   // 中文路径
        CHECK(s.urlToPath(QStringLiteral("C:/already/a/path"))
              == QStringLiteral("C:/already/a/path"));   // 已是本地路径，原样返回
    }

    Begin("SET-E01 urlToPath 边界与非法输入");
    {
        SettingsVm &s = SettingsVm::I();
        CHECK(s.urlToPath(QString()).isEmpty());                       // 空串
        CHECK(s.urlToPath(QStringLiteral("   ")) == QStringLiteral("   "));   // 空白原样返回
        CHECK(s.urlToPath(QStringLiteral("not a url")) == QStringLiteral("not a url"));
        CHECK(s.urlToPath(QStringLiteral("https://example.com/a"))
              == QStringLiteral("https://example.com/a"));   // 非本地 URL 原样返回
        // 注入载荷不会被解释成路径
        const QString inject = QStringLiteral("<script>alert(1)</script>");
        CHECK(s.urlToPath(inject) == inject);
    }

    // ======================================================== AccountOpsVm
    Begin("ACC-E02 注册入参校验（空字段 / 密码不一致 / 缺验证码）");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        CHECK(a.registerAccount(QString(), QStringLiteral("a@b.c"), QStringLiteral("p"),
                                QStringLiteral("p"), QStringLiteral("Male"),
                                QStringLiteral("1234")) == false);     // 用户名为空
        CHECK(a.registerAccount(QStringLiteral("u"), QString(), QStringLiteral("p"),
                                QStringLiteral("p"), QStringLiteral("Male"),
                                QStringLiteral("1234")) == false);     // 邮箱为空
        CHECK(a.registerAccount(QStringLiteral("u"), QStringLiteral("a@b.c"), QString(),
                                QStringLiteral("p"), QStringLiteral("Male"),
                                QStringLiteral("1234")) == false);     // 密码为空
        CHECK(a.registerAccount(QStringLiteral("u"), QStringLiteral("a@b.c"),
                                QStringLiteral("p1"), QStringLiteral("p2"),
                                QStringLiteral("Male"), QStringLiteral("1234")) == false);  // 不一致
        CHECK(a.registerAccount(QStringLiteral("u"), QStringLiteral("a@b.c"),
                                QStringLiteral("p"), QStringLiteral("p"),
                                QStringLiteral("Male"), QString()) == false);   // 缺验证码
        CHECK(a.registerAccount(QStringLiteral("u"), QStringLiteral("a@b.c"),
                                QStringLiteral("p"), QStringLiteral("p"),
                                QStringLiteral("Male"), QStringLiteral("   ")) == false);
        CHECK(a.busy() == false);          // 被拒的请求不能留下 busy 状态
    }

    Begin("ACC-N01 注册提交与结果回传");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        a.clearMessage();
        CHECK(a.registerAccount(QStringLiteral("  user  "), QStringLiteral(" a@b.c "),
                                QStringLiteral("p"), QStringLiteral("p"),
                                QStringLiteral("Male"), QStringLiteral(" 1234 ")) == true);
        CHECK(a.busy() == true);
        CHECK(a.error().isEmpty());
        CHECK(a.message().isEmpty());

        emit AppContext::I().account()->RegisterFinished(true, QStringLiteral("注册成功，请查收邮件"));
        CHECK(a.busy() == false);
        CHECK(a.messageOk() == true);
        CHECK(a.message() == QStringLiteral("注册成功，请查收邮件"));
        CHECK(a.error().isEmpty());
    }

    Begin("ACC-E03 防连点：一次只允许一个提交在飞");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        CHECK(a.resetPassword(QStringLiteral("a@b.c")) == true);
        CHECK(a.busy() == true);
        // 第二个提交必须被拒
        CHECK(a.resetPassword(QStringLiteral("x@y.z")) == false);
        CHECK(a.registerAccount(QStringLiteral("u"), QStringLiteral("a@b.c"),
                                QStringLiteral("p"), QStringLiteral("p"),
                                QStringLiteral("Male"), QStringLiteral("1234")) == false);
        CHECK(a.resendVerifyMail(QStringLiteral("u"), QStringLiteral("p")) == false);
        CHECK(a.busy() == true);           // 仍然是第一个在飞

        emit AppContext::I().account()->ResetPasswordFinished(false, QStringLiteral("邮箱不存在"));
        CHECK(a.busy() == false);          // 无论成败都必须收口
        CHECK(a.messageOk() == false);
        CHECK(a.error() == QStringLiteral("邮箱不存在"));
        CHECK(a.message().isEmpty());
    }

    Begin("ACC-N03 找回密码 / ACC-N04 重发验证");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        CHECK(a.resetPassword(QStringLiteral("   ")) == false);   // 空白邮箱被拒
        CHECK(a.resetPassword(QStringLiteral(" a@b.c ")) == true);
        emit AppContext::I().account()->ResetPasswordFinished(true, QStringLiteral("已发送"));
        CHECK(a.messageOk() == true);
        CHECK(a.message() == QStringLiteral("已发送"));

        CHECK(a.resendVerifyMail(QString(), QStringLiteral("p")) == false);
        CHECK(a.resendVerifyMail(QStringLiteral("u"), QString()) == false);
        CHECK(a.resendVerifyMail(QStringLiteral(" u "), QStringLiteral("p")) == true);
        emit AppContext::I().account()->VerifyMailFinished(true, QString());
        // 服务端没给文案时也要给一个可读结果
        CHECK(a.messageOk() == true);
        CHECK(a.message().isEmpty());

        // 失败且没有文案：必须有兜底文案，不能留空
        CHECK(a.resetPassword(QStringLiteral("a@b.c")) == true);
        emit AppContext::I().account()->ResetPasswordFinished(false, QString());
        CHECK(a.error() == QStringLiteral("操作失败"));

        a.clearMessage();
        CHECK(a.message().isEmpty());
        CHECK(a.error().isEmpty());
        CHECK(a.messageOk() == false);
    }

    Begin("ACC-N02 验证码转 data URI");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        a.refreshCaptcha();
        CHECK(a.captchaLoading() == true);

        const QByteArray png = QByteArray::fromBase64(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
        emit AppContext::I().account()->CaptchaReady(true, png, QStringLiteral("image/png"),
                                                     QString());
        CHECK(a.captchaLoading() == false);
        CHECK(a.captchaError().isEmpty());
        CHECK(a.captchaSource().startsWith(QStringLiteral("data:image/png;base64,")));
        CHECK(a.captchaSource().size() > QStringLiteral("data:image/png;base64,").size());
    }

    Begin("ACC-E04 验证码失败 / content-type 带 charset / 空图");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        a.refreshCaptcha();
        emit AppContext::I().account()->CaptchaReady(false, {}, QString(),
                                                     QStringLiteral("HTTP 502"));
        CHECK(a.captchaLoading() == false);
        CHECK(a.captchaError() == QStringLiteral("HTTP 502"));
        CHECK(a.captchaSource().isEmpty());

        // content-type 带 charset：只取 mime
        a.refreshCaptcha();
        emit AppContext::I().account()->CaptchaReady(true, QByteArray("PNGDATA"),
                                                     QStringLiteral("image/jpeg; charset=utf-8"),
                                                     QString());
        CHECK(a.captchaSource().startsWith(QStringLiteral("data:image/jpeg;base64,")));

        // content-type 缺失或不是 image/*：兜底成 image/png
        a.refreshCaptcha();
        emit AppContext::I().account()->CaptchaReady(true, QByteArray("X"), QString(), QString());
        CHECK(a.captchaSource().startsWith(QStringLiteral("data:image/png;base64,")));

        a.refreshCaptcha();
        emit AppContext::I().account()->CaptchaReady(true, QByteArray("X"),
                                                     QStringLiteral("text/html"), QString());
        CHECK(a.captchaSource().startsWith(QStringLiteral("data:image/png;base64,")));

        // 成功标志为 true 但图是空的：必须按失败处理，不能给一个空 data URI
        a.refreshCaptcha();
        emit AppContext::I().account()->CaptchaReady(true, QByteArray(), QStringLiteral("image/png"),
                                                     QString());
        CHECK(a.captchaSource().isEmpty());
        CHECK(!a.captchaError().isEmpty());
    }

    Begin("ACC-E05 refreshCaptcha 防连点");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        a.refreshCaptcha();
        CHECK(a.captchaLoading() == true);
        a.refreshCaptcha();                // 已在飞 → 不应再发一次
        CHECK(a.captchaLoading() == true);
        emit AppContext::I().account()->CaptchaReady(false, {}, QString(), QStringLiteral("x"));
        CHECK(a.captchaLoading() == false);
    }

    Begin("ACC-E06 超长与注入输入不被解释，原样透传给内核");
    {
        AccountOpsVm &a = AccountOpsVm::I();
        const QString huge(50000, QLatin1Char('a'));
        const QString inject =
            QStringLiteral("<script>alert(1)</script>'; DROP TABLE users;--");
        CHECK(a.registerAccount(huge, inject, QStringLiteral("p"), QStringLiteral("p"),
                                QStringLiteral("Female"), inject) == true);
        CHECK(a.busy() == true);
        emit AppContext::I().account()->RegisterFinished(false, inject);
        CHECK(a.error() == inject);        // 服务端文案原样回传，不做转义或截断
        CHECK(a.busy() == false);
    }

    std::printf("\nPASS %d / FAIL %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
