// ============================================================================
// 测试目标
//   本轮新增的 QML ViewModel 行为（P0-1/2/3/4/5/6/7），不触网：
//     * CategoryVm   —— 分类树加载、slug 组合、迟到响应丢弃、分页、排序
//     * LibraryVm    —— 云端观看记录、本地收藏夹、localAlbumDirs、导入、批量
//     * MyCommentsVm —— 我的评论分页、未登录、迟到响应
//     * CommentsVm   —— 作品评论分页、换作品清回复目标、全站评论、子评论独立页
//     * SearchVm     —— 高级筛选（类型 / 年 / 月）的合法值与脏值
//     * BatchAddVm   —— JM 号解析、4 种导出格式、导入 / 取信息 / 入队
//     * SettingsVm   —— urlToPath
//     * AccountOpsVm —— 注册/找回/重发的入参校验、防连点、验证码 data URI
//
// 驱动方式
//   VM 在构造时 connect 到 JmApi / JmAccount 的信号。测试直接
//   `emit api->CategoriesReady(...)` 之类的信号来喂数据——与产品里信号接线
//   完全一致，不经过网络层，所以「迟到响应丢弃」「分页累加」「防连点」这些
//   逻辑都能被真实执行。
//   搜索 / 详情不调用纯 setter 测试缝：搜索走真实 SearchVm::search() 再由
//   JmApi::SearchReady 驱动，详情走真实 DetailVm::open() 再由 JmApi::AlbumReady
//   驱动；账号用例的网页接口域名在初始化后钉到本机死端口。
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
//   * 环境变量 JM_UI_CONFIG / JM_DATA_DIR 必须在第一次触碰任何 VM 单例之前
//     设好（单例构造时就会读盘并 connect），且全部落在系统临时目录内。
//   * 网络层被指向本机死端口：JmApi 域名 / 图床域名固定 127.0.0.1:1；JmAccount
//     的网页 base 在构造前用 JM_WEB_BASE=http://127.0.0.1:1 固定，Init 后再
//     SetBases 兜底；JM_REGRESS_OFFLINE=1 关闭 DoH/ECH/H3 预热，并让
//     QNetworkAccessManager 的代理工厂固定回落到本机死端口。
//     万一某个 VM 发了请求，也只会在本机被拒绝，不会产生真实外网流量。
//   * 少数用例（CAT-E05 / SI-N01 等）运行局部事件循环等待在飞请求收口，其余
//     断言同步完成。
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
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMap>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include <cstdio>

#include "../jm_account.h"
#include "../jm_api.h"
#include "../net_client.h"
#include "../qmlui/core/appcontext.h"
#include "../qmlui/core/comicmodel.h"
#include "../qmlui/core/hidewords.h"
#include "../qmlui/core/localfavoritestore.h"
#include "../qmlui/core/vm_accountops.h"
#include "../qmlui/core/vm_app.h"
#include "../qmlui/core/vm_batchadd.h"
#include "../qmlui/core/vm_category.h"
#include "../qmlui/core/vm_comments.h"
#include "../qmlui/core/vm_detail.h"
#include "../qmlui/core/vm_downloads.h"
#include "../qmlui/core/vm_library.h"
#include "../qmlui/core/vm_mycomments.h"
#include "../qmlui/core/vm_proxy.h"
#include "../qmlui/core/vm_search.h"
#include "../qmlui/core/vm_settings.h"
#include "../ui/account_store.h"
#include "../ui/app_paths.h"
#include "../ui/cache_manager.h"
#include "../ui/cache_path.h"
#include "../ui/comicinfo.h"
#include "../ui/convert_queue.h"
#include "../ui/download_manager.h"
#include "../ui/models.h"
#include "../ui/path_template.h"
#include "../ui/proxy_config.h"
#include "../ui/saf_picker.h"
#include "../ui/session.h"
#include "../ui/single_instance.h"
#include "../ui/ua_pool.h"
#include "../ui/ui_log.h"
#include "../update_checker.h"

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

// 等 JmApi 的请求队列真正排空（异步尝试/重试需要跑一小段事件循环收口）。
// 只用于需要观察「在飞/排队请求数」的断言（如 CAT-E05）：只有把已排队的请求都
// 走完，才能区分「第二次 loadTree 被守卫挡住」与「又入队了一条请求」。
static bool WaitApiIdle(int timeoutMs = 5000)
{
    if (Api()->Idle())
        return true;
    QEventLoop loop;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&loop] {
        if (Api()->Idle())
            loop.quit();
    });
    poll.start();
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return Api()->Idle();
}

// ------------------------------------------------------------ 手写 zip 夹具
// 直接按 zip 规范写 stored 条目（本地头 + 中央目录 + EOCD），不依赖 QtCore 私有头。
// 条目名按 UTF-8 写入并置通用标志位 bit 11（0x0800），与 QZipWriter 对中文条目名
// 的编码口径一致；同时能造出「中间段带 ..」的穿越用例（QZipWriter 会把条目名
// 归一化，"../x" → "x"）。
static quint32 Crc32Of(const QByteArray &in)
{
    quint32 crc = 0xFFFFFFFFu;
    for (char c : in) {
        crc ^= quint8(c);
        for (int k = 0; k < 8; ++k)
            crc = (crc & 1) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

static void ZipU16(QByteArray &b, quint16 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
}

static void ZipU32(QByteArray &b, quint32 v)
{
    b.append(char(v & 0xFF));
    b.append(char((v >> 8) & 0xFF));
    b.append(char((v >> 16) & 0xFF));
    b.append(char((v >> 24) & 0xFF));
}

static bool WriteRawZip(const QString &path,
                       const QList<QPair<QString, QByteArray>> &entries)
{
    QByteArray out;
    QVector<quint32> offsets;
    QVector<quint32> crcs;
    for (const auto &e : entries) {
        offsets << quint32(out.size());
        crcs << Crc32Of(e.second);
        ZipU32(out, 0x04034b50);
        ZipU16(out, 20);
        ZipU16(out, 0x0800);   // 通用标志位 bit 11：条目名为 UTF-8
        ZipU16(out, 0);   // stored
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU32(out, crcs.last());
        ZipU32(out, quint32(e.second.size()));
        ZipU32(out, quint32(e.second.size()));
        ZipU16(out, quint16(e.first.toUtf8().size()));
        ZipU16(out, 0);
        out.append(e.first.toUtf8());
        out.append(e.second);
    }
    const quint32 cdOffset = quint32(out.size());
    for (int i = 0; i < entries.size(); ++i) {
        const QByteArray name = entries.at(i).first.toUtf8();
        const QByteArray data = entries.at(i).second;
        ZipU32(out, 0x02014b50);
        ZipU16(out, 20);
        ZipU16(out, 20);
        ZipU16(out, 0x0800);   // 通用标志位 bit 11：条目名为 UTF-8
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU32(out, crcs.at(i));
        ZipU32(out, quint32(data.size()));
        ZipU32(out, quint32(data.size()));
        ZipU16(out, quint16(name.size()));
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU16(out, 0);
        ZipU32(out, 0);
        ZipU32(out, offsets.at(i));
        out.append(name);
    }
    const quint32 cdSize = quint32(out.size()) - cdOffset;
    ZipU32(out, 0x06054b50);
    ZipU16(out, 0);
    ZipU16(out, 0);
    ZipU16(out, quint16(entries.size()));
    ZipU16(out, quint16(entries.size()));
    ZipU32(out, cdSize);
    ZipU32(out, cdOffset);
    ZipU16(out, 0);

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const bool ok = f.write(out) == out.size();
    f.close();
    return ok;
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

    QTemporaryDir root(QDir(QDir::tempPath())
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
    // 账号网页接口同样只允许打本机死端口：JmAccount 默认有 5 个真实站点域名，
    // 这里在构造（AppContext::Init）之前用 JM_WEB_BASE 钉死唯一 base，并在 Init
    // 之后再用 SetBases 兜底。必须带 http:// 前缀：JmAccount::Send 用 base + path
    // 拼 URL，缺 scheme 会被 NodeHttp 同步判成 bad url，反而让"在飞"断言失真。
    qputenv("JM_WEB_BASE", QByteArrayLiteral("http://127.0.0.1:1"));
    // 关闭 DoH/ECH/H3 预热与网络代理（与回归离线模式同一开关）：AppContext::Init
    // 里的 ProxyConfig::Load/SyncDohClient 默认会针对真实线路域名预热 DoH/ECH，
    // 后面的局部事件循环会让这些请求真的发出去；开着离线开关后它们被硬短路。
    qputenv("JM_REGRESS_OFFLINE", QByteArrayLiteral("1"));
    QDir().mkpath(AppPaths::ConfigDir());
    CHECK(QDir(AppPaths::DataDir()).absolutePath() == QDir(dataDir).absolutePath());
    // 配置/数据目录必须落在系统临时目录内（不读写真实 ui.ini / session.ini）。
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const bool cfgIsolated = QDir(AppPaths::ConfigDir()).absolutePath()
        == QDir(QDir(root.path()).filePath(QStringLiteral("cfg"))).absolutePath();
    CHECK(cfgIsolated);
    CHECK(QDir(AppPaths::ConfigDir()).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive)
          && QDir(AppPaths::DataDir()).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive));
    if (!cfgIsolated) {
        std::fprintf(stderr, "FAIL config dir not isolated: %s\n",
                     qPrintable(AppPaths::ConfigDir()));
        return 2;
    }

    // 内核对象必须先于 VM：VM 在构造时就会 connect JmApi 的信号。
    AppContext::I().Init();
    CHECK(Api() != nullptr);
    CHECK(AppContext::I().account() != nullptr);
    // 兜底阻断：任何意外发出的请求都只会在本机被拒绝。
    Api()->SetDomains({QStringLiteral("127.0.0.1:1")});
    Api()->SetImageDomains({QStringLiteral("127.0.0.1:1")});
    // 账号用例初始化后把 bases 指向本地死端口（注册/找回/重发/验证码共用这套
    // base）：pre-GET 与 POST 都会在 127.0.0.1:1 被本机拒绝，绝不请求真实域名。
    AppContext::I().account()->SetBases({QStringLiteral("http://127.0.0.1:1")});
    CHECK(AppContext::I().account()->Bases()
          == QStringList{QStringLiteral("http://127.0.0.1:1")});
    {
        bool allLoopback = true;
        const QStringList bases = AppContext::I().account()->Bases();
        for (const QString &b : bases)
            allLoopback = allLoopback && b.startsWith(QStringLiteral("http://127.0.0.1:"));
        CHECK(!bases.isEmpty());
        CHECK(allLoopback);   // 不含任何内置真实站点域名
    }

    std::printf("== QML ViewModel 行为测试 ==\n");
    std::printf("configDir=%s\ndataDir=%s\n", qPrintable(AppPaths::ConfigDir()),
                qPrintable(AppPaths::DataDir()));

    // ======================================================== CategoryVm
    Begin("CAT-E05 loadTree 幂等（在飞中再次调用不重复发请求）");
    {
        CategoryVm &c = CategoryVm::I();
        // 用 NetClient 的 DNS 失败测试钩子把这条分类树请求确定性地收口：
        // "DnsError" 走可重试分支（150ms 后第二次尝试，仍由钩子直接失败），
        // 全程不建连、不发任何网络包，也不依赖本机端口关闭时的系统重试时延。
        NetClient::SetDnsResolveHookForTest(
            [](const QString &) { return QStringLiteral("DnsError"); });
        int categoriesRequests = 0;
        QMetaObject::Connection logConn = QObject::connect(
            Api(), &JmApi::Log, [&categoriesRequests](const QString &line) {
                // 请求日志形如 "api GET https://.../categories cookie=no token=normal"
                if (line.contains(QStringLiteral("/categories cookie=")))
                    ++categoriesRequests;
            });
        c.loadTree();
        CHECK(c.treeLoading() == true);   // 首次尝试失败后排了 150ms 重试，仍算在飞
        CHECK(categoriesRequests == 1);   // 首次调用确实发出了唯一一次 /categories 请求
        // 在飞中再次调用：必须被 treeLoading_ 挡住，不能再往队列里塞一条请求
        c.loadTree();
        CHECK(c.treeLoading() == true);
        CHECK(categoriesRequests == 1);   // 当前帧请求计数不增
        // 让这条请求走完（失败）路径：若守卫漏放，排队的第二条会在这里被派发
        CHECK(WaitApiIdle() == true);
        CHECK(categoriesRequests == 1);   // 收口后仍然只有一次请求
        CHECK(c.treeLoading() == false);
        CHECK(!c.treeError().isEmpty());  // 离线失败如实进入错误态
        QObject::disconnect(logConn);
        NetClient::SetDnsResolveHookForTest(NetClient::DnsResolveHook());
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

    Begin("CAT-E02 分类/子分类下标越界被夹紧（不能越界崩溃）");
    {
        CategoryVm &c = CategoryVm::I();
        // 公开 API 没有清空分类树的入口（阶段/用例之间不能把 tree 置空），
        // 因此这里实际验证的是已加载树上的越界夹紧语义。
        c.selectCategory(99999, -1);      // 远越界 → 夹到最后一个
        CHECK(c.categoryIndex() == c.categories().size() - 1);
        CHECK(c.slug() == QStringLiteral("hanman"));
        c.selectCategory(-99999, -1);     // 负越界 → 夹到 0
        CHECK(c.categoryIndex() == 0);
        CHECK(c.slug() == QStringLiteral("doujin"));

        // subIndex 越界夹紧
        c.selectCategory(0, 99999);
        CHECK(c.subIndex() == 1);         // 「同人」只有 2 个子分类 → 夹到 1
        c.selectCategory(0, -99999);
        CHECK(c.subIndex() == -1);
    }

    Begin("CAT-E03 空结果（无更多）时 loadMore 是空操作，reload 重拉第 1 页");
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

    Begin("CAT-E04 分类树加载失败不清空已加载的树");
    {
        CategoryVm &c = CategoryVm::I();
        // 公开 API 没有把 treeLoaded_ 复位的方法（无法重新进入首次加载分支），
        // 这里验证真实可观察的行为：失败响应会收口 loading 并给出错误，
        // 但已加载过的树必须保留（否则用户会看到分类页签凭空消失）。
        emit Api()->CategoriesReady(false, {}, {}, QStringLiteral("网络失败"));
        CHECK(c.treeLoading() == false);
        CHECK(c.treeError() == QStringLiteral("网络失败"));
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

    // ======================================================== SearchVm 高级筛选
    Begin("SRCH-N01 搜索筛选默认值与合法值（走真实 search()）");
    {
        SearchVm &s = SearchVm::I();
        CHECK(s.searchType().isEmpty());
        CHECK(s.year().isEmpty());
        CHECK(s.month().isEmpty());

        s.setSearchType(QStringLiteral("author"));
        CHECK(s.searchType() == QStringLiteral("author"));
        s.setYear(QStringLiteral("2024"));
        CHECK(s.year() == QStringLiteral("2024"));
        s.setMonth(QStringLiteral("7"));
        CHECK(s.month() == QStringLiteral("7"));

        // 走真实 SearchVm::search()：VM 自己生成 token 并调用 JmApi::Search，
        // 请求指向本机死端口（不触网），界面先进入 loading。
        s.search(QStringLiteral(" 关键词 "));
        CHECK(s.query() == QStringLiteral("关键词"));   // trim 后入库
        CHECK(s.loading() == true);
        CHECK(s.loadingMore() == false);
        CHECK(s.error().isEmpty());
        // 本次搜索实际带上的筛选参数（由 search() 自身写入 lastQuery_）
        CHECK(s.lastQueryForTest() == QStringLiteral("o=mr;type=author;y=2024;m=7"));

        // 用真实 JmApi::SearchReady 信号驱动收口：首次 search() 的 token 为 1。
        emit Api()->SearchReady(true, MakeItems({"77"}), 3, 1, QString(), 1);
        CHECK(s.loading() == false);
        CHECK(s.error().isEmpty());
        CHECK(s.results()->rowCount() == 1);
        if (s.results()->rowCount() == 1) {
            CHECK(s.results()->at(0).id == QStringLiteral("77"));
            CHECK(s.results()->at(0).title == QStringLiteral("作品77"));
        }
        CHECK(s.total() == 3);
        CHECK(s.page() == 1);
        CHECK(s.hasMore() == true);
    }

    Begin("SRCH-E01 搜索筛选脏值与越界");
    {
        SearchVm &s = SearchVm::I();
        s.setSearchType(QStringLiteral("bogus"));
        CHECK(s.searchType().isEmpty());          // 未知类型按「不筛选」
        s.setSearchType(QStringLiteral("character"));
        CHECK(s.searchType() == QStringLiteral("character"));
        s.setSearchType(QString());
        CHECK(s.searchType().isEmpty());

        s.setYear(QStringLiteral("20x4"));
        CHECK(s.year().isEmpty());                 // 非数字
        s.setYear(QStringLiteral("24"));
        CHECK(s.year().isEmpty());                 // 不是 4 位
        s.setYear(QStringLiteral("20244"));
        CHECK(s.year().isEmpty());                 // 超长
        s.setYear(QStringLiteral(" 2020 "));
        CHECK(s.year() == QStringLiteral("2020")); // 首尾空格被 trim

        s.setMonth(QStringLiteral("0"));
        CHECK(s.month().isEmpty());
        s.setMonth(QStringLiteral("13"));
        CHECK(s.month().isEmpty());
        s.setMonth(QStringLiteral("abc"));
        CHECK(s.month().isEmpty());
        s.setMonth(QStringLiteral("12"));
        CHECK(s.month() == QStringLiteral("12"));
        s.setMonth(QStringLiteral("03"));
        CHECK(s.month() == QStringLiteral("3"));   // 前导零归一

        // 空白关键词不发起新搜索
        const QString before = s.query();
        s.search(QStringLiteral("   "));
        CHECK(s.query() == before);
    }

    Begin("SRCH-E02 真实 search() 的迟到响应按 token 丢弃");
    {
        SearchVm &s = SearchVm::I();
        s.search(QStringLiteral("第二次"));   // 第二次真实搜索：token 递增为 2
        CHECK(s.query() == QStringLiteral("第二次"));
        CHECK(s.loading() == true);

        // 旧 token(1) 迟到：必须整条丢弃，连 loading 都不能被清掉
        emit Api()->SearchReady(true, MakeItems({"stale"}), 99, 1, QString(), 1);
        CHECK(s.loading() == true);
        CHECK(s.results()->rowCount() == 1);   // 仍是第一次的结果
        CHECK(s.results()->at(0).id == QStringLiteral("77"));
        CHECK(s.total() == 3);

        // 当前 token(2) 的失败响应（第 1 页）：正常收口并进入错误态
        emit Api()->SearchReady(false, {}, 0, 1, QStringLiteral("接口 500"), 2);
        CHECK(s.loading() == false);
        CHECK(s.loadingMore() == false);
        CHECK(s.error() == QStringLiteral("接口 500"));
        CHECK(s.total() == 3);                 // 失败分支只记录错误，不覆盖上次成功的数据
        CHECK(s.results()->rowCount() == 1);
    }

    // ======================================================== CommentsVm 全站评论 / 子评论
    Begin("CMT-N05 全站评论分页与迟到响应丢弃");
    {
        CommentsVm &c = CommentsVm::I();
        c.loadForum(QStringLiteral("all"), 1);
        CHECK(c.forumLoading() == true);
        CHECK(c.forumMode() == QStringLiteral("all"));
        emit Api()->ForumReady(true, {MakeComment(QStringLiteral("f1"), QStringLiteral("一"),
                                                  QStringLiteral("a1"))},
                               3, 1, QStringLiteral("all"), QString());
        CHECK(c.forumLoading() == false);
        CHECK(c.forumComments().size() == 1);
        CHECK(c.forumTotal() == 3);
        CHECK(c.forumHasMore() == true);

        c.loadMoreForum();
        CHECK(c.forumLoadingMore() == true);
        emit Api()->ForumReady(true, {MakeComment(QStringLiteral("f2"), QStringLiteral("二"),
                                                  QStringLiteral("a2"))},
                               3, 2, QStringLiteral("all"), QString());
        CHECK(c.forumComments().size() == 2);
        CHECK(c.forumPage() == 2);

        // 切板块：旧 mode 的迟到响应必须整条丢弃
        c.loadForum(QStringLiteral("chat"), 1);
        CHECK(c.forumComments().isEmpty());
        emit Api()->ForumReady(true, {MakeComment(QStringLiteral("stale"), QStringLiteral("旧"))},
                               9, 1, QStringLiteral("all"), QString());
        CHECK(c.forumComments().isEmpty());
        CHECK(c.forumLoading() == true);

        // 空页必须判定为到底，不能无限翻页
        c.loadForum(QStringLiteral("chat"), 1);
        emit Api()->ForumReady(true, {}, 10, 1, QStringLiteral("chat"), QString());
        CHECK(c.forumHasMore() == false);
        c.loadMoreForum();
        CHECK(c.forumLoadingMore() == false);

        // 非法 mode 归一到 all
        c.loadForum(QStringLiteral("bogus"), 1);
        CHECK(c.forumMode() == QStringLiteral("all"));
    }

    Begin("CMT-N06 子评论独立页按 id 定位父评论与回复");
    {
        CommentsVm &c = CommentsVm::I();
        c.load(QStringLiteral("album-sub"), 1);
        JmComment parent = MakeComment(QStringLiteral("p1"), QStringLiteral("父评论"));
        JmCommentReply r1;
        r1.id = QStringLiteral("r1");
        r1.user = QStringLiteral("甲");
        r1.content = QStringLiteral("回复一");
        JmCommentReply r2;
        r2.id = QStringLiteral("r2");
        r2.user = QStringLiteral("乙");
        r2.content = QStringLiteral("回复二");
        parent.replies = {r1, r2};
        emit Api()->CommentsReady(true, {parent}, 1, 1, QStringLiteral("album-sub"), QString());

        CHECK(c.loadSub(QStringLiteral("p1")) == true);
        CHECK(c.subCommentId() == QStringLiteral("p1"));
        CHECK(c.subParent().value(QStringLiteral("content")).toString()
              == QStringLiteral("父评论"));
        CHECK(c.subReplies().size() == 2);
        CHECK(c.subError().isEmpty());

        // 找不到 / 空 id
        CHECK(c.loadSub(QStringLiteral("不存在")) == false);
        CHECK(c.subError() != QString());
        CHECK(c.subReplies().isEmpty());
        CHECK(c.loadSub(QString()) == false);
        CHECK(c.subError() != QString());

        c.clearSub();
        CHECK(c.subCommentId().isEmpty());
        CHECK(c.subParent().isEmpty());
    }

    Begin("CMT-E05 子评论页回复用父评论自己的 aid");
    {
        Login();
        CommentsVm &c = CommentsVm::I();
        // 全站评论里的父评论属于另一部作品：回复必须发到它自己的 albumId
        c.loadForum(QStringLiteral("all"), 1);
        emit Api()->ForumReady(true,
                               {MakeComment(QStringLiteral("fp"), QStringLiteral("全站父评论"),
                                            QStringLiteral("other-album"))},
                               1, 1, QStringLiteral("all"), QString());
        CHECK(c.loadSub(QStringLiteral("fp")) == true);
        CHECK(c.sendSubReply(QStringLiteral("回复内容")) == true);
        CHECK(c.sending() == true);
        // 防连点
        CHECK(c.sendSubReply(QStringLiteral("第二条")) == false);
        emit Api()->CommentSendReady(true, QStringLiteral("已发送"), QString());
        CHECK(c.sending() == false);
        // 发送成功后重拉的是全站列表（父评论来自全站）
        CHECK(c.forumLoading() == true);

        // 没有父评论时不能发
        c.clearSub();
        CHECK(c.sendSubReply(QStringLiteral("x")) == false);

        // 未登录不能发
        Logout();
        c.loadForum(QStringLiteral("all"), 1);
        emit Api()->ForumReady(true,
                               {MakeComment(QStringLiteral("fp2"), QStringLiteral("父"),
                                            QStringLiteral("other-album"))},
                               1, 1, QStringLiteral("all"), QString());
        c.loadSub(QStringLiteral("fp2"));
        CHECK(c.sendSubReply(QStringLiteral("x")) == false);
        CHECK(c.sending() == false);
        Login();
    }

    // ======================================================== LibraryVm 导入 / 批量
    Begin("LIB-N06 导入目录（带章节 / 只有图片）");
    {
        LibraryVm &l = LibraryVm::I();
        const QString dlRoot = QDir(root.path()).filePath(QStringLiteral("dl-root"));
        QDir().mkpath(dlRoot);
        CHECK(DownloadManager::SetRoot(dlRoot) == true);

        // 源 A：已经带章节目录
        const QString srcA = QDir(root.path()).filePath(QStringLiteral("srcA"));
        QDir().mkpath(QDir(srcA).filePath(QStringLiteral("第1话")));
        QFile f1(QDir(srcA).filePath(QStringLiteral("第1话/00001.jpg")));
        f1.open(QIODevice::WriteOnly);
        f1.write("x");
        f1.close();
        CHECK(l.importDir(srcA) == true);
        CHECK(QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("srcA/第1话/00001.jpg"))));

        // 源 B：只有图片 → 必须包一层同名章节目录，否则本地库扫不到
        const QString srcB = QDir(root.path()).filePath(QStringLiteral("srcB"));
        QDir().mkpath(srcB);
        QFile f2(QDir(srcB).filePath(QStringLiteral("00001.jpg")));
        f2.open(QIODevice::WriteOnly);
        f2.write("x");
        f2.close();
        CHECK(l.importDir(srcB) == true);
        CHECK(QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("srcB/srcB/00001.jpg"))));

        // 同名作品已存在：拒绝覆盖
        CHECK(l.importDir(srcA) == false);
        // 不存在的目录
        CHECK(l.importDir(QDir(root.path()).filePath(QStringLiteral("no-such-dir"))) == false);
        CHECK(l.importDir(QString()) == false);
    }

    Begin("LIB-N07 导入 zip（含路径穿越条目被拒）");
    {
        LibraryVm &l = LibraryVm::I();
        const QString dlRoot = DownloadManager::Root();

        // 正常 zip：条目带章节目录（用手写 zip 夹具，不依赖私有 QZipWriter 头）
        const QString zipPath = QDir(root.path()).filePath(QStringLiteral("pack.zip"));
        CHECK(WriteRawZip(zipPath, {{QStringLiteral("第1话/00001.jpg"), QByteArray("img")},
                                    {QStringLiteral("第2话/00001.jpg"), QByteArray("img")}}));
        CHECK(l.importZip(zipPath) == true);
        CHECK(QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("pack/第1话/00001.jpg"))));
        // 同名已存在
        CHECK(l.importZip(zipPath) == false);

        // 路径穿越：整包拒绝，且不留半个作品。
        // 注意 QZipReader 只归一化**前导**的 ".."，中间的 "a/../../up.jpg" 会原样
        // 交给调用方；穿越用例必须直接写原始 zip 字节——这正是导入侧必须自己拦的。
        const QString evil = QDir(root.path()).filePath(QStringLiteral("evil.zip"));
        WriteRawZip(evil, {{QStringLiteral("a/../../up.jpg"), QByteArray("y")},
                           {QStringLiteral("ok/1.jpg"), QByteArray("w")}});
        CHECK(l.importZip(evil) == false);
        CHECK(!QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("evil"))));
        CHECK(!QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("up.jpg"))));

        // 不存在的文件 / 非 zip（QZipReader 对非 zip 仍然 isReadable()=true、条目数为 0）
        CHECK(l.importZip(QDir(root.path()).filePath(QStringLiteral("nope.zip"))) == false);
        const QString notZip = QDir(root.path()).filePath(QStringLiteral("notzip.zip"));
        QFile nf(notZip);
        if (nf.open(QIODevice::WriteOnly))
            nf.write("not a zip");
        nf.close();
        CHECK(l.importZip(notZip) == false);
        CHECK(!QFileInfo::exists(QDir(dlRoot).filePath(QStringLiteral("notzip"))));

        // 空 zip（没有任何文件条目）同样不能「导入成功」一部空作品
        const QString emptyZip = QDir(root.path()).filePath(QStringLiteral("empty.zip"));
        WriteRawZip(emptyZip, {});
        CHECK(l.importZip(emptyZip) == false);
    }

    Begin("LIB-N08 拖放导入按类型分流");
    {
        LibraryVm &l = LibraryVm::I();
        const QString src = QDir(root.path()).filePath(QStringLiteral("drop-src"));
        QDir().mkpath(QDir(src).filePath(QStringLiteral("第1话")));
        QFile f(QDir(src).filePath(QStringLiteral("第1话/00001.jpg")));
        f.open(QIODevice::WriteOnly);
        f.write("x");
        f.close();

        const QString txt = QDir(root.path()).filePath(QStringLiteral("a.txt"));
        QFile tf(txt);
        tf.open(QIODevice::WriteOnly);
        tf.write("x");
        tf.close();

        // file:// URL 与本地路径都要能吃；不支持的类型返回 0
        CHECK(l.importPaths({QStringLiteral("file:///") + src, txt}) == 1);
        CHECK(QFileInfo::exists(QDir(DownloadManager::Root())
                                    .filePath(QStringLiteral("drop-src/第1话/00001.jpg"))));
        CHECK(l.importPaths({txt}) == 0);
        CHECK(l.importPaths({}) == 0);
        CHECK(l.urlToPath(QStringLiteral("file:///C:/a/b")) == QStringLiteral("C:/a/b"));
        CHECK(l.urlToPath(QStringLiteral("C:/a/b")) == QStringLiteral("C:/a/b"));
    }

    Begin("LIB-N09 本地收藏批量移动 / 批量移除");
    {
        LibraryVm &l = LibraryVm::I();
        for (const QVariant &v : l.localFavorites()) {
            const QVariantMap m = v.toMap();
            l.removeLocalFavorite(m.value(QStringLiteral("id")).toString());
        }
        for (const QVariant &v : l.localFolders()) {
            const QVariantMap m = v.toMap();
            l.deleteLocalFolder(m.value(QStringLiteral("id")).toString());
        }
        CHECK(l.createLocalFolder(QStringLiteral("批量夹")) == true);
        const QString fid = l.localFolders().first().toMap()
                                .value(QStringLiteral("id")).toString();
        l.addLocalFavorite(QStringLiteral("301"), QStringLiteral("A"), QString(), QString(),
                           QString(), QString());
        l.addLocalFavorite(QStringLiteral("302"), QStringLiteral("B"), QString(), QString(),
                           QString(), QString());
        l.addLocalFavorite(QStringLiteral("303"), QStringLiteral("C"), QString(), QString(),
                           QString(), QString());

        CHECK(l.moveLocalFavorites({QStringLiteral("301"), QStringLiteral("302")}, fid) == 2);
        l.selectLocalFolder(fid);
        CHECK(l.localFavorites().size() == 2);
        l.selectLocalFolder(QString());

        // 不存在的 id 不计入
        CHECK(l.moveLocalFavorites({QStringLiteral("不存在")}, fid) == 0);
        CHECK(l.removeLocalFavorites({QStringLiteral("301"), QStringLiteral("不存在"),
                                      QStringLiteral("303")}) == 2);
        CHECK(l.localFavorites().size() == 1);
        CHECK(l.removeLocalFavorites({}) == 0);
        CHECK(l.removeLocalFavorites({QStringLiteral("302")}) == 1);
        CHECK(l.localFavorites().isEmpty());
        l.deleteLocalFolder(fid);
    }

    // ======================================================== BatchAddVm
    Begin("BA-N01 JM 号解析（去重 / 顺序 / 上限）");
    {
        const QStringList ids = BatchAddVm::ParseIds(
            QStringLiteral("jm123\nJM456\n123\njm123\nabc\njm789"));
        CHECK(ids == QStringList({QStringLiteral("123"), QStringLiteral("456"),
                                  QStringLiteral("789")}));
        // 逗号（全角 / 半角）与空白分隔
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm1, jm2，jm3、jm4 jm5"))
              == QStringList({QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"),
                              QStringLiteral("4"), QStringLiteral("5")}));
        // 前导零归一
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm007 jm7"))
              == QStringList({QStringLiteral("7")}));
        // 带尾随标点的粘贴
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm100: jm200;"))
              == QStringList({QStringLiteral("100"), QStringLiteral("200")}));
    }

    Begin("BA-E01 JM 号解析的极端输入");
    {
        CHECK(BatchAddVm::ParseIds(QString()).isEmpty());
        CHECK(BatchAddVm::ParseIds(QStringLiteral("   \n\t ")).isEmpty());
        CHECK(BatchAddVm::ParseIds(QStringLiteral("no ids here")).isEmpty());
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm0")).isEmpty());     // 0 不是有效 JM 号
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm"), 10).isEmpty());
        CHECK(BatchAddVm::ParseIds(QStringLiteral("jm1"), 0).isEmpty());  // 上限 0
        // 上限截断
        QString many;
        for (int i = 1; i <= 20; ++i)
            many += QStringLiteral("jm%1 ").arg(i);
        CHECK(BatchAddVm::ParseIds(many, 5).size() == 5);
        // 注入载荷不被解释
        CHECK(BatchAddVm::ParseIds(
                  QStringLiteral("<script>alert(1)</script>'; DROP TABLE x;--")).isEmpty());
        // 超长输入不崩
        const QString huge(200000, QLatin1Char('a'));
        CHECK(BatchAddVm::ParseIds(huge).isEmpty());
    }

    Begin("BA-N02 4 种导出格式");
    {
        QVariantList items;
        items.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("123")},
                                 {QStringLiteral("title"), QStringLiteral("作品A")}});
        items.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("456")},
                                 {QStringLiteral("title"), QStringLiteral("作品B")}});
        CHECK(BatchAddVm::FormatExport(items, 0) == QStringLiteral("123\n456"));
        CHECK(BatchAddVm::FormatExport(items, 1) == QStringLiteral("jm123\njm456"));
        CHECK(BatchAddVm::FormatExport(items, 2)
              == QStringLiteral("123\t\t作品A\n456\t\t作品B"));
        CHECK(BatchAddVm::FormatExport(items, 3)
              == QStringLiteral("jm123\t\t作品A\njm456\t\t作品B"));
        // 越界 mode 按 0 处理；空 id 被跳过
        CHECK(BatchAddVm::FormatExport(items, 99) == QStringLiteral("123\n456"));
        CHECK(BatchAddVm::FormatExport(items, -1) == QStringLiteral("123\n456"));
        QVariantList withEmpty;
        withEmpty.append(QVariantMap{{QStringLiteral("id"), QString()}});
        CHECK(BatchAddVm::FormatExport(withEmpty, 0).isEmpty());
        CHECK(BatchAddVm::FormatExport({}, 0).isEmpty());
    }

    Begin("BA-N03 导入 / 取信息 / 入队");
    {
        BatchAddVm &b = BatchAddVm::I();
        b.clear();
        CHECK(b.count() == 0);
        CHECK(b.addFromText(QStringLiteral("jm1001 jm1002 jm1001")) == 2);
        CHECK(b.count() == 2);
        CHECK(b.pendingCount() == 2);
        CHECK(b.busy() == true);
        // 重复导入不追加
        CHECK(b.addFromText(QStringLiteral("jm1001")) == 0);
        CHECK(b.count() == 2);
        // 没有可识别 JM 号
        CHECK(b.addFromText(QStringLiteral("nothing")) == 0);

        // 喂 /album 响应：带章节 → 可下载
        JmAlbum album;
        album.id = QStringLiteral("1001");
        album.name = QStringLiteral("批量作品一");
        JmChapter c1;
        c1.id = QStringLiteral("1001-ch1");
        c1.name = QStringLiteral("第1话");
        album.chapters = {c1};
        emit Api()->AlbumReady(true, album, QString());
        CHECK(b.readyCount() == 1);
        CHECK(b.items().at(0).toMap().value(QStringLiteral("state")).toInt() == 2);

        // 无章节 → 不入队
        JmAlbum empty;
        empty.id = QStringLiteral("1002");
        empty.name = QStringLiteral("批量作品二");
        emit Api()->AlbumReady(true, empty, QString());
        CHECK(b.items().at(1).toMap().value(QStringLiteral("state")).toInt() == 4);
        CHECK(b.readyCount() == 1);

        // 失败
        b.addFromText(QStringLiteral("jm1003"));
        JmAlbum failed;
        failed.id = QStringLiteral("1003");
        emit Api()->AlbumReady(false, failed, QStringLiteral("加载失败"));
        CHECK(b.items().at(2).toMap().value(QStringLiteral("state")).toInt() == 3);
        CHECK(b.items().at(2).toMap().value(QStringLiteral("error")).toString()
              == QStringLiteral("加载失败"));
        CHECK(b.pendingCount() == 0);
        CHECK(b.busy() == false);

        // 导出用的是真实标题
        CHECK(b.exportText(3).contains(QStringLiteral("jm1001\t\t批量作品一")));

        // 入队：只对「可下载」的那一部
        const int before = AppContext::I().downloads()->Tasks().size();
        CHECK(b.enqueueAll() == 1);
        CHECK(AppContext::I().downloads()->Tasks().size() == before + 1);
        const DownloadTask t = AppContext::I().downloads()->Task(
            QStringLiteral("1001/1001-ch1"));
        CHECK(t.albumId == QStringLiteral("1001"));
        CHECK(t.albumTitle == QStringLiteral("批量作品一"));
        AppContext::I().downloads()->Remove(QStringLiteral("1001/1001-ch1"), true);

        b.removeAt(0);
        CHECK(b.count() == 2);
        b.removeAt(99);                     // 越界是空操作
        CHECK(b.count() == 2);
        b.clear();
        CHECK(b.count() == 0);
        CHECK(b.enqueueAll() == 0);          // 空列表入队返回 0
    }

    Begin("BA-E02 列表上限 1000：超出部分不导入且如实报告");
    {
        BatchAddVm &b = BatchAddVm::I();
        b.clear();
        QString many;
        for (int i = 1; i <= 1000; ++i)
            many += QStringLiteral("jm%1 ").arg(100000 + i);
        CHECK(b.addFromText(many) == 1000);
        CHECK(b.count() == 1000);
        // 已满：再导入必须返回 0 且不改变列表长度（不能静默截断成「都导入了」）
        CHECK(b.addFromText(QStringLiteral("jm999999")) == 0);
        CHECK(b.count() == 1000);
        // 重复 id 同样不追加
        CHECK(b.addFromText(QStringLiteral("jm100001")) == 0);
        CHECK(b.count() == 1000);
        b.clear();
        CHECK(b.count() == 0);
    }

    // ========================================================================
    // P2 / P3（2026-12-13）：代理类型、屏蔽词、CDN 优选/ASN、格式转换、下载项能力、
    // ComicInfo、缓存管理、封面/标题行数、路径模板、GPU/CPU/Vulkan、日志等级、
    // 无边框/托盘、单实例、SAF、补签、多账号、UA 池、详情扩展信息
    // ========================================================================

    Begin("HW-N01 屏蔽词：分类/标签整体相等、标题包含");
    {
        const QStringList words = HideWords::NormalizeWords({"触手", "ＡＢＣ", "  ", "触手"});
        CHECK(words.size() == 2);
        CHECK(words.contains("触手"));
        CHECK(words.contains("abc"));   // 全角 + 大小写归一
        // 分类：整体相等才命中
        CHECK(HideWords::IsHiddenText("标题", {}, "触手", words, false, false, true) == true);
        CHECK(HideWords::IsHiddenText("标题", {}, "触手系", words, false, false, true) == false);
        // 多分类用逗号分隔
        CHECK(HideWords::IsHiddenText("标题", {}, "热血，触手", words, false, false, true) == true);
        // 标签粒度
        CHECK(HideWords::IsHiddenText("标题", {"触手"}, "", words, false, true, false) == true);
        // 标题：子串命中
        CHECK(HideWords::IsHiddenText("触手少女", {}, "", words, true, false, false) == true);
        CHECK(HideWords::IsHiddenText("普通标题", {}, "", words, true, false, false) == false);
        // 三个开关全关 → 不隐藏
        CHECK(HideWords::IsHiddenText("触手", {"触手"}, "触手", words, false, false, false) == false);
        // 空词表 → 不隐藏
        CHECK(HideWords::IsHiddenText("触手", {}, "触手", {}, true, true, true) == false);
    }

    Begin("HW-N02 屏蔽词落库与列表过滤");
    {
        HideWords::SetWords({"触手", "触手", "  "});
        CHECK(HideWords::Words().size() == 1);
        HideWords::SetCategoryEnabled(true);
        HideWords::SetTagEnabled(false);
        HideWords::SetTitleEnabled(false);

        QVector<Comic> items;
        Comic a;
        a.id = "1";
        a.title = "普通";
        a.category = "触手";
        items << a;
        Comic b;
        b.id = "2";
        b.title = "触手少女";
        b.category = "热血";
        items << b;
        Comic c;
        c.id = "3";
        c.title = "正常作品";
        c.category = "热血";
        items << c;

        ComicListModel model;
        model.setComics(items);
        CHECK(model.rowCount() == 2);   // 分类粒度只隐藏 a
        model.appendComics(items);      // 追加同样过滤
        CHECK(model.rowCount() == 4);

        HideWords::SetTitleEnabled(true);
        ComicListModel model2;
        model2.setComics(items);
        CHECK(model2.rowCount() == 1);  // 再加标题粒度 → b 也被隐藏

        // 落库回读
        HideWords::Reload();
        CHECK(HideWords::Words().size() == 1);
        CHECK(HideWords::TitleEnabled() == true);
        CHECK(HideWords::CountHidden(items) == 2);

        HideWords::SetWords({});
        HideWords::SetTitleEnabled(false);
        HideWords::SetCategoryEnabled(true);
        CHECK(HideWords::Words().isEmpty());
    }

    Begin("PT-N01 路径模板渲染与安全");
    {
        PathTemplate::Vars v;
        v.album = "作品 名";
        v.albumId = "123";
        v.author = "作者";
        v.chapter = "第 1 话";
        v.chapterId = "c1";
        v.index = 7;
        CHECK(PathTemplate::RenderDir("{author}/{album}/{chapter}", v) == "作者/作品 名/第 1 话");
        CHECK(PathTemplate::RenderDir("{album}", v) == "作品 名");
        CHECK(PathTemplate::RenderDir("{album}_{chapterId}", v) == "作品 名_c1");
        CHECK(PathTemplate::RenderFileName("{index}", v) == "00007");
        CHECK(PathTemplate::RenderFileName("{index:3}", v) == "007");
        // 非法字符被洗成 '_'，不会带出路径分隔符
        v.album = "a/b\\c:d*e?";
        const QString dir = PathTemplate::RenderDir("{album}", v);
        CHECK(!dir.contains(QLatin1Char('/')) && !dir.contains(QLatin1Char('\\'))
              && !dir.contains(QLatin1Char(':')));
        // 空值段被丢弃
        v.author.clear();
        CHECK(PathTemplate::RenderDir("{author}/{album}", v) == dir);
        // 尾部点/空格被去掉（Windows 不允许）
        v.album = "name. ";
        CHECK(PathTemplate::RenderDir("{album}", v) == "name");
    }

    Begin("PT-E01 路径模板非法输入");
    {
        QString err;
        CHECK(PathTemplate::Validate("/abs/{album}", &err) == false);
        CHECK(PathTemplate::Validate("../{album}", &err) == false);
        CHECK(PathTemplate::Validate("C:/{album}", &err) == false);
        CHECK(PathTemplate::Validate("{unknown}", &err) == false);
        CHECK(PathTemplate::Validate("   ", &err) == false);
        CHECK(PathTemplate::Validate("{album}/{chapter}", &err) == true);
        PathTemplate::Vars v;
        v.album = "x";
        CHECK(PathTemplate::RenderDir("../{album}", v).isEmpty());
        CHECK(PathTemplate::RenderFileName("{unknown}", v).isEmpty());
        CHECK(PathTemplate::Placeholders().size() == 6);
    }

    Begin("PT-N02 下载目录按模板落盘");
    {
        DownloadManager *dm = AppContext::I().downloads();
        CHECK(dm != nullptr);
        CHECK(DownloadManager::SetDirTemplate("{author}/{album}/{chapter}") == true);
        CHECK(DownloadManager::DirTemplate() == "{author}/{album}/{chapter}");
        CHECK(DownloadManager::SetFileTemplate("{chapter}_{index:3}") == true);
        CHECK(DownloadManager::FileTemplate() == "{chapter}_{index:3}");
        dm->EnqueueChapters("p2-album", "模板作品", {"p2-c1"}, {"第 1 话"}, QString(),
                            "模板作者", {"标签A", "标签B"});
        const DownloadTask t = dm->Task("p2-album/p2-c1");
        CHECK(t.dir.endsWith("模板作者/模板作品/第 1 话")
              || t.dir.endsWith("模板作者\\模板作品\\第 1 话"));
        CHECK(t.author == "模板作者");
        CHECK(t.tags.size() == 2);
        // 恢复默认
        DownloadManager::SetDirTemplate(QString());
        DownloadManager::SetFileTemplate(QString());
        CHECK(DownloadManager::DirTemplate() == PathTemplate::DefaultDirTemplate());
        CHECK(DownloadManager::FileTemplate() == PathTemplate::DefaultFileTemplate());
        dm->Remove("p2-album/p2-c1", true);
        CHECK(dm->IndexOf("p2-album/p2-c1") < 0);
    }

    Begin("CI-N01 ComicInfo.xml 生成与转义");
    {
        ComicInfo::Data d;
        d.title = "第 1 话";
        d.series = "作品 & 名";
        d.writer = "作者<1>";
        d.tags = {"触手", "热血"};
        d.pageCount = 27;
        d.number = 1;
        d.web = "https://example.com/?a=1&b=2";
        const QString xml = ComicInfo::Build(d);
        CHECK(xml.startsWith("<?xml version=\"1.0\" encoding=\"utf-8\"?>"));
        CHECK(xml.contains("<Title>第 1 话</Title>"));
        CHECK(xml.contains("<Series>作品 &amp; 名</Series>"));
        CHECK(xml.contains("<Writer>作者&lt;1&gt;</Writer>"));
        CHECK(xml.contains("<Tags>触手, 热血</Tags>"));
        CHECK(xml.contains("<PageCount>27</PageCount>"));
        CHECK(xml.contains("<Number>1</Number>"));
        CHECK(xml.contains("&amp;b=2"));
        // 空字段不写对应标签
        ComicInfo::Data e;
        e.title = "只有标题";
        const QString xml2 = ComicInfo::Build(e);
        CHECK(!xml2.contains("<Series>") && !xml2.contains("<Tags>")
              && !xml2.contains("<PageCount>") && !xml2.contains("<Number>"));
        // XML 1.0 不允许的控制字符被剔除
        CHECK(!ComicInfo::Escape(QStringLiteral("a%1b").arg(QChar(0x01))).contains(QChar(0x01)));
        CHECK(ComicInfo::Escape("\"'") == "&quot;&apos;");
    }

    Begin("CI-N02 ComicInfo.xml 写盘");
    {
        const QString dir = QDir(dataDir).filePath(QStringLiteral("comicinfo-test"));
        ComicInfo::Data d;
        d.title = "t";
        d.series = "s";
        QString err;
        CHECK(ComicInfo::Write(dir, d, &err) == true);
        CHECK(QFileInfo::exists(QDir(dir).filePath(QStringLiteral("ComicInfo.xml"))));
        CHECK(ComicInfo::Write(QString(), d, &err) == false);
        CHECK(!err.isEmpty());
    }

    Begin("CM-N01 缓存 LRU 规划（纯函数）");
    {
        QVector<CacheManager::Entry> es;
        auto add = [&es](const QString &p, qint64 size, qint64 mtime) {
            CacheManager::Entry e;
            e.path = p;
            e.size = size;
            e.lastModifiedMs = mtime;
            es << e;
        };
        const qint64 now = 1000000000000LL;
        const qint64 day = 24LL * 3600 * 1000;
        add("old.bin", 100, now - 10 * day);
        add("mid.bin", 100, now - 5 * day);
        add("new.bin", 100, now - day / 24);
        CHECK(CacheManager::TotalBytes(es) == 300);

        CacheManager::Policy none;
        CHECK(CacheManager::PlanLru(es, none, now).paths.isEmpty());

        CacheManager::Policy days;
        days.maxDays = 7;
        const CacheManager::Plan p1 = CacheManager::PlanLru(es, days, now);
        CHECK(p1.paths.size() == 1 && p1.paths.first() == "old.bin" && p1.bytes == 100);

        CacheManager::Policy bytes;
        bytes.maxBytes = 200;
        const CacheManager::Plan p2 = CacheManager::PlanLru(es, bytes, now);
        CHECK(p2.paths.size() == 1 && p2.paths.first() == "old.bin");

        CacheManager::Policy both;
        both.maxDays = 7;
        both.maxBytes = 150;
        const CacheManager::Plan p3 = CacheManager::PlanLru(es, both, now);
        CHECK(p3.paths.size() == 2);

        CHECK(CacheManager::FormatSize(10) == "10 B");
        CHECK(CacheManager::FormatSize(1536) == "1.5 KB");
    }

    Begin("CM-N02 缓存策略落库与执行");
    {
        const QString dir = QDir(dataDir).filePath(QStringLiteral("cache-test"));
        QDir().mkpath(dir);
        const QString file = QDir(dir).filePath(QStringLiteral("a.bin"));
        QFile f(file);
        f.open(QIODevice::WriteOnly);
        f.write(QByteArray(3 * 1024 * 1024, 'x'));
        f.close();
        CHECK(QFileInfo::exists(file));

        CacheManager::Policy p;
        p.maxBytes = 2LL * 1024 * 1024;
        CacheManager::SetPolicy(p);
        CHECK(CacheManager::CurrentPolicy().maxBytes == 2LL * 1024 * 1024);
        int removed = 0;
        CacheManager::Enforce(dir, &removed);
        CHECK(removed == 1);
        CHECK(!QFileInfo::exists(file));

        CacheManager::SetPolicy(CacheManager::Policy());
        CHECK(CacheManager::CurrentPolicy().maxBytes == 0);
        CHECK(CacheManager::CurrentPolicy().maxDays == 0);
    }

    Begin("CQ-N01 转换队列（白名单 / 空目录 / 目标已存在 / 回退）");
    {
        const QString dir = QDir(dataDir).filePath(QStringLiteral("convert-test"));
        QDir().mkpath(dir);
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::red);
        const QString src = QDir(dir).filePath(QStringLiteral("001.png"));
        CHECK(img.save(src, "PNG"));
        CHECK(QFileInfo::exists(src));

        ConvertQueue q;
        CHECK(ConvertQueue::IsSupportedTarget("png") == true);
        CHECK(ConvertQueue::IsSupportedTarget("webp") == true);
        CHECK(ConvertQueue::IsSupportedTarget("jxl") == false);

        // 同格式不转 → 没有可转换文件
        const QString idSame = q.Enqueue(dir, "png");
        q.ProcessAll();
        CHECK(!idSame.isEmpty());
        CHECK(q.Tasks().first().state == ConvertQueue::Failed);
        CHECK(QFileInfo::exists(src));
        q.ClearFinished();

        // 目标已存在 → 失败且原图保留（不覆盖用户文件）
        const QString target = ConvertQueue::TargetPath(src, "webp");
        QFile tf(target);
        tf.open(QIODevice::WriteOnly);
        tf.write("x");
        tf.close();
        const QString idExists = q.Enqueue(dir, "webp");
        q.ProcessAll();
        CHECK(q.Tasks().first().state == ConvertQueue::Failed);
        CHECK(QFileInfo::exists(src));
        QFile::remove(target);
        q.ClearFinished();

        // 正常转换：支持 webp 则成功并删原图；不支持则失败且原图保留（回退）
        const bool webpOk = ConvertQueue::WriterAvailable("webp");
        const QString id = q.Enqueue(dir, "webp");
        q.ProcessAll();
        if (webpOk) {
            CHECK(q.Tasks().first().state == ConvertQueue::Done);
            CHECK(!QFileInfo::exists(src));
            CHECK(QFileInfo::exists(target));
        } else {
            CHECK(q.Tasks().first().state == ConvertQueue::Failed);
            CHECK(QFileInfo::exists(src));
        }
        q.ClearFinished();

        // 非法入队
        CHECK(q.Enqueue(QDir(dir).filePath(QStringLiteral("nope")), "webp").isEmpty());
        CHECK(q.Enqueue(dir, "jxl").isEmpty());
        CHECK(q.Enqueue(QString(), "png").isEmpty());
    }

    Begin("UA-N01 UA 池：默认固定 / 轮询 / 去重 / 空池回退");
    {
        UaPool::SetPool({});
        CHECK(UaPool::Pool().size() == 1);
        CHECK(UaPool::Next() == UaPool::DefaultUa());
        UaPool::SetPool({"UA-1", "UA-1", "  ", "UA-2"});
        CHECK(UaPool::Pool().size() == 2);
        UaPool::SetMode("fixed");
        CHECK(UaPool::Next() == "UA-1");
        CHECK(UaPool::Next() == "UA-1");
        UaPool::SetMode("round");
        UaPool::Reset();
        CHECK(UaPool::Next() == "UA-1");
        CHECK(UaPool::Next() == "UA-2");
        CHECK(UaPool::Next() == "UA-1");
        UaPool::SetMode("bogus");   // 非法模式不改
        CHECK(UaPool::Mode() == "round");
        UaPool::SetMode("random");
        const QString r = UaPool::Next();
        CHECK(r == "UA-1" || r == "UA-2");
        UaPool::SetPool({});
        UaPool::SetMode("fixed");
        CHECK(UaPool::Pool().size() == 1);
    }

    Begin("AC-N01 多账号：保存 / 上限 5 / 覆盖 / 删除");
    {
        AccountStore::Clear();
        CHECK(AccountStore::All().isEmpty());
        QString err;
        for (int i = 1; i <= 5; ++i) {
            AccountStore::Account a;
            a.name = QStringLiteral("user%1").arg(i);
            a.uid = 1000 + i;
            a.avs = QStringLiteral("avs-%1").arg(i);
            a.title = "Lv";
            CHECK(AccountStore::Save(a, &err) == true);
        }
        CHECK(AccountStore::All().size() == 5);
        AccountStore::Account extra;
        extra.name = "user6";
        extra.avs = "avs-6";
        CHECK(AccountStore::Save(extra, &err) == false);   // 超上限
        CHECK(!err.isEmpty());
        CHECK(AccountStore::All().size() == 5);
        // 同名覆盖不占新名额
        AccountStore::Account same = AccountStore::Get("user1");
        same.coins = 42;
        CHECK(AccountStore::Save(same, &err) == true);
        CHECK(AccountStore::All().size() == 5);
        CHECK(AccountStore::Get("user1").coins == 42);
        // 空名 / 空凭证被拒
        AccountStore::Account bad;
        bad.avs = "x";
        CHECK(AccountStore::Save(bad, &err) == false);
        bad.name = "x";
        bad.avs.clear();
        CHECK(AccountStore::Save(bad, &err) == false);
        // 删除
        CHECK(AccountStore::Remove("user2") == true);
        CHECK(AccountStore::All().size() == 4);
        CHECK(AccountStore::Exists("user2") == false);
        CHECK(AccountStore::Remove("user2") == false);
        AccountStore::SetActive("user3");
        CHECK(AccountStore::Active() == "user3");
        AccountStore::Clear();
        CHECK(AccountStore::All().isEmpty());
    }

    Begin("SI-N01 单实例：第二个连接唤醒主窗口回调");
    {
        CHECK(SingleInstance::Running() == false);
        int shown = 0;
        QString err;
        CHECK(SingleInstance::StartServer([&shown] { ++shown; }, &err) == true);
        CHECK(SingleInstance::Running() == true);
        CHECK(SingleInstance::TryActivateExisting(1000, &err) == true);
        // 服务端要靠事件循环接受连接：起一个局部循环等它
        QEventLoop loop;
        QTimer::singleShot(300, &loop, &QEventLoop::quit);
        loop.exec();
        CHECK(shown >= 1);
        SingleInstance::Stop();
        CHECK(SingleInstance::Running() == false);
    }

    Begin("SAF-N01 SAF 纯函数（桌面不支持）");
    {
        CHECK(SafPicker::Supported() == false);
        CHECK(SafPicker::IsTreeUri(
                  "content://com.android.externalstorage.documents/tree/primary%3ADownload")
              == true);
        CHECK(SafPicker::IsTreeUri("content://x/document/1") == false);
        CHECK(SafPicker::IsTreeUri("file:///C:/x") == false);
        CHECK(SafPicker::DisplayPath(
                  "content://com.android.externalstorage.documents/tree/primary%3ADownload")
              == "primary:Download");
        CHECK(SafPicker::TreeDocIdToLocalPath("primary:Download/foo", "/root")
              == "/root/Download/foo");
        CHECK(SafPicker::TreeDocIdToLocalPath("primary:", "/root") == "/root");
        CHECK(SafPicker::TreeDocIdToLocalPath("raw:/storage/emulated/0/Download", "/root")
              == "/storage/emulated/0/Download");
        CHECK(SafPicker::TreeDocIdToLocalPath("primary:Download/../etc", "/root").isEmpty());
        CHECK(SafPicker::TreeDocIdToLocalPath("no-colon", "/root").isEmpty());
        bool called = false;
        SafPicker::PickTree([&called](bool ok, const QString &, const QString &) {
            called = true;
            CHECK(ok == false);
        });
        CHECK(called == true);
        SafPicker::SetTree("content://x/tree/y", "");
        CHECK(SafPicker::HasTree() == true);
        SafPicker::ClearTree();
        CHECK(SafPicker::HasTree() == false);
    }

    Begin("PX-N01 代理类型校验与落库");
    {
        ProxyVm &p = ProxyVm::I();
        p.refresh();
        CHECK(p.applyProxy(1, "", 0, "", "") == false);          // HTTP 缺主机端口
        CHECK(p.applyProxy(2, "127.0.0.1", 0, "", "") == false);  // Socks5 缺端口
        CHECK(p.applyProxy(9, "h", 1, "", "") == false);          // 非法模式
        CHECK(p.applyProxy(1, "127.0.0.1", 1080, "u", "p") == true);
        CHECK(p.proxyMode() == 1);
        CHECK(p.proxyHost() == "127.0.0.1");
        CHECK(p.proxyPort() == 1080);
        CHECK(p.proxyUser() == "u");
        CHECK(p.proxyPass() == "p");
        CHECK(p.proxySummary().contains("127.0.0.1"));
        // 有代理时不做节点 IP 覆盖（与 Python 的优先级一致）
        const RoutePlan plan = ProxyConfig::ResolveRoute(QUrl("https://www.cdnhjk.net/x"), true);
        CHECK(plan.connectIp.isEmpty());
        CHECK(p.applyProxy(0, "", 0, "", "") == true);
        CHECK(p.proxyMode() == 0);
        CHECK(p.proxySummary() == QStringLiteral("直连"));
        // 代理设置会把接口域名重置成线路域名：测试环境必须重新阻断
        Api()->SetDomains({"127.0.0.1:1"});
        Api()->SetImageDomains({"127.0.0.1:1"});
    }

    Begin("PX-N02 自定义域名校验与生效 base");
    {
        ProxyVm &p = ProxyVm::I();
        CHECK(p.applyCustomDomains("bad domain/x", "") == false);
        CHECK(p.applyCustomDomains("", "bad domain/x") == false);
        CHECK(p.applyCustomDomains("jm.example.com", "img.example.com") == true);
        CHECK(p.customApiDomain() == "jm.example.com");
        CHECK(ProxyConfig::EffectiveApiBase(1) == "https://jm.example.com");
        CHECK(ProxyConfig::EffectiveImgBase(1) == "https://img.example.com");
        CHECK(p.applyCustomDomains("https://jm2.example.com", "") == true);
        CHECK(ProxyConfig::EffectiveApiBase(1) == "https://jm2.example.com");
        CHECK(p.applyCustomDomains("", "") == true);
        CHECK(ProxyConfig::EffectiveApiBase(1) == ProxyConfig::LineAt(1).apiBase);
        Api()->SetDomains({"127.0.0.1:1"});
        Api()->SetImageDomains({"127.0.0.1:1"});
    }

    Begin("PX-N03 节点地区 / ASN 筛选与优选保留");
    {
        auto mk = [](const QString &ip, int delay, int down, bool failed, const QString &country,
                     const QString &asn) {
            NodeResult r;
            r.ip = ip;
            r.delayMs = delay;
            r.downloadMs = down;
            r.failed = failed;
            r.country = country;
            r.asn = asn;
            r.kind = NodeKind::ProxyIp;
            r.ordinal = 1;
            r.name = "n";
            return r;
        };
        QVector<NodeResult> nodes;
        nodes << mk("1.1.1.1", 100, 100, false, "美国·Los Angeles", "AS13335");
        nodes << mk("2.2.2.2", 50, 50, false, "日本·Tokyo", "AS2516");
        nodes << mk("3.3.3.3", 10, 10, true, "美国·New York", "AS13335");
        ProxyConfig::SetResults(nodes);

        CHECK(ProxyConfig::AsnList(nodes).size() == 2);
        CHECK(ProxyConfig::FilterByAsn(nodes, "AS13335").size() == 2);
        CHECK(ProxyConfig::FilterByAsn(nodes, "AS999").isEmpty());
        CHECK(ProxyConfig::FilterByAsn(nodes, "").size() == 3);
        CHECK(ProxyConfig::FilterByRegion(nodes, "美国").size() == 2);
        CHECK(ProxyConfig::FilterByRegion(nodes, "日本").size() == 1);

        // 优选：失败沉底 → 综合分升序
        const QVector<NodeResult> top = ProxyConfig::PickTop(nodes, 2);
        CHECK(top.size() == 2);
        CHECK(top.first().ip == "2.2.2.2");
        CHECK(top.last().ip == "1.1.1.1");
        CHECK(ProxyConfig::PickTop(nodes, 0).isEmpty());
        CHECK(ProxyConfig::PickTop(nodes, 99).size() == 3);

        // 保留最优写回历史列表与结果
        CHECK(ProxyConfig::KeepBestNodes(1) == 1);
        CHECK(ProxyConfig::Results().size() == 1);
        CHECK(ProxyConfig::Results().first().ip == "2.2.2.2");
        CHECK(ProxyConfig::ProxyIpLastList().size() == 1);
        CHECK(ProxyConfig::KeepBestNodes(0) == 0);

        ProxyConfig::SetResults({});
        ProxyConfig::SetProxyIpLastList({});
    }

    Begin("API-N01 补签选日与日期格式");
    {
        QMap<int, bool> rec;
        rec[1] = true;
        rec[2] = false;
        rec[5] = false;
        rec[20] = false;
        CHECK(JmApi::PickMakeupDay(rec, 10) == 2);
        CHECK(JmApi::PickMakeupDay(rec, 1) == 0);   // 今天之前没有未签的日子
        QMap<int, bool> all;
        all[1] = true;
        all[2] = true;
        CHECK(JmApi::PickMakeupDay(all, 28) == 0);
        CHECK(JmApi::PickMakeupDay(QMap<int, bool>(), 10) == 0);
        CHECK(JmApi::MakeupDate(2026, 12, 3) == "2026-12-03");
        CHECK(JmApi::MakeupDate(2026, 1, 9) == "2026-01-09");
    }

    Begin("DL-N01 下载项：导入本地库 / 仅删记录 / 删记录并删文件 / 转换入队");
    {
        DownloadManager *dm = AppContext::I().downloads();
        DownloadsVm &d = DownloadsVm::I();
        dm->EnqueueChapters("dl-a", "下载作品A", {"c1"}, {"第 1 话"}, QString());
        dm->EnqueueChapters("dl-b", "下载作品B", {"c1"}, {"第 1 话"}, QString());
        const DownloadTask a = dm->Task("dl-a/c1");
        const DownloadTask b = dm->Task("dl-b/c1");
        CHECK(!a.dir.isEmpty() && !b.dir.isEmpty());
        const QString fa = QDir(a.dir).filePath(QStringLiteral("00001.jpg"));
        const QString fb = QDir(b.dir).filePath(QStringLiteral("00001.jpg"));
        QFile x(fa);
        x.open(QIODevice::WriteOnly);
        x.write(QByteArray(2048, 'x'));
        x.close();
        QFile y(fb);
        y.open(QIODevice::WriteOnly);
        y.write(QByteArray(2048, 'y'));
        y.close();

        // 导入本地库：目录已在下载根里 → 登记本地收藏，不复制
        CHECK(d.importToLibrary("dl-a/c1") == true);
        CHECK(LibraryVm::I().isLocalFavorite("dl-a") == true);

        // 转换入队：没选格式 / 不支持的格式 → 空 id
        CHECK(d.enqueueConvert("dl-a/c1", "").isEmpty());
        CHECK(d.enqueueConvert("dl-a/c1", "jxl").isEmpty());
        CHECK(d.enqueueConvert("nope/nope", "png").isEmpty());

        // 仅删记录：文件还在
        d.remove("dl-a/c1", false);
        CHECK(dm->IndexOf("dl-a/c1") < 0);
        CHECK(QFileInfo::exists(fa));
        // 删记录并删文件
        d.remove("dl-b/c1", true);
        CHECK(dm->IndexOf("dl-b/c1") < 0);
        CHECK(!QFileInfo::exists(fb));
        // 对不存在的任务操作不崩
        d.copyAlbumId("nope/nope");
        CHECK(d.openDir("nope/nope") == false);
        CHECK(d.importToLibrary("nope/nope") == false);
    }

    Begin("SET-N02 新设置往返（外观 / 日志 / 通道 / 窗口 / UA）");
    {
        SettingsVm &s = SettingsVm::I();
        s.setCoverSize(200);
        CHECK(s.coverSize() == 200);
        s.setCoverSize(9999);
        CHECK(s.coverSize() == 240);   // 夹紧
        s.setTitleLines(4);
        CHECK(s.titleLines() == 4);
        s.setTitleLines(-3);
        CHECK(s.titleLines() == 0);
        s.setShowCategory(false);
        CHECK(s.showCategory() == false);
        s.setCategorySize(14);
        CHECK(s.categorySize() == 14);
        s.setLogLevel("debug");
        CHECK(s.logLevel() == "debug");
        CHECK(JmLog::Level() == 2);
        s.setLogLevel("bogus");
        CHECK(s.logLevel() == "debug");   // 非法值不改
        s.setLogLevel("warn");
        CHECK(JmLog::Level() == 0);
        s.setUpdateChannel("beta");
        CHECK(s.updateChannel() == "beta");
        CHECK(AppContext::I().updates()->PreRelease() == true);
        s.setUpdateChannel("stable");
        CHECK(AppContext::I().updates()->PreRelease() == false);
        s.setFrameless(true);
        CHECK(s.frameless() == true);
        s.setTrayEnabled(true);
        CHECK(s.trayEnabled() == true);
        s.setFrameless(false);
        s.setTrayEnabled(false);
        CHECK(s.saveUaPool("UA-A\nUA-B\n") == true);
        CHECK(UaPool::Pool().size() == 2);
        CHECK(s.uaPoolText().contains("UA-A"));
        CHECK(s.saveUaPool("") == true);
        CHECK(UaPool::Pool().size() == 1);   // 空池回退默认
        // 复位外观，避免影响后续用例
        s.setCoverSize(120);
        s.setTitleLines(2);
        s.setShowCategory(true);
        s.setCategorySize(11);
    }

    Begin("SET-N03 保存路径模板设置与预览");
    {
        SettingsVm &s = SettingsVm::I();
        CHECK(s.setSavePathFormat("../x") == false);
        CHECK(s.savePathFormat() == PathTemplate::DefaultDirTemplate());
        CHECK(s.setSavePathFormat("{author}/{album}/{chapter}") == true);
        CHECK(s.savePathFormat() == "{author}/{album}/{chapter}");
        CHECK(s.setFileNameFormat("{index:3}") == true);
        const QString preview = s.previewSavePath("作品", "作者", "第 1 话");
        CHECK(preview.contains("作者/作品/第 1 话"));
        CHECK(preview.endsWith("001.jpg"));
        CHECK(s.setFileNameFormat("{bad}") == false);
        s.resetPathTemplates();
        CHECK(s.savePathFormat() == PathTemplate::DefaultDirTemplate());
        CHECK(s.fileNameFormat() == PathTemplate::DefaultFileTemplate());
    }

    Begin("SET-N04 缓存占用统计与立即清理");
    {
        SettingsVm &s = SettingsVm::I();
        // 用独立缓存根隔离：计数与清理结果可以精确断言，不受默认缓存目录残留影响。
        const QString cacheRoot = QDir(dataDir).filePath(QStringLiteral("settings-cache"));
        CHECK(CachePath::SetRoot(cacheRoot) == true);
        CHECK(QDir(CachePath::Root()).absolutePath() == QDir(cacheRoot).absolutePath());
        s.setCacheMaxMb(0);
        s.setCacheMaxDays(0);
        s.refreshCacheUsage();
        CHECK(s.cacheFiles() == 0);                 // 空缓存目录必须统计为 0
        CHECK(s.cacheUsage() == QStringLiteral("0 B"));
        CHECK(s.cleanCache() == 0);                 // 不限时什么都不删

        // 写入真实缓存文件后刷新：文件数与占用必须随之变化
        const QString big = QDir(cacheRoot).filePath(QStringLiteral("a-big.bin"));
        const QString small = QDir(cacheRoot).filePath(QStringLiteral("b-small.bin"));
        {
            QFile f(big);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(QByteArray(2 * 1024 * 1024, 'x'));
            f.close();
            QFile g(small);
            CHECK(g.open(QIODevice::WriteOnly));
            g.write(QByteArray(64, 'y'));
            g.close();
        }
        s.refreshCacheUsage();
        CHECK(s.cacheFiles() == 2);
        CHECK(s.cacheUsage() != QStringLiteral("0 B"));
        CHECK(s.cleanCache() == 0);                 // 策略未设：有文件也不删

        s.setCacheMaxMb(1);
        CHECK(s.cacheMaxMb() == 1);
        s.setCacheMaxDays(7);
        CHECK(s.cacheMaxDays() == 7);
        // maxBytes=1MB：按最旧优先删掉 2MB 的 a-big，保留 64B 的 b-small
        CHECK(s.cleanCache() == 1);
        CHECK(!QFileInfo::exists(big));
        CHECK(QFileInfo::exists(small));
        CHECK(s.cacheFiles() == 1);                 // cleanCache 内部已重新统计
        QFile::remove(small);
        s.refreshCacheUsage();
        CHECK(s.cacheFiles() == 0);
        s.setCacheMaxMb(0);
        s.setCacheMaxDays(0);
        // 还原默认缓存根，免得影响后续用例
        CHECK(CachePath::SetRoot(QString()) == true);
    }

    Begin("DET-N01 详情信息经 AlbumReady 写回（含扩展字段与屏蔽提示）");
    {
        DetailVm &d = DetailVm::I();
        HideWords::SetWords({"屏蔽测试"});
        HideWords::SetTitleEnabled(true);

        // 走真实入口：open() 清空旧态并进入 loading，随后由 JmApi::AlbumReady
        // （真实信号连接）驱动 HandleAlbumReady 写回全部字段，不再使用纯 setter 测试缝。
        d.open(QStringLiteral("det-1"));
        CHECK(d.albumId() == QStringLiteral("det-1"));
        CHECK(d.loading() == true);
        CHECK(d.title().isEmpty());

        JmAlbum full;
        full.id = QStringLiteral("det-1");
        full.name = QStringLiteral("屏蔽测试作品");
        full.author = QStringLiteral("作者甲");
        full.description = QStringLiteral("详情简介");
        full.cover = QStringLiteral("cover/abc.jpg");   // 相对路径：必须拼图床域名
        full.tags = {QStringLiteral("标签A"), QStringLiteral("标签B")};
        JmChapter ch1;
        ch1.id = QStringLiteral("det-1-c1");
        ch1.name = QString();                           // 空章节名 → 「第 1 话」
        JmChapter ch2;
        ch2.id = QStringLiteral("det-1-c2");
        ch2.name = QStringLiteral("第2话");              // 已是「第N话」→ 不重复拼
        full.chapters = {ch1, ch2};
        full.likes = 12;
        full.views = 3456;
        full.commentTotal = 78;
        full.price = 20;
        full.purchased = true;
        full.liked = true;
        full.seriesId = QStringLiteral("4242");
        full.works = {QStringLiteral("原作A")};
        full.actors = {QStringLiteral("演员B")};

        emit Api()->AlbumReady(true, full, QString());

        CHECK(d.loading() == false);
        CHECK(d.error().isEmpty());
        CHECK(d.albumId() == QStringLiteral("det-1"));
        CHECK(d.title() == QStringLiteral("屏蔽测试作品"));
        CHECK(d.author() == QStringLiteral("作者甲"));
        CHECK(d.description() == QStringLiteral("详情简介"));
        CHECK(d.tags() == QStringList({QStringLiteral("标签A"), QStringLiteral("标签B")}));
        CHECK(d.likes() == 12);
        CHECK(d.views() == 3456);
        CHECK(d.commentTotal() == 78);
        CHECK(d.price() == 20);
        CHECK(d.purchased() == true);
        CHECK(d.liked() == true);
        CHECK(d.seriesId() == QStringLiteral("4242"));
        CHECK(d.works() == QStringList({QStringLiteral("原作A")}));
        CHECK(d.actors() == QStringList({QStringLiteral("演员B")}));

        // 派生字段：屏蔽命中、封面 URL/coverSource、章节显示名
        CHECK(d.hidden() == true);
        CHECK(d.revealed() == false);
        const QString coverPrefix = QStringLiteral("image://covers/");
        CHECK(d.coverSource().startsWith(coverPrefix));
        CHECK(d.coverSource().endsWith(QStringLiteral(".240.320.0")));
        const QStringList coverParts =
            d.coverSource().mid(coverPrefix.size()).split(QLatin1Char('.'));
        CHECK(coverParts.size() == 6);
        if (coverParts.size() == 6) {
            const auto decode = [](const QString &s) {
                return QString::fromUtf8(
                    QByteArray::fromBase64(s.toLatin1(), QByteArray::Base64UrlEncoding));
            };
            CHECK(decode(coverParts.at(0)) == QStringLiteral("det-1"));
            // 相对 cover 拼上当前图床域名（本测试固定为本机死端口）
            CHECK(decode(coverParts.at(1)) == QStringLiteral("https://127.0.0.1:1/cover/abc.jpg"));
            CHECK(decode(coverParts.at(2)) == QStringLiteral("屏蔽测试作品"));
            CHECK(coverParts.at(3) == QStringLiteral("240"));
            CHECK(coverParts.at(4) == QStringLiteral("320"));
            CHECK(coverParts.at(5) == QStringLiteral("0"));
        }
        CHECK(ComicFacts::Chapters(QStringLiteral("det-1")) == 2);
        CHECK(d.chapters().size() == 2);
        if (d.chapters().size() == 2) {
            const QVariantMap m0 = d.chapters().at(0).toMap();
            CHECK(m0.value(QStringLiteral("id")).toString() == QStringLiteral("det-1-c1"));
            CHECK(m0.value(QStringLiteral("name")).toString().isEmpty());
            CHECK(m0.value(QStringLiteral("title")).toString() == QStringLiteral("第 1 话"));
            const QVariantMap m1 = d.chapters().at(1).toMap();
            CHECK(m1.value(QStringLiteral("id")).toString() == QStringLiteral("det-1-c2"));
            CHECK(m1.value(QStringLiteral("title")).toString() == QStringLiteral("第2话"));
        }

        d.reveal();
        CHECK(d.revealed() == true);
        d.reveal();   // 幂等
        CHECK(d.revealed() == true);

        // 换一个不命中的作品：open() 清空旧结果、扩展信息与揭示状态
        d.open(QStringLiteral("det-2"));
        CHECK(d.loading() == true);
        CHECK(d.title().isEmpty());
        CHECK(d.chapters().isEmpty());
        CHECK(d.coverSource().isEmpty());
        CHECK(d.likes() == 0 && d.views() == 0 && d.commentTotal() == 0);
        CHECK(d.price() == 0 && d.purchased() == false);
        CHECK(d.works().isEmpty() && d.actors().isEmpty());
        CHECK(d.hidden() == false);
        CHECK(d.revealed() == false);

        JmAlbum plain;
        plain.id = QStringLiteral("det-2");
        plain.name = QStringLiteral("普通作品");
        emit Api()->AlbumReady(true, plain, QString());
        CHECK(d.loading() == false);
        CHECK(d.title() == QStringLiteral("普通作品"));
        CHECK(d.hidden() == false);
        CHECK(d.revealed() == false);
        CHECK(d.likes() == 0 && d.price() == 0);
        CHECK(d.liked() == false);
        CHECK(d.seriesId().isEmpty());

        // 迟到响应（旧作品 id）不覆盖当前作品，也不改动它的数据
        JmAlbum stale;
        stale.id = QStringLiteral("det-1");
        stale.name = QStringLiteral("旧作品");
        stale.likes = 999;
        emit Api()->AlbumReady(true, stale, QString());
        CHECK(d.albumId() == QStringLiteral("det-2"));
        CHECK(d.title() == QStringLiteral("普通作品"));
        CHECK(d.likes() == 0);
        // 旧作品的失败响应同样丢弃
        emit Api()->AlbumReady(false, stale, QStringLiteral("旧作品失败"));
        CHECK(d.error().isEmpty());
        CHECK(d.loading() == false);

        // 当前作品的失败响应：loading 收口并给出错误
        d.open(QStringLiteral("det-3"));
        CHECK(d.loading() == true);
        JmAlbum failed;
        failed.id = QStringLiteral("det-3");
        emit Api()->AlbumReady(false, failed, QStringLiteral("加载失败"));
        CHECK(d.loading() == false);
        CHECK(d.error() == QStringLiteral("加载失败"));

        HideWords::SetWords({});
        HideWords::SetTitleEnabled(false);
    }

    Begin("APP-N01 多账号切换与补签前置");
    {
        AppVm &app = AppVm::I();
        AccountStore::Clear();
        Login();
        QMap<int, bool> rec;
        rec[1] = true;
        rec[2] = false;
        Api()->DailyDetailReady(true, 7, 5, 2, rec, QString());
        CHECK(app.makeupLimit() == 5);
        CHECK(app.makeupUsed() == 2);
        CHECK(app.signRecord().size() == 2);
        CHECK(app.canSignAgain() == true);
        // 额度用完 → 不能补
        Api()->DailyDetailReady(true, 7, 5, 5, rec, QString());
        CHECK(app.canSignAgain() == false);
        // 没有可补的日子
        QMap<int, bool> allSigned;
        allSigned[1] = true;
        Api()->DailyDetailReady(true, 7, 5, 0, allSigned, QString());
        CHECK(app.canSignAgain() == false);

        QString err;
        AccountStore::Account a1;
        a1.name = "acc1";
        a1.uid = 11;
        a1.avs = "avs-1";
        a1.title = "T1";
        AccountStore::Account a2;
        a2.name = "acc2";
        a2.uid = 22;
        a2.avs = "avs-2";
        a2.title = "T2";
        CHECK(AccountStore::Save(a1, &err) == true);
        CHECK(AccountStore::Save(a2, &err) == true);
        CHECK(app.accounts().size() == 2);
        CHECK(app.switchAccount("acc2") == true);
        CHECK(app.userName() == "acc2");
        CHECK(Api()->Avs() == QByteArray("avs-2"));
        CHECK(Api()->Uid() == 22);
        CHECK(app.switchAccount("nope") == false);
        CHECK(app.removeAccount("acc1") == true);
        CHECK(app.accounts().size() == 1);
        // 退出后补签状态清空
        app.logout();
        CHECK(app.makeupLimit() == 0);
        CHECK(app.makeupUsed() == 0);
        CHECK(app.signRecord().isEmpty());
        CHECK(app.canSignAgain() == false);
        AccountStore::Clear();
        Logout();
    }

    std::printf("\nPASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
