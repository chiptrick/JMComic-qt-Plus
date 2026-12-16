// ============================================================================
// 测试目标
//   P0-7「本地收藏夹」新增的 LocalFavoriteStore：JSON 落盘、收藏夹增删改、
//   作品归类、损坏隔离。全部是本机文件操作，不触网。
//
// 覆盖场景
//   正常：FAV-N01 加书后落盘并读回 / FAV-N02 同 id 再次添加走合并（不产生
//         两条，保留原归属与时间）/ FAV-N03 删除存在的书 / FAV-N04 建收藏夹 /
//         FAV-N05 移动到收藏夹 / FAV-N06 移出收藏夹（空串）/ FAV-N07 删收藏夹
//         时里面的书归回未归类（不能跟着丢）/ FAV-N08 新建后落盘读回 /
//         FAV-N09 空目录且无文件 = 新装机
//   极端：FAV-E01 空 id / 纯空白 id 被拒 / FAV-E02 损坏 JSON 被隔离为
//         .corrupt-* 且后续写入不覆盖现场 / FAV-E03 空文件不是损坏 /
//         FAV-E04 字段类型错误与缺字段 / FAV-E05 超长 + Unicode + 注入载荷原样
//         保存 / FAV-E06 收藏夹重名被拒 / FAV-E07 收藏夹 id 复用（单调递增，
//         不复用已删 id）/ FAV-E08 大体积（2000 本 + 100 个收藏夹）往返 /
//         FAV-E09 删除不存在的书 / 收藏夹返回 false 而不崩 / FAV-E10 落盘目录
//         只读（写失败）时不崩、内存态仍可用 / FAV-E11 文件被截断成半个
//         JSON / FAV-E12 根是数组不是对象
//
// 前置条件
//   * 配置目录用 JM_UI_CONFIG 隔离到 QTemporaryDir；数据目录用 JM_DATA_DIR
//     隔离（AppPaths::DataDir 不读 JM_UI_CONFIG，必须单独覆盖）。
//   * 必须在第一次触碰 LocalFavoriteStore::I() 之前设好环境变量：
//     单例在构造时就会 load()，之后改环境变量不会重新读。
//   * 全程不触网，不读写用户真实的 local_favorites.json。
//
// 运行命令
//   cmake -S cpp/shell/host_tests -B cpp/shell/host_tests/build-win -G Ninja \
//         -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/mingw_64 \
//         -DCMAKE_C_COMPILER=C:/Qt/Tools/mingw1310_64/bin/gcc.exe \
//         -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe
//   ninja -C cpp/shell/host_tests/build-win test_local_favorites
//   cpp\shell\host_tests\build-win\test_local_favorites.exe
//   退出码 0 = 全 PASS；非 0 = 有 FAIL
// ============================================================================
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QVector>

#include <cstdio>

#include "../qmlui/core/localfavoritestore.h"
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

static QString StorePath()
{
    return QDir(AppPaths::DataDir()).filePath(QStringLiteral("local_favorites.json"));
}

static void WriteText(const QString &path, const QString &text)
{
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(text.toUtf8());
}

static QString ReadAll(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

// 清空单例状态（只能走公开 API：逐个删书、删收藏夹）
static void ResetStore()
{
    LocalFavoriteStore &s = LocalFavoriteStore::I();
    const QVector<LocalFavoriteFolder> folders = s.folders();
    for (const LocalFavoriteFolder &f : folders)
        s.deleteFolder(f.id);
    const QVector<LocalFavoriteBook> books = s.books();
    for (const LocalFavoriteBook &b : books)
        s.removeBook(b.id);
}

static LocalFavoriteBook MakeBook(const QString &id, const QString &title,
                                  const QString &folderId = QString())
{
    LocalFavoriteBook b;
    b.id = id;
    b.title = title;
    b.author = QStringLiteral("作者");
    b.coverUrl = QStringLiteral("https://img/cover.jpg");
    b.dir = QStringLiteral("C:/downloads/") + title;
    b.folderId = folderId;
    b.at = 1700000000;
    return b;
}

// 在数据目录里找一个已存在的书
static bool FindBook(const QString &id, LocalFavoriteBook *out = nullptr)
{
    for (const LocalFavoriteBook &b : LocalFavoriteStore::I().books()) {
        if (b.id == id) {
            if (out)
                *out = b;
            return true;
        }
    }
    return false;
}

int main(int argc, char **argv)
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setApplicationName(QStringLiteral("test_local_favorites"));
    QCoreApplication::setOrganizationName(QStringLiteral("JMComicTest"));
    QCoreApplication app(argc, argv);

    QTemporaryDir dataTmp(QDir(QDir::tempPath())
                              .filePath(QStringLiteral("tmp-fav-XXXXXX")));
    if (!dataTmp.isValid()) {
        std::fprintf(stderr, "FAIL cannot create temp data dir\n");
        return 2;
    }
    // 必须在第一次触碰单例之前设好：单例构造时就会读盘。
    qputenv("JM_DATA_DIR", dataTmp.path().toUtf8());
    qputenv("JM_UI_CONFIG", QDir(dataTmp.path()).filePath("cfg").toUtf8());
    qunsetenv("JM_CACHE_DIR");
    qunsetenv("JM_SESSION_FILE");
    QDir().mkpath(AppPaths::DataDir());
    QDir().mkpath(AppPaths::ConfigDir());

    const QString storePath = StorePath();
    std::printf("dataDir=%s\nstorePath=%s\n", qPrintable(AppPaths::DataDir()),
                qPrintable(storePath));
    CHECK(!AppPaths::DataDir().isEmpty());
    CHECK(QDir(AppPaths::DataDir()).absolutePath() == QDir(dataTmp.path()).absolutePath());
    // 配置目录同样必须落在隔离临时目录内（不读写真实 ui.ini / session.ini）。
    const QString tmpBase = QDir(QDir::tempPath()).absolutePath();
    CHECK(QDir(AppPaths::ConfigDir()).absolutePath()
          == QDir(QDir(dataTmp.path()).filePath("cfg")).absolutePath());
    CHECK(QDir(AppPaths::DataDir()).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive)
          && QDir(AppPaths::ConfigDir()).absolutePath().startsWith(tmpBase, Qt::CaseInsensitive));

    std::printf("== 本地收藏夹（LocalFavoriteStore）==\n");
    ResetStore();

    // ---------------------------------------------------------- 正常
    Begin("FAV-N09 新装机：无文件");
    {
        CHECK(QFileInfo::exists(storePath) == false);
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        CHECK(LocalFavoriteStore::I().folders().isEmpty());
        CHECK(LocalFavoriteStore::I().contains(QStringLiteral("anything")) == false);
    }

    Begin("FAV-N01 加书后落盘并读回");
    {
        ResetStore();
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("100"), QStringLiteral("作品A")));
        CHECK(LocalFavoriteStore::I().books().size() == 1);
        CHECK(LocalFavoriteStore::I().contains(QStringLiteral("100")) == true);
        CHECK(QFileInfo::exists(storePath) == true);
        CHECK(ReadAll(storePath).contains(QStringLiteral("作品A")));

        // 重新读盘：字段必须完整往返
        LocalFavoriteStore::I().load();
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("100"), &b));
        CHECK(b.title == QStringLiteral("作品A"));
        CHECK(b.author == QStringLiteral("作者"));
        CHECK(b.coverUrl == QStringLiteral("https://img/cover.jpg"));
        CHECK(b.dir == QStringLiteral("C:/downloads/作品A"));
        CHECK(b.at == 1700000000);
        CHECK(b.folderId.isEmpty());
    }

    Begin("FAV-N02 同 id 再次添加走合并（不产生两条，保留归属与时间）");
    {
        ResetStore();
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("100"), QStringLiteral("旧标题")));
        LocalFavoriteStore::I().createFolder(QStringLiteral("我的收藏"));
        const QString fid = LocalFavoriteStore::I().folders().first().id;
        LocalFavoriteStore::I().moveBook(QStringLiteral("100"), fid);

        // 第二次添加：只给新标题，其余字段留空
        LocalFavoriteBook update;
        update.id = QStringLiteral("100");
        update.title = QStringLiteral("新标题");
        LocalFavoriteStore::I().addBook(update);

        CHECK(LocalFavoriteStore::I().books().size() == 1);   // 仍然只有一条
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("100"), &b));
        CHECK(b.title == QStringLiteral("新标题"));    // 标题被更新
        CHECK(b.folderId == fid);                      // 归属保留
        CHECK(b.at == 1700000000);                     // 加入时间保留
        CHECK(b.dir == QStringLiteral("C:/downloads/旧标题"));   // 空 dir 保留旧值
        CHECK(b.coverUrl == QStringLiteral("https://img/cover.jpg"));
    }

    Begin("FAV-N03 删除存在的书");
    {
        ResetStore();
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a")));
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("2"), QStringLiteral("b")));
        CHECK(LocalFavoriteStore::I().removeBook(QStringLiteral("1")) == true);
        CHECK(LocalFavoriteStore::I().books().size() == 1);
        CHECK(LocalFavoriteStore::I().contains(QStringLiteral("1")) == false);
        CHECK(LocalFavoriteStore::I().contains(QStringLiteral("2")) == true);
        // 删除必须真的落盘
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().size() == 1);
    }

    Begin("FAV-N04 建收藏夹");
    {
        ResetStore();
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("  待看  ")) == true);   // trim
        CHECK(LocalFavoriteStore::I().folders().size() == 1);
        CHECK(LocalFavoriteStore::I().folders().first().name == QStringLiteral("待看"));
        CHECK(!LocalFavoriteStore::I().folders().first().id.isEmpty());
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("另一个")) == true);
        CHECK(LocalFavoriteStore::I().folders().size() == 2);
        CHECK(LocalFavoriteStore::I().folders().at(0).id
              != LocalFavoriteStore::I().folders().at(1).id);   // id 必须唯一
    }

    Begin("FAV-N05 移动到收藏夹");
    {
        ResetStore();
        LocalFavoriteStore::I().createFolder(QStringLiteral("待看"));
        const QString fid = LocalFavoriteStore::I().folders().first().id;
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a")));
        CHECK(LocalFavoriteStore::I().moveBook(QStringLiteral("1"), fid) == true);
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.folderId == fid);
        // 移动必须落盘
        LocalFavoriteStore::I().load();
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.folderId == fid);
    }

    Begin("FAV-N06 移出收藏夹（folderId 传空串）");
    {
        ResetStore();
        LocalFavoriteStore::I().createFolder(QStringLiteral("待看"));
        const QString fid = LocalFavoriteStore::I().folders().first().id;
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a"), fid));
        CHECK(LocalFavoriteStore::I().moveBook(QStringLiteral("1"), QString()) == true);
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.folderId.isEmpty());   // 回到未归类，但书还在
        CHECK(LocalFavoriteStore::I().books().size() == 1);
    }

    Begin("FAV-N07 删收藏夹时里面的书归回未归类（不能跟着丢）");
    {
        ResetStore();
        LocalFavoriteStore::I().createFolder(QStringLiteral("待看"));
        LocalFavoriteStore::I().createFolder(QStringLiteral("其它"));
        const QString fid = LocalFavoriteStore::I().folders().first().id;
        const QString other = LocalFavoriteStore::I().folders().at(1).id;
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a"), fid));
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("2"), QStringLiteral("b"), fid));
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("3"), QStringLiteral("c"), other));

        CHECK(LocalFavoriteStore::I().deleteFolder(fid) == true);
        CHECK(LocalFavoriteStore::I().folders().size() == 1);
        CHECK(LocalFavoriteStore::I().books().size() == 3);   // 一本都不能少

        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.folderId.isEmpty());    // 归回未归类
        CHECK(FindBook(QStringLiteral("2"), &b));
        CHECK(b.folderId.isEmpty());
        CHECK(FindBook(QStringLiteral("3"), &b));
        CHECK(b.folderId == other);     // 别的收藏夹不受影响

        // 落盘后仍然一致
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().size() == 3);
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.folderId.isEmpty());
    }

    Begin("FAV-N08 多步组合：建夹 → 加书 → 归类 → 改名式更新 → 读回");
    {
        ResetStore();
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("待看")) == true);
        const QString fid = LocalFavoriteStore::I().folders().first().id;
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("第一本")));
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("2"), QStringLiteral("第二本")));
        CHECK(LocalFavoriteStore::I().moveBook(QStringLiteral("1"), fid) == true);
        CHECK(LocalFavoriteStore::I().moveBook(QStringLiteral("2"), fid) == true);

        LocalFavoriteBook update;
        update.id = QStringLiteral("1");
        update.title = QStringLiteral("第一本（改）");
        LocalFavoriteStore::I().addBook(update);

        LocalFavoriteStore::I().load();
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.title == QStringLiteral("第一本（改）"));
        CHECK(b.folderId == fid);
        CHECK(FindBook(QStringLiteral("2"), &b));
        CHECK(b.folderId == fid);
    }

    // ---------------------------------------------------------- 极端
    Begin("FAV-E01 空 id / 纯空白 id 被拒");
    {
        ResetStore();
        LocalFavoriteBook empty;
        empty.title = QStringLiteral("无 id");
        LocalFavoriteStore::I().addBook(empty);
        CHECK(LocalFavoriteStore::I().books().isEmpty());   // 空 id 不能进库

        LocalFavoriteBook blank;
        blank.id = QStringLiteral("   ");
        blank.title = QStringLiteral("空白 id");
        LocalFavoriteStore::I().addBook(blank);
        CHECK(LocalFavoriteStore::I().books().isEmpty());

        CHECK(LocalFavoriteStore::I().contains(QString()) == false);
        CHECK(LocalFavoriteStore::I().removeBook(QString()) == false);
        CHECK(LocalFavoriteStore::I().moveBook(QString(), QStringLiteral("x")) == false);
    }

    Begin("FAV-E02 损坏 JSON 被隔离，且后续写入不覆盖现场");
    {
        ResetStore();
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a")));
        const QString corrupt = QStringLiteral("{ this is not json");
        WriteText(storePath, corrupt);

        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().isEmpty());   // 损坏时不能当空数组继续用

        const QStringList isolated =
            QDir(AppPaths::DataDir()).entryList({QStringLiteral("local_favorites.json.corrupt-*")},
                                                QDir::Files);
        CHECK(!isolated.isEmpty());   // 现场必须被保留
        if (!isolated.isEmpty()) {
            const QString iso = QDir(AppPaths::DataDir()).filePath(isolated.first());
            CHECK(ReadAll(iso) == corrupt);   // 内容原样保留
        }

        // 后续写入不能把保留的损坏现场删掉
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("2"), QStringLiteral("b")));
        const QStringList stillThere =
            QDir(AppPaths::DataDir()).entryList({QStringLiteral("local_favorites.json.corrupt-*")},
                                                QDir::Files);
        CHECK(stillThere.size() == isolated.size());
        CHECK(LocalFavoriteStore::I().books().size() == 1);

        // 清理现场，免得影响后面的用例
        for (const QString &f : stillThere)
            QFile::remove(QDir(AppPaths::DataDir()).filePath(f));
    }

    Begin("FAV-E03 空文件不是损坏（按新装机处理）");
    {
        ResetStore();
        WriteText(storePath, QString());
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        const QStringList isolated =
            QDir(AppPaths::DataDir()).entryList({QStringLiteral("local_favorites.json.corrupt-*")},
                                                QDir::Files);
        CHECK(isolated.isEmpty());   // 空文件不能被当成损坏去隔离

        // 纯空白文件同理
        WriteText(storePath, QStringLiteral("   \n\t "));
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        CHECK(QDir(AppPaths::DataDir())
                  .entryList({QStringLiteral("local_favorites.json.corrupt-*")}, QDir::Files)
                  .isEmpty());
    }

    Begin("FAV-E04 字段类型错误与缺字段");
    {
        ResetStore();
        const QJsonObject root{
            {QStringLiteral("folders"),
             QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("1")},
                                    {QStringLiteral("name"), QStringLiteral("正常")}},
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("缺 id")}},
                        QJsonObject{{QStringLiteral("id"), QStringLiteral("2")}},
                        QJsonValue(42)}},
            {QStringLiteral("books"),
             QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("10")},
                                    {QStringLiteral("title"), QStringLiteral("正常")},
                                    {QStringLiteral("at"), QStringLiteral("不是数字")}},
                        QJsonObject{{QStringLiteral("title"), QStringLiteral("缺 id")}},
                        QJsonValue(QStringLiteral("字符串元素"))}},
        };
        WriteText(storePath, QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
        LocalFavoriteStore::I().load();

        // 只有 id 与 name 都有的收藏夹才进列表
        CHECK(LocalFavoriteStore::I().folders().size() == 1);
        if (!LocalFavoriteStore::I().folders().isEmpty())
            CHECK(LocalFavoriteStore::I().folders().first().name == QStringLiteral("正常"));
        // 只有带 id 的书才进列表；at 是字符串时 toDouble() 得到 0
        CHECK(LocalFavoriteStore::I().books().size() == 1);
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("10"), &b));
        CHECK(b.title == QStringLiteral("正常"));
        CHECK(b.at == 0);
        CHECK(b.folderId.isEmpty());
    }

    Begin("FAV-E05 超长 + Unicode / emoji / RTL / 注入载荷原样保存");
    {
        ResetStore();
        const QString huge(100000, QChar(0x957F));   // 10 万个「长」
        const QString unicode = QStringLiteral("测试🎌 مرحبا e\u0301 \u200F");
        const QString inject =
            QStringLiteral("<script>alert(1)</script>'; DROP TABLE x;-- ../../etc/passwd");

        LocalFavoriteBook b1 = MakeBook(QStringLiteral("1"), huge);
        LocalFavoriteBook b2 = MakeBook(QStringLiteral("2"), unicode);
        LocalFavoriteBook b3 = MakeBook(QStringLiteral("3"), inject);
        LocalFavoriteStore::I().addBook(b1);
        LocalFavoriteStore::I().addBook(b2);
        LocalFavoriteStore::I().addBook(b3);
        CHECK(LocalFavoriteStore::I().createFolder(inject) == true);
        CHECK(LocalFavoriteStore::I().createFolder(unicode) == true);

        LocalFavoriteStore::I().load();
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1"), &b));
        CHECK(b.title == huge);       // 超长不截断
        CHECK(FindBook(QStringLiteral("2"), &b));
        CHECK(b.title == unicode);    // Unicode 原样
        CHECK(FindBook(QStringLiteral("3"), &b));
        CHECK(b.title == inject);     // 注入载荷按纯文本保存
        CHECK(LocalFavoriteStore::I().folders().size() == 2);
    }

    Begin("FAV-E06 收藏夹重名 / 空名 / 纯空白名被拒");
    {
        ResetStore();
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("待看")) == true);
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("待看")) == false);   // 重名
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("  待看  ")) == false);   // trim 后重名
        CHECK(LocalFavoriteStore::I().createFolder(QString()) == false);
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("   ")) == false);
        CHECK(LocalFavoriteStore::I().folders().size() == 1);
    }

    Begin("FAV-E07 收藏夹 id 单调递增，不复用已删 id");
    {
        ResetStore();
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("A")) == true);
        const QString idA = LocalFavoriteStore::I().folders().first().id;
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("B")) == true);
        const QString idB = LocalFavoriteStore::I().folders().at(1).id;
        CHECK(idA != idB);

        CHECK(LocalFavoriteStore::I().deleteFolder(idB) == true);
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("C")) == true);
        const QString idC = LocalFavoriteStore::I().folders().at(1).id;
        // 新建的收藏夹不能拿到已删除的 idB（否则落盘里的旧引用会串）
        CHECK(idC != idB);
        CHECK(idC.toLongLong() > idB.toLongLong());
    }

    Begin("FAV-E08 大体积（2000 本 + 100 个收藏夹）往返");
    {
        ResetStore();
        QVector<QString> folderIds;
        for (int i = 0; i < 100; ++i) {
            CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("夹%1").arg(i)) == true);
            folderIds.append(LocalFavoriteStore::I().folders().last().id);
        }
        for (int i = 0; i < 2000; ++i) {
            LocalFavoriteBook b = MakeBook(QString::number(i), QStringLiteral("作品%1").arg(i),
                                           folderIds.at(i % folderIds.size()));
            LocalFavoriteStore::I().addBook(b);
        }
        CHECK(LocalFavoriteStore::I().books().size() == 2000);
        CHECK(LocalFavoriteStore::I().folders().size() == 100);

        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().size() == 2000);
        CHECK(LocalFavoriteStore::I().folders().size() == 100);
        LocalFavoriteBook b;
        CHECK(FindBook(QStringLiteral("1999"), &b));
        CHECK(b.title == QStringLiteral("作品1999"));
        CHECK(b.folderId == folderIds.at(1999 % 100));
    }

    Begin("FAV-E09 操作不存在的对象返回 false 而不崩");
    {
        ResetStore();
        CHECK(LocalFavoriteStore::I().removeBook(QStringLiteral("不存在")) == false);
        CHECK(LocalFavoriteStore::I().deleteFolder(QStringLiteral("不存在")) == false);
        CHECK(LocalFavoriteStore::I().deleteFolder(QString()) == false);
        CHECK(LocalFavoriteStore::I().moveBook(QStringLiteral("不存在"), QStringLiteral("x")) == false);
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        CHECK(LocalFavoriteStore::I().folders().isEmpty());
    }

    Begin("FAV-E10 重复提交（幂等）：同一本书连加 50 次");
    {
        ResetStore();
        for (int i = 0; i < 50; ++i)
            LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("dup"), QStringLiteral("同名")));
        CHECK(LocalFavoriteStore::I().books().size() == 1);
        for (int i = 0; i < 50; ++i)
            CHECK(LocalFavoriteStore::I().removeBook(QStringLiteral("dup")) == (i == 0));
        CHECK(LocalFavoriteStore::I().books().isEmpty());
    }

    Begin("FAV-E11 文件被截断成半个 JSON");
    {
        ResetStore();
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("1"), QStringLiteral("a")));
        const QString full = ReadAll(storePath);
        WriteText(storePath, full.left(full.size() / 2));
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        const QStringList isolated =
            QDir(AppPaths::DataDir()).entryList({QStringLiteral("local_favorites.json.corrupt-*")},
                                                QDir::Files);
        CHECK(!isolated.isEmpty());
        for (const QString &f : isolated)
            QFile::remove(QDir(AppPaths::DataDir()).filePath(f));
    }

    Begin("FAV-E12 根是数组不是对象");
    {
        ResetStore();
        WriteText(storePath, QStringLiteral("[1,2,3]"));
        LocalFavoriteStore::I().load();
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        CHECK(LocalFavoriteStore::I().folders().isEmpty());
        const QStringList isolated =
            QDir(AppPaths::DataDir()).entryList({QStringLiteral("local_favorites.json.corrupt-*")},
                                                QDir::Files);
        CHECK(!isolated.isEmpty());
        for (const QString &f : isolated)
            QFile::remove(QDir(AppPaths::DataDir()).filePath(f));
    }

    Begin("FAV-E13 落盘路径被目录占位（QSaveFile 写失败）时不崩、内存态仍可用");
    {
        ResetStore();
        // 直接让 local_favorites.json 这个目标路径被同名目录占住：
        //   * 不改 JM_DATA_DIR（它是可写临时目录，改坏只会触发 AppPaths::DataDir()
        //     回退到别的可写目录，QSaveFile 反而能写成功）；
        //   * LocalFavoriteStore::path() 每次都会重取 AppPaths::DataDir() 并拼上
        //     local_favorites.json，所以落盘目标正好是这个目录，QSaveFile 打开/提交
        //     必然失败，真实覆盖写失败路径。
        QFile::remove(storePath);   // 上一用例可能已把损坏文件隔离走，不存在也正常
        CHECK(QFileInfo::exists(storePath) == false);
        CHECK(QDir().mkpath(storePath));
        CHECK(QFileInfo(storePath).isDir());

        // 写入会真实失败（QSaveFile 无法落到目录目标），但接口不能崩
        LocalFavoriteStore::I().addBook(MakeBook(QStringLiteral("ro"), QStringLiteral("只读")));
        CHECK(LocalFavoriteStore::I().books().size() == 1);   // 内存态仍然可用
        CHECK(LocalFavoriteStore::I().contains(QStringLiteral("ro")) == true);
        CHECK(LocalFavoriteStore::I().createFolder(QStringLiteral("夹")) == true);
        CHECK(LocalFavoriteStore::I().removeBook(QStringLiteral("ro")) == true);
        CHECK(LocalFavoriteStore::I().books().isEmpty());
        CHECK(LocalFavoriteStore::I().folders().size() == 1);

        // 失败后磁盘不能被破坏：占位目录原样还在，没有半写文件，也没有
        // QSaveFile 的临时文件（local_favorites.json.<随机后缀>）残留。
        CHECK(QFileInfo(storePath).isDir());
        const QStringList leftovers =
            QDir(AppPaths::DataDir())
                .entryList({QStringLiteral("local_favorites.json.*")}, QDir::Files);
        CHECK(leftovers.isEmpty());
        CHECK(QDir(storePath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());

        // 撤销占位后落盘恢复正常：下一次写入能把完整 JSON 真正写回文件
        CHECK(QDir().rmdir(storePath));
        CHECK(LocalFavoriteStore::I().deleteFolder(
                  LocalFavoriteStore::I().folders().first().id) == true);
        CHECK(QFileInfo(storePath).isFile());
        const QString disk = ReadAll(storePath);
        CHECK(disk.contains(QStringLiteral("\"nextFolderId\"")));
        CHECK(disk.contains(QStringLiteral("\"folders\":[]")));
    }

    ResetStore();

    std::printf("\nPASS %d / FAIL %d / SKIP 0\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
