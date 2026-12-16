// ============================================================================
// 测试目标
//   P0-1「分类浏览」新增的两个 JmApi 静态解析函数：
//     * JmApi::ParseCategoriesPayload      —— GET /categories 的明文解析
//     * JmApi::ParseCategoryFilterPayload  —— GET /categories/filter 的明文解析
//   这两个函数是纯函数（只吃解密后的明文 JSON，不发网络请求），因此可以
//   脱离网络层做 100% 分支覆盖：正常结构、合法空结构、格式错误、类型错误、
//   缺字段、多余字段、超长文本、Unicode / 注入载荷、超大体积。
//
// 覆盖场景
//   正常：CAT-N01 完整分类树 / CAT-N02 合法空响应 / CAT-N03 子分类取 CID /
//         CAT-N04 blocks 过滤空串 / FLT-N01 正常筛选结果 / FLT-N02 空结果 /
//         FLT-N03 total 为字符串
//   极端：CAT-E01 非 JSON / CAT-E02 截断 JSON / CAT-E03 风控包（无 categories
//         无 blocks）/ CAT-E04 缺 slug / CAT-E05 缺 name / CAT-E06 类型错误
//         （categories 是对象）/ CAT-E07 total_albums 是字符串 / CAT-E08 子分类
//         缺 name / CAT-E09 多余与深层嵌套字段 / CAT-E10 超长 + Unicode + 注入 /
//         CAT-E11 blocks.content 是数字数组 / CAT-E12 子分类 slug 为空 /
//         CAT-E13 超大分类树 / FLT-E01 缺 content 且缺 total / FLT-E02 content
//         是对象 / FLT-E03 条目缺 id / FLT-E04 超长 + Unicode + 注入 /
//         FLT-E05 封面为空回填 / FLT-E06 超大列表
//
// 前置条件
//   * 无需网络、无需真实账号；解析函数是 static，不触碰 NetClient 的通道。
//   * 链接真实的 jm_api.cpp（与产品同一份实现），不是替身。
//   * 链接了 jm_api/net_client/proxy_config/app_paths 等真实实现，因此统一开
//     Qt test mode 并把配置/数据目录指向系统临时目录（JM_UI_CONFIG/JM_DATA_DIR），
//     断言隔离生效，绝不读写真实 ui.ini / session.ini。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_category_api_parse
//   cpp\shell\host_tests\build-win\test_category_api_parse.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL（失败项已打印到 stderr）
// ============================================================================
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <cstdio>

#include "../jm_api.h"
#include "../ui/app_paths.h"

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

static QByteArray Json(const QJsonObject &o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

// 构造一个主分类 JSON 对象
static QJsonObject Category(const QString &id, const QString &name, const QString &slug,
                            const QJsonValue &total = QJsonValue(0))
{
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("slug"), slug},
        {QStringLiteral("type"), QStringLiteral("category")},
        {QStringLiteral("total_albums"), total},
        {QStringLiteral("sub_categories"), QJsonArray()},
    };
}

// 构造一个筛选条目
static QJsonObject Item(const QString &id, const QString &name)
{
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("author"), QJsonArray{QStringLiteral("作者")}},
        {QStringLiteral("image"), QString()},
    };
}

// ============================================================ ParseCategoriesPayload
static void TestCategories()
{
    // ---------------------------------------------------------- 正常
    Begin("CAT-N01 完整分类树");
    {
        QJsonObject c1 = Category(QStringLiteral("1"), QStringLiteral("同人"),
                                  QStringLiteral("doujin"), 123);
        c1.insert(QStringLiteral("sub_categories"),
                  QJsonArray{QJsonObject{{QStringLiteral("CID"), QStringLiteral("11")},
                                         {QStringLiteral("name"), QStringLiteral("CG")},
                                         {QStringLiteral("slug"), QStringLiteral("cg")}},
                            QJsonObject{{QStringLiteral("CID"), QStringLiteral("12")},
                                        {QStringLiteral("name"), QStringLiteral("cosplay")},
                                        {QStringLiteral("slug"), QStringLiteral("cosplay")}}});
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{c1, Category(QStringLiteral("2"), QStringLiteral("韩漫"),
                                     QStringLiteral("hanman"), 45)}},
            {QStringLiteral("blocks"),
             QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("题材")},
                                    {QStringLiteral("content"),
                                     QJsonArray{QStringLiteral("恋爱"), QStringLiteral("科幻")}}},
                        QJsonObject{{QStringLiteral("title"), QStringLiteral("标签")},
                                    {QStringLiteral("content"),
                                     QJsonArray{QStringLiteral("治愈")}}}}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 2);
        CHECK(blocks.size() == 2);
        if (cats.size() == 2) {
            CHECK(cats.at(0).id == QStringLiteral("1"));
            CHECK(cats.at(0).name == QStringLiteral("同人"));
            CHECK(cats.at(0).slug == QStringLiteral("doujin"));
            CHECK(cats.at(0).total == 123);
            CHECK(cats.at(0).subs.size() == 2);
            // 子分类 id 必须取 CID（Python ParseCategory2 的口径）
            CHECK(cats.at(0).subs.at(0).id == QStringLiteral("11"));
            CHECK(cats.at(0).subs.at(0).slug == QStringLiteral("cg"));
            CHECK(cats.at(1).slug == QStringLiteral("hanman"));
            CHECK(cats.at(1).subs.isEmpty());
        }
        if (blocks.size() == 2) {
            CHECK(blocks.at(0).title == QStringLiteral("题材"));
            CHECK(blocks.at(0).keywords == QStringList({QStringLiteral("恋爱"),
                                                        QStringLiteral("科幻")}));
            CHECK(blocks.at(1).keywords.size() == 1);
        }
    }

    Begin("CAT-N02 合法空响应（categories 与 blocks 都是空数组）");
    {
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray()},
                               {QStringLiteral("blocks"), QJsonArray()}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        // 有 categories 字段就是合法响应，哪怕内容为空；不能当成"解析失败"
        CHECK(ok == true);
        CHECK(cats.isEmpty());
        CHECK(blocks.isEmpty());
    }

    Begin("CAT-N03 子分类只给 id 不给 CID");
    {
        QJsonObject c = Category(QStringLiteral("1"), QStringLiteral("同人"),
                                 QStringLiteral("doujin"));
        c.insert(QStringLiteral("sub_categories"),
                 QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("999")},
                                        {QStringLiteral("CID"), QStringLiteral("11")},
                                        {QStringLiteral("name"), QStringLiteral("CG")},
                                        {QStringLiteral("slug"), QStringLiteral("cg")}}});
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray{c}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 1);
        if (cats.size() == 1 && cats.at(0).subs.size() == 1)
            CHECK(cats.at(0).subs.at(0).id == QStringLiteral("11"));   // CID 优先于 id
    }

    Begin("CAT-N04 blocks.content 含空串与纯空白");
    {
        const QJsonObject root{
            {QStringLiteral("blocks"),
             QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("题材")},
                                    {QStringLiteral("content"),
                                     QJsonArray{QStringLiteral("恋爱"), QString(),
                                                QStringLiteral("科幻")}}}}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(blocks.size() == 1);
        if (blocks.size() == 1) {
            CHECK(blocks.at(0).keywords.size() == 2);   // 空串被丢弃
            CHECK(!blocks.at(0).keywords.contains(QString()));
        }
    }

    // ---------------------------------------------------------- 极端
    Begin("CAT-E01 非 JSON 输入");
    {
        QVector<JmCategoryBlock> blocks;
        bool ok = true;
        const QVector<JmCategory> cats =
            JmApi::ParseCategoriesPayload(QByteArray("<html>403 Forbidden</html>"), &blocks, &ok);
        CHECK(ok == false);   // 必须显式失败，不能当成"没有分类"
        CHECK(cats.isEmpty());
        CHECK(blocks.isEmpty());
    }

    Begin("CAT-E02 截断 JSON");
    {
        QVector<JmCategoryBlock> blocks;
        bool ok = true;
        JmApi::ParseCategoriesPayload(QByteArray("{\"categories\":[{\"id\":\"1\""), &blocks, &ok);
        CHECK(ok == false);
    }

    Begin("CAT-E03 风控包（既无 categories 也无 blocks）");
    {
        const QJsonObject root{{QStringLiteral("code"), 401},
                               {QStringLiteral("errorMsg"), QStringLiteral("請先登入會員")}};
        QVector<JmCategoryBlock> blocks;
        bool ok = true;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == false);   // 与 ParseItemListPayload 同一原则：缺字段 = 失败
        CHECK(cats.isEmpty());
    }

    Begin("CAT-E04 主分类缺 slug（无法筛选，必须丢弃）");
    {
        QJsonObject bad = Category(QStringLiteral("1"), QStringLiteral("无 slug"), QString());
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{bad, Category(QStringLiteral("2"), QStringLiteral("正常"),
                                      QStringLiteral("ok"))}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 1);   // 缺 slug 的那条被丢掉，不能出现点了没反应的页签
        if (cats.size() == 1)
            CHECK(cats.at(0).slug == QStringLiteral("ok"));
    }

    Begin("CAT-E05 主分类缺 name");
    {
        QJsonObject bad = Category(QStringLiteral("1"), QString(), QStringLiteral("x"));
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray{bad}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.isEmpty());
    }

    Begin("CAT-E06 类型错误：categories 是对象不是数组");
    {
        const QJsonObject root{
            {QStringLiteral("categories"), QJsonObject{{QStringLiteral("id"), QStringLiteral("1")}}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        // toArray() 对非数组返回空：有 categories 字段所以 ok=true，但列表为空
        CHECK(ok == true);
        CHECK(cats.isEmpty());
    }

    Begin("CAT-E07 total_albums 是字符串 / 是浮点 / 是 null");
    {
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{Category(QStringLiteral("1"), QStringLiteral("a"), QStringLiteral("a"),
                                 QJsonValue(QStringLiteral("77"))),
                        Category(QStringLiteral("2"), QStringLiteral("b"), QStringLiteral("b"),
                                 QJsonValue(12.9)),
                        Category(QStringLiteral("3"), QStringLiteral("c"), QStringLiteral("c"),
                                 QJsonValue())}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 3);
        if (cats.size() == 3) {
            CHECK(cats.at(0).total == 77);    // 字符串按 toInt 解析
            CHECK(cats.at(1).total == 12);    // 浮点截断
            CHECK(cats.at(2).total == 0);     // null → 0
        }
    }

    Begin("CAT-E08 子分类缺 name（丢子分类，主分类保留）");
    {
        QJsonObject c = Category(QStringLiteral("1"), QStringLiteral("同人"),
                                 QStringLiteral("doujin"));
        c.insert(QStringLiteral("sub_categories"),
                 QJsonArray{QJsonObject{{QStringLiteral("CID"), QStringLiteral("11")},
                                        {QStringLiteral("slug"), QStringLiteral("cg")}},
                            QJsonObject{{QStringLiteral("CID"), QStringLiteral("12")},
                                        {QStringLiteral("name"), QStringLiteral("正常")},
                                        {QStringLiteral("slug"), QStringLiteral("ok")}}});
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray{c}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 1);
        if (cats.size() == 1) {
            CHECK(cats.at(0).subs.size() == 1);
            if (cats.at(0).subs.size() == 1)
                CHECK(cats.at(0).subs.at(0).name == QStringLiteral("正常"));
        }
    }

    Begin("CAT-E09 多余字段与深层嵌套未知结构");
    {
        QJsonObject c = Category(QStringLiteral("1"), QStringLiteral("同人"),
                                 QStringLiteral("doujin"));
        c.insert(QStringLiteral("unknown_top"), QStringLiteral("x"));
        c.insert(QStringLiteral("deep"),
                 QJsonObject{{QStringLiteral("a"), QJsonArray{QJsonObject{
                                 {QStringLiteral("b"), QJsonArray{1, 2, 3}}}}}});
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray{c}},
                               {QStringLiteral("unexpected"), QJsonValue(true)},
                               {QStringLiteral("meta"), QJsonObject{{QStringLiteral("k"), 1}}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);   // 多余字段必须被忽略，不能让整包失败
        CHECK(cats.size() == 1);
    }

    Begin("CAT-E10 超长文本 + Unicode / emoji / RTL / 注入载荷");
    {
        const QString huge(200000, QChar(0x957F));   // 20 万个「长」
        const QString unicode = QStringLiteral("测试🎌 مرحبا e\u0301 \u200F");
        const QString inject =
            QStringLiteral("<script>alert(1)</script>'; DROP TABLE x;-- ../../etc/passwd");
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{Category(QStringLiteral("1"), huge, QStringLiteral("huge")),
                        Category(QStringLiteral("2"), unicode, QStringLiteral("uni")),
                        Category(QStringLiteral("3"), inject, QStringLiteral("inj"))}},
            {QStringLiteral("blocks"),
             QJsonArray{QJsonObject{{QStringLiteral("title"), huge},
                                    {QStringLiteral("content"), QJsonArray{unicode, inject}}}}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 3);
        if (cats.size() == 3) {
            CHECK(cats.at(0).name == huge);        // 超长不截断、不崩
            CHECK(cats.at(1).name == unicode);     // Unicode 原样
            CHECK(cats.at(2).name == inject);      // 注入载荷按纯文本保留
        }
        CHECK(blocks.size() == 1);
        if (blocks.size() == 1)
            CHECK(blocks.at(0).keywords == QStringList({unicode, inject}));
    }

    Begin("CAT-E11 blocks.content 是数字数组（类型错误）");
    {
        const QJsonObject root{
            {QStringLiteral("blocks"),
             QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("题材")},
                                    {QStringLiteral("content"), QJsonArray{1, 2, QStringLiteral("恋爱")}}},
                        QJsonObject{{QStringLiteral("title"), QStringLiteral("空")},
                                    {QStringLiteral("content"), QJsonArray{}}}}},
        };
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(blocks.size() == 1);   // 全是数字的那块被丢弃（keywords 为空）
        if (blocks.size() == 1) {
            CHECK(blocks.at(0).keywords.size() == 1);
            CHECK(blocks.at(0).keywords.at(0) == QStringLiteral("恋爱"));
        }
    }

    Begin("CAT-E12 子分类 slug 为空（保留，BuildSlug 负责回退父 slug）");
    {
        QJsonObject c = Category(QStringLiteral("1"), QStringLiteral("同人"),
                                 QStringLiteral("doujin"));
        c.insert(QStringLiteral("sub_categories"),
                 QJsonArray{QJsonObject{{QStringLiteral("CID"), QStringLiteral("11")},
                                        {QStringLiteral("name"), QStringLiteral("无 slug")},
                                        {QStringLiteral("slug"), QString()}}});
        const QJsonObject root{{QStringLiteral("categories"), QJsonArray{c}}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 1);
        if (cats.size() == 1) {
            CHECK(cats.at(0).subs.size() == 1);   // slug 空的子分类仍然要显示出来
            if (cats.at(0).subs.size() == 1)
                CHECK(cats.at(0).subs.at(0).slug.isEmpty());
        }
    }

    Begin("CAT-E13 超大分类树（3000 主分类 × 20 子分类）");
    {
        QJsonArray cats;
        for (int i = 0; i < 3000; ++i) {
            QJsonArray subs;
            for (int j = 0; j < 20; ++j) {
                subs.append(QJsonObject{
                    {QStringLiteral("CID"), QString::number(i * 100 + j)},
                    {QStringLiteral("name"), QStringLiteral("子%1").arg(j)},
                    {QStringLiteral("slug"), QStringLiteral("s%1").arg(j)},
                });
            }
            QJsonObject c = Category(QString::number(i), QStringLiteral("主%1").arg(i),
                                     QStringLiteral("p%1").arg(i), i);
            c.insert(QStringLiteral("sub_categories"), subs);
            cats.append(c);
        }
        const QJsonObject root{{QStringLiteral("categories"), cats}};
        QVector<JmCategoryBlock> blocks;
        bool ok = false;
        const QVector<JmCategory> parsed = JmApi::ParseCategoriesPayload(Json(root), &blocks, &ok);
        CHECK(ok == true);
        CHECK(parsed.size() == 3000);
        if (parsed.size() == 3000) {
            CHECK(parsed.at(0).subs.size() == 20);
            CHECK(parsed.at(2999).slug == QStringLiteral("p2999"));
            CHECK(parsed.at(2999).total == 2999);
        }
    }

    Begin("CAT-E14 blocks 指针为空（调用方不关心关键词组）");
    {
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{Category(QStringLiteral("1"), QStringLiteral("a"), QStringLiteral("a"))}}};
        bool ok = false;
        // blocks 传 nullptr：不能解引用崩溃
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), nullptr, &ok);
        CHECK(ok == true);
        CHECK(cats.size() == 1);
    }

    Begin("CAT-E15 ok 指针为空");
    {
        const QJsonObject root{
            {QStringLiteral("categories"),
             QJsonArray{Category(QStringLiteral("1"), QStringLiteral("a"), QStringLiteral("a"))}}};
        const QVector<JmCategory> cats = JmApi::ParseCategoriesPayload(Json(root), nullptr, nullptr);
        CHECK(cats.size() == 1);   // 不写 ok 也不能崩
    }
}

// ============================================================ ParseCategoryFilterPayload
static void TestCategoryFilter()
{
    Begin("FLT-N01 正常筛选结果");
    {
        const QJsonObject root{
            {QStringLiteral("content"),
             QJsonArray{Item(QStringLiteral("100"), QStringLiteral("作品A")),
                        Item(QStringLiteral("200"), QStringLiteral("作品B"))}},
            {QStringLiteral("total"), 2},
        };
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(total == 2);
        CHECK(items.size() == 2);
        if (items.size() == 2) {
            CHECK(items.at(0).id == QStringLiteral("100"));
            CHECK(items.at(0).name == QStringLiteral("作品A"));
            // 列表接口 image 为空时按 id 回填固定命名（与 JItem 一致）
            CHECK(items.at(0).cover == QStringLiteral("media/albums/100_3x4.jpg"));
            CHECK(items.at(0).author == QStringLiteral("作者"));
        }
    }

    Begin("FLT-N02 空结果（content 为空数组，total 为 0）");
    {
        const QJsonObject root{{QStringLiteral("content"), QJsonArray()},
                               {QStringLiteral("total"), 0}};
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);   // 合法空结果，不能当失败
        CHECK(total == 0);
        CHECK(items.isEmpty());
    }

    Begin("FLT-N03 total 是字符串");
    {
        const QJsonObject root{{QStringLiteral("content"),
                                QJsonArray{Item(QStringLiteral("1"), QStringLiteral("a"))}},
                               {QStringLiteral("total"), QStringLiteral("123")}};
        int total = -1;
        bool ok = false;
        JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(total == 123);
    }

    Begin("FLT-E01 缺 content 且缺 total");
    {
        const QJsonObject root{{QStringLiteral("code"), 500},
                               {QStringLiteral("errorMsg"), QStringLiteral("维护中")}};
        int total = -1;
        bool ok = true;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == false);   // 显式失败，界面才能显示"加载失败"而不是"没有内容"
        CHECK(items.isEmpty());
    }

    Begin("FLT-E02 content 是对象（类型错误）");
    {
        const QJsonObject root{{QStringLiteral("content"),
                                QJsonObject{{QStringLiteral("id"), QStringLiteral("1")}}},
                               {QStringLiteral("total"), 1}};
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(items.isEmpty());
        CHECK(total == 1);
    }

    Begin("FLT-E03 条目缺 id / 缺 name / 是数字");
    {
        const QJsonObject root{
            {QStringLiteral("content"),
             QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("没 id")}},
                        QJsonObject{{QStringLiteral("id"), QStringLiteral("2")}},
                        QJsonValue(12345),
                        Item(QStringLiteral("3"), QStringLiteral("正常"))}},
            {QStringLiteral("total"), 4},
        };
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(items.size() == 4);   // 非对象元素 toObject() 得到空对象，不崩
        if (items.size() == 4) {
            CHECK(items.at(0).id.isEmpty());
            CHECK(items.at(0).cover.isEmpty());   // 没 id 就无法回填封面
            CHECK(items.at(1).name.isEmpty());
            CHECK(items.at(2).id.isEmpty());
            CHECK(items.at(3).id == QStringLiteral("3"));
        }
    }

    Begin("FLT-E04 超长 + Unicode + 注入载荷");
    {
        const QString huge(100000, QLatin1Char('A'));
        const QString unicode = QStringLiteral("测试🎌 مرحبا \u200F");
        const QString inject = QStringLiteral("<img src=x onerror=alert(1)>");
        const QJsonObject root{
            {QStringLiteral("content"),
             QJsonArray{Item(QStringLiteral("1"), huge), Item(QStringLiteral("2"), unicode),
                        Item(QStringLiteral("3"), inject)}},
            {QStringLiteral("total"), 3},
        };
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(total == 3);
        CHECK(items.size() == 3);
        if (items.size() == 3) {
            CHECK(items.at(0).name == huge);
            CHECK(items.at(1).name == unicode);
            CHECK(items.at(2).name == inject);
        }
    }

    Begin("FLT-E05 封面字段已给（不回填）与 author 为字符串");
    {
        QJsonObject it = Item(QStringLiteral("7"), QStringLiteral("有封面"));
        it.insert(QStringLiteral("image"), QStringLiteral("custom/cover.jpg"));
        it.insert(QStringLiteral("author"), QStringLiteral("单个作者"));
        const QJsonObject root{{QStringLiteral("content"), QJsonArray{it}},
                               {QStringLiteral("total"), 1}};
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(items.size() == 1);
        if (items.size() == 1) {
            CHECK(items.at(0).cover == QStringLiteral("custom/cover.jpg"));   // 不覆盖已有值
            CHECK(items.at(0).author == QStringLiteral("单个作者"));         // 字符串也吃
        }
    }

    Begin("FLT-E06 超大列表（20000 条）");
    {
        QJsonArray content;
        for (int i = 0; i < 20000; ++i)
            content.append(Item(QString::number(i), QStringLiteral("作品%1").arg(i)));
        const QJsonObject root{{QStringLiteral("content"), content},
                               {QStringLiteral("total"), 20000}};
        int total = -1;
        bool ok = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), &total, &ok);
        CHECK(ok == true);
        CHECK(total == 20000);
        CHECK(items.size() == 20000);
        if (items.size() == 20000) {
            CHECK(items.at(0).id == QStringLiteral("0"));
            CHECK(items.at(19999).id == QStringLiteral("19999"));
        }
    }

    Begin("FLT-E07 非 JSON / 空字节 / total 指针为空");
    {
        int total = -1;
        bool ok = true;
        JmApi::ParseCategoryFilterPayload(QByteArray(), &total, &ok);
        CHECK(ok == false);

        ok = true;
        JmApi::ParseCategoryFilterPayload(QByteArray("not json at all"), &total, &ok);
        CHECK(ok == false);

        // total 传 nullptr：只解析条目，不能解引用崩溃
        const QJsonObject root{{QStringLiteral("content"),
                                QJsonArray{Item(QStringLiteral("1"), QStringLiteral("a"))}},
                               {QStringLiteral("total"), 1}};
        bool ok2 = false;
        const QVector<JmComicItem> items =
            JmApi::ParseCategoryFilterPayload(Json(root), nullptr, &ok2);
        CHECK(ok2 == true);
        CHECK(items.size() == 1);
    }
}

int main(int argc, char **argv)
{
    // 配置/数据隔离：在任何 AppPaths / ProxyConfig 访问之前设好，
    // 确保不读写真实 ui.ini / session.ini / 用户数据目录。
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_category_api_parse"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    QTemporaryDir isoRoot(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("jm-cat-parse-XXXXXX")));
    if (!isoRoot.isValid()) {
        std::fprintf(stderr, "FAIL [ISO] cannot create temp dir\n");
        std::printf("\nPASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
        return 2;
    }
    const QString cfgDir = QDir(isoRoot.path()).filePath(QStringLiteral("cfg"));
    const QString dataDir = QDir(isoRoot.path()).filePath(QStringLiteral("data"));
    QDir().mkpath(cfgDir);
    QDir().mkpath(dataDir);
    qputenv("JM_UI_CONFIG", cfgDir.toUtf8());
    qputenv("JM_DATA_DIR", dataDir.toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");

    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    const QString gotCfg = QDir(AppPaths::ConfigDir()).absolutePath();
    const QString gotData = QDir(AppPaths::DataDir()).absolutePath();
    const bool isolated = !gotCfg.isEmpty() && !gotData.isEmpty()
        && gotCfg == QDir(cfgDir).absolutePath()
        && gotData == QDir(dataDir).absolutePath()
        && gotCfg.startsWith(tmpBase, Qt::CaseInsensitive)
        && gotData.startsWith(tmpBase, Qt::CaseInsensitive);
    if (!isolated) {
        std::fprintf(stderr, "FAIL [ISO] %s:%d  config/data dirs not isolated (config=%s data=%s)\n",
                     __FILE__, __LINE__, qPrintable(gotCfg), qPrintable(gotData));
        ++g_fail;
        std::printf("\nPASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
        return 2;
    }
    ++g_pass;

    std::printf("== 分类接口解析测试（ParseCategoriesPayload / ParseCategoryFilterPayload）==\n");
    TestCategories();
    TestCategoryFilter();
    std::printf("\nPASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
