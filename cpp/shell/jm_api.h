// C3：禁漫移动端 API 的 C++ 客户端（网络收编）。
//
// 与 Python 版的关系：
//   * 加解密常量/算法照搬 jmcomic 2.7.7（见 jm_crypto.h 头注释的出处）；
//   * 请求头、token 派生、域名轮换、接口路径照搬 src/server/req.py + JmApiClient；
//   * 但**不再需要 Python 子进程**：一次请求只有一次 QNetworkAccessManager 往返。
//
// 设计约束（都是踩过的坑）：
//   * NetClient 是单通道（一次只有一个在飞请求），所以本类内部排队，不做并发；
//   * 域名轮换只在"网络层失败"时发生：4xx/5xx 说明已经连上了，换域名只会更慢；
//   * /chapter_view_template 用的是另一套 secret，且返回 HTML 不是 JSON —— 单独处理；
//   * 解密失败必须显式失败（ok=false），绝不把空字符串当 JSON 往上抛。
#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "jm_crypto.h"
#include "net_client.h"

struct JmComicItem
{
    QString id;
    QString name;
    QString author;
    QString category;
    QString cover;
};

// /promote 的一个区块（首页除"最新上传"外的每个 tab）
struct JmHomeBlock
{
    QString id;
    QString title;
    QString type;        // novels / library 等，UI 侧会过滤
    QString slug;
    QString filterVal;
    QVector<JmComicItem> items;
};

struct JmChapter
{
    QString id;
    QString name;
    QString sort;
};

// /forum 返回的一条子评论（replys 数组里的元素）。
// 字段与父评论同源（Python ToolUtil.ParseBookComment 对 replys 逐条构造 CommentInfo），
// 只是没有 albumId/albumName —— 子评论挂在父评论下，不重复带作品信息。
struct JmCommentReply
{
    QString id;        // CID
    qint64 uid = 0;
    QString user;      // username
    QString levelName; // expinfo.level_name
    int level = 0;
    QString content;
    int likes = 0;
    qint64 addTime = 0;
};

// /forum（mode=undefined & uid=<uid>）返回的一条评论。
// 字段对应 Python ToolUtil.ParseBookComment：CID/UID/username/content/likes/addtime
// 以及外层的 expinfo.level_name、关联作品 name/AID。
// replys（子评论）在这里一并收下：回复某条评论走 POST /comment 的 comment_id，
// 服务端把新回复挂在父评论的 replys 里，不解析出来用户会看不到自己刚发的回复。
struct JmComment
{
    QString id;        // CID
    qint64 uid = 0;
    QString user;      // username
    QString levelName; // expinfo.level_name
    int level = 0;
    QString content;
    int likes = 0;
    qint64 addTime = 0;
    QString albumId;   // AID：点评论可回到对应作品
    QString albumName; // name
    QVector<JmCommentReply> replies;
};

// /favorite 的 folder_list 字段里的一个收藏夹。
// 对应 Python ToolUtil.ParseFavoritesReq2：folderDict[v["name"]] = v["FID"]。
struct JmFavoriteFolder
{
    QString id;   // FID
    QString name; // 服务端收藏夹名
};

// /login 返回的账号资料。字段与 Python 版 ToolUtil.ParseLogin2 一一对应：
//   uid / username / level_name / level / coin / album_favorites /
//   album_favorites_max / exp / nextLevelExp
// 侧栏"J Coins / 等级 / 收藏数"与登录页状态行都只认这一份数据——之前只取了
// username/uid，把其余字段丢掉，界面就只能硬编码 0（用户报的"登录后没有账号数据"）。
struct JmUserInfo
{
    qint64 uid = 0;
    QString name;         // username
    QString levelName;    // level_name（服务端称号）
    int level = 0;
    int coins = 0;        // coin
    int favorites = 0;    // album_favorites
    int favoritesMax = 0; // album_favorites_max
    int exp = 0;
    int nextExp = 0;      // nextLevelExp
    // 响应里是否真的带账号字段：老账号/异常响应可能只有 s+username，
    // 此时 UI 保留缓存值，不能拿 0 覆盖（否则又变成"数据全是 0"）。
    bool hasProfile = false;
};

// /categories 返回的一个分类。字段对应 Python ToolUtil.ParseCategory2：
//   categories[]      → id / name / slug / type / total_albums
//   sub_categories[]  → CID / name / slug
// slug 是 /categories/filter 的 c 参数；子分类的过滤值是 "<父 slug>_<子 slug>"
// （Python CategoryView.GetSlug），子分类 slug 为空时退回父 slug。
struct JmCategory
{
    QString id;
    QString name;
    QString slug;
    QString type;
    int total = 0;
    QVector<JmCategory> subs;
};

// /categories 的 blocks[]：一组「标题 + 关键词」，点击后等价于按关键词搜索。
struct JmCategoryBlock
{
    QString title;
    QStringList keywords;
};

struct JmAlbum
{
    QString id;
    QString name;
    QString author;
    QString description;
    QString cover;
    QStringList tags;
    QVector<JmChapter> chapters;
    // /album 的 total_photos：单章节作品的页数只在这里有，series 是空数组。
    // 仅用于日志与"是否真的是空本子"的判定，不参与界面排版。
    int totalPhotos = 0;
    // ---- 详情页扩展信息（字段名与 Python ToolUtil.ParseBookInfo2 逐字对齐）----
    int likes = 0;          // likes
    int views = 0;          // total_views
    int commentTotal = 0;   // comment_total
    int price = 0;          // price（0 = 免费）
    bool purchased = false; // purchased
    bool favorite = false;  // is_favorite
    bool liked = false;     // liked（移动端 2.1.15 起返回，点赞态）
    QString seriesId;       // series_id：章节 ID 会指向所属本子，"0" = 本身就是本子
    QStringList works;      // works
    QStringList actors;     // actors
};

struct JmChapterDetail
{
    QString id;
    QString name;
    QString scrambleId;
    QStringList images;          // 完整可下载 URL
    QVector<JmChapter> siblings;  // 同本子的其它章节（接口 series 字段）
};

class JmApi : public QObject
{
    Q_OBJECT
public:
    explicit JmApi(NetClient *net, QObject *parent = nullptr);

    // 默认域名表与 jmcomic 的 DOMAIN_API_LIST 一致（顺序固定，便于日志复现）
    static QStringList DefaultDomains();
    static QStringList DefaultImageDomains();

    QString Domain() const { return domains_.value(index_); }
    void SetDomains(const QStringList &domains);

    // 图片 CDN 与 API 域名是两套：某个 CDN 在特定网络下会连不上（实测
    // cdn-msp.jmapiproxy1.cc 在部分网络直接超时，jmapiproxy2.cc 正常），
    // 所以下载失败时按这张表轮换并重建 URL。
    QString ImageDomain() const { return imageDomains_.value(imageIndex_); }
    void RotateImageDomain();

    // 分流线路：MainWindow 按 ProxyConfig 的"接口线路/图床线路"设置进来。
    void SetImageDomains(const QStringList &domains);

    // 节点 IP 覆盖（等价 curl --resolve）：仅当接口线路是 CDN 线路时由外壳打开。
    void SetNodeOverride(const QString &ip, bool enabled);
    // US 反代线路（Python server.py __DealHeaders）：
    // https://<原 host>/<path> → https://<proxyHost>/<原 host>/<path>
    // 传空 proxyHost 关闭。反代与节点覆盖互斥，由 ProxyConfig::ResolveRoute 裁决。
    void SetProxyRoute(const QString &proxyHost, const QString &originHost);

    // 一次只跑一个；重复调用会排队。
    void FetchSetting();
    // 高级筛选与 Python GetSearchReq2 逐字对齐：
    //   o           排序：mr 最新 / mv 最多点击 / mp 最多图片 / tf 最多收藏
    //   search_type site | work | author | tag | character（空 = 不带该参数）
    //   y / m       年 / 月（空 = 不带该参数）
    // 空值一律不带参数：服务端对空 search_type / y / m 的处理与"不带"并不等价。
    void Search(const QString &keyword, int page = 1, const QString &orderBy = QStringLiteral("mr"),
                int token = 0, const QString &searchType = QString(),
                const QString &year = QString(), const QString &month = QString());
    // allowRedirect：传章节 ID 时自动重定向到父本子（Python 2.7.10 的
    // get_album_detail(allow_redirect=True)）。判据是 album.series_id 不为
    // "0"/空/自身；重定向后不再二次重定向（防环）。
    void FetchAlbum(const QString &albumId, bool allowRedirect = true);
    void FetchChapter(const QString &chapterId);
    // JM 车号归一化（Python JmcomicText.parse_to_jm_id）：
    //   "43210" -> 原样；"JM43210"/"jm43210" -> "43210"；
    //   "https://.../photo/412038"、".../album/?id=412038" -> "412038"；
    //   识别不出时返回 trim 后的原串（保持旧行为，不抛异常）。
    static QString NormalizeId(const QString &raw);
    // 纯函数：/album 响应里的 series_id 是否要求重定向到父本子
    // （"0"/空/等于请求的 albumId = 不需要）。
    static bool AlbumNeedsRedirect(const QString &seriesId, const QString &albumId);
    // 纯函数：点分版本号比较（Python JmcomicText.compare_versions）。
    // v1>v2 返回 1，相等 0，v1<v2 返回 -1；任一段非数字按 0 处理。
    static int CompareVersions(const QString &v1, const QString &v2);
    void Login(const QString &username, const QString &password);
    // 线路级失败判定（决定要不要换域名重试）：
    //   * 传输层失败（超时 / 连接被重置 / DNS 失败）一律算；
    //   * /login 没有会话可失效，它收到的 HTTP 401 只能是线路 / 边缘节点问题
    //     （实测节点线路直接回 401 + 100B 正文），必须换域名重试，而不是把
    //     "http 401" 原样丢给用户。
    // 其余 4xx/5xx 一律不算：服务端已经应答，换域名只会更慢。
    static bool IsLineFailure(const QString &path, const NetResult &r);
    // 这次请求要不要带会话 Cookie（AVS）：
    //   * /login 一律不带——带着一个已失效的 AVS 去登录，边缘节点会直接回 HTTP 401
    //     （Python 的 LoginReq2 在发 /login 前同样显式 pop 掉 authorization）；
    //   * 其它接口：调用方允许带会话（withSession）且确实持有 AVS 时才带。
    static bool ShouldSendSession(const QString &path, bool withSession, bool hasAvs);
    // 账号/会话相关接口必须直连，不能走 US 反代：反代不转发 AVS Cookie，
    // /favorite 等会回 401，重启后的会话探测会被误判为失效。
    static bool NeedsDirectSession(const QString &path);
    // 队列是否已排空（没有任何在途或排队的请求）。只读状态，不改变行为；
    // 回归门禁用它判断"可以发下一条请求了"，避免靠猜等待时长。
    bool Idle() const;
    // 回归/单测观测：自上次调用以来通过 Enqueue 入队的请求路径序列（只记录带
    // tracePath 标签的入口：启动预热 / 首屏 / 搜索）。只读观测，不改变网络行为。
    QStringList TakeRequestQueueTrace();
    // 收藏列表：GET /favorite?page&o=mr&folder_id=<fid>&lang
    // folder_id 缺省 "0"（Python GetFavoritesReq2 的默认值，=「全部」），
    // 旧调用方 FavoriteFolder(1) / FavoriteFolder(0) 语义不变。
    void FavoriteFolder(int page = 1, const QString &folderId = QStringLiteral("0"));
    // 收藏：移动端 /favorite 是 Toggle 接口。expectedType 非空时校验服务端返回的
    // type（add/remove）；不一致且 rollbackWhenMismatch=true 时再发一次请求回滚，
    // 与 Python 2.7.15 的 toggle_favorite_album(rollback_when_mismatch=True) 一致。
    // folderId 非空且不等于 "0"：收藏成功后继续 type=move 移入指定收藏夹
    // （Python add_favorite_album(album_id, folder_id=...) 的两步语义）。
    void FavoriteAdd(const QString &albumId, const QString &folderId = QString(),
                     const QString &expectedType = QStringLiteral("add"),
                     bool rollbackWhenMismatch = true);
    // Jcoin 购买本作品：POST /coin_buy_comics body: id=<albumId>
    // （Python GetBuyComicsReq2；服务端文案原样回传）
    void BuyAlbum(const QString &albumId);

    // ---- 多收藏夹（与 Python AddFavoritesFoldReq2 / DelFavoritesFoldReq2 /
    //      MoveFavoritesFoldReq2 逐字对齐：同一条 POST /favorite_folder，
    //      用 type=add|del|move 区分）----
    //   add : folder_name=<name>
    //   del : folder_id=<fid>
    //   move: folder_id=<fid> & aid=<albumId>   （fid 传空串 = 移回「全部」，与 Python 一致）
    //   edit: folder_id=<fid> & folder_name=<name>（2.7.15 的 rename_favorite_folder）
    // 服务端响应是 ParseMsgReq2 的 {status, msg}：status=="ok" 才算成功。
    // 重命名按 2.7.7 的旧判断曾被写成「上游没有」，2.7.15 已补上 type=edit。
    void FavoriteFolderAdd(const QString &name);
    void FavoriteFolderDelete(const QString &folderId);
    void FavoriteFolderMove(const QString &albumId, const QString &folderId);
    void FavoriteFolderRename(const QString &folderId, const QString &name);
    // 回归/单测：把 /favorite 解密后的明文里的 folder_list 解析出来（不发网络请求）
    static QVector<JmFavoriteFolder> ParseFavoriteFoldersPayload(const QByteArray &plain);
    // 回归/单测：把一条原始 /favorite 响应（HTTP 状态码 + 正文；正文是服务端
    // 信封原文，code=200 的 data 用对应 ts 加密）直接送进真实 Unwrap → 解析 →
    // FavoriteReady / FavoriteFolderListReady 信号链路（不发任何网络请求）。
    // 成功/失败/401 都走与线上完全相同的处理入口（FavoriteFolder 的回调体）。
    void DeliverFavoriteResponseForTest(int httpStatus, const QByteArray &body,
                                        const QString &ts);

    // ---- 云端记录 / 我的评论（与 Python GetHistoryReq2 / GetMyCommentReq2 对齐）----
    // GET /watch_list?page=N        账号的跨设备观看记录，匿名访问返回 code=401
    // GET /forum?mode=undefined&uid=<uid>&page=N&lang=cn  本人评论
    // 两者响应体形状与 /favorite 同源（data 段解密后是 {list,total}），因此共用
    // 同一套条目解析；401 走与收藏一致的"会话失效"收口。
    void FetchWatchList(int page = 1);
    void FetchMyComments(int page = 1);
    // GET /serialization?type=<all|manga|hanman>&date=<0..7>&page=N&lang=cn
    // date=0 表示"全部"，1~7 = 周一~周日（与 Python index_view 的 weekBox 同义）。
    // 响应形状同样是 {list,total}，与观看记录共用解析。
    void FetchSerialization(int day, const QString &type, int page = 1);
    // 分类树：GET /categories?lang=cn（Python GetCategoryReq2）
    void FetchCategories();
    // 分类筛选：GET /categories/filter?c=<slug>&o=<sort>&page=N&lang=cn
    // （Python GetSearchCategoryReq2）。slug 为空 = 不带 c 参数（服务端默认全部）。
    // 响应是 {content,total}，与 /search 同形状，因此复用搜索的条目解析。
    void FetchCategoryFilter(const QString &slug, int page = 1,
                             const QString &orderBy = QStringLiteral("mr"));
    // 回归/单测：/categories 与 /categories/filter 的明文解析（不发网络请求）
    static QVector<JmCategory> ParseCategoriesPayload(const QByteArray &plain,
                                                      QVector<JmCategoryBlock> *blocks,
                                                      bool *ok);
    static QVector<JmComicItem> ParseCategoryFilterPayload(const QByteArray &plain, int *total,
                                                           bool *ok);
    // 作品评论：GET /forum?mode=manhua&aid=<id>&page&lang ；POST /comment (aid, comment, comment_id)
    // 列表形状与 /watch_list 同源（{list,total}），评论字段由 ParseCommentListPayload 解析。
    void FetchComments(const QString &albumId, int page = 1);
    // 全站评论：GET /forum?mode=<all|manhua|chat>&page&lang（**不带 aid**）。
    // 与 Python GetCommentReq2(bookId="") 一致：bookId 为空时请求里不出现 aid，
    // 服务端据此返回全站评论而不是某部作品的评论。
    void FetchForum(int page = 1, const QString &mode = QStringLiteral("all"));
    // replyTo 非空 = 回复某条评论（Python SendCommentReq2 的 comment_id 分支）。
    void SendComment(const QString &albumId, const QString &text, const QString &replyTo = QString());
    // 回归/单测：解密后的明文 -> 列表（不发网络请求）
    static QVector<JmComicItem> ParseItemListPayload(const QByteArray &plain, int *total,
                                                     bool *ok);
    static QVector<JmComment> ParseCommentListPayload(const QByteArray &plain, int *total,
                                                      bool *ok);
    // 回归/单测：把 /login 解密后的明文解析成账号资料（不发网络请求）。
    static JmUserInfo ParseLoginPayload(const QByteArray &plain);
    // 回归/单测：/album 与 /chapter 解密后的明文 -> 界面模型（不发网络请求）。
    // albumId / chapterId 是请求参数，用于响应缺 id 时回填，保证"切作品/切章"的
    // 迟到响应判定有依据；imageDomain 用于拼封面与页图的 CDN 前缀。
    static JmAlbum ParseAlbumPayload(const QByteArray &plain, const QString &albumId,
                                     const QString &imageDomain);
    static JmChapterDetail ParseChapterPayload(const QByteArray &plain, const QString &chapterId,
                                               const QString &imageDomain);

    // ---- 每日签到（打卡）----
    // GET  /daily?user_id=<uid>   取签到信息（daily_id + 本月已签记录）
    // POST /daily_chk             body: user_id & daily_id
    // 与 Python 版 src/server/req.py 的 GetDailyReq2 / SignDailyReq2 一致。
    void FetchDailySign();
    void SignDaily();
    // 补签：POST /daily_chk 带 date=YYYY-MM-DD（Python SignDailyReq2 的 date 分支）。
    // 上限由服务端下发（makeup_limit / makeup_used），本地只做「已用完就拒绝」。
    void SignDailyAgain(const QString &date);
    bool SignedToday() const { return signedToday_; }
    // 本月补签上限与已用次数（/daily 的 makeup_limit / makeup_used）
    int MakeupLimit() const { return makeupLimit_; }
    int MakeupUsed() const { return makeupUsed_; }
    // 本月签到记录：key = 日（1..31），value = 是否已签
    QMap<int, bool> SignRecord() const { return signRecord_; }
    // 纯函数：挑一个可补签的日子（最早一个「未签且不晚于今天」的日），没有返回 0
    static int PickMakeupDay(const QMap<int, bool> &record, int today);
    // 纯函数：把年月日拼成服务端要的 "YYYY-MM-DD"
    static QString MakeupDate(int year, int month, int day);
    // 纯函数：重复打卡文案识别（Python JmUserClient.DAILY_ALREADY_CHECKED_IN_KEYWORDS）。
    // 简体/繁体/"已完成"等变体都算「今天已签到」，不能当失败。
    static bool IsAlreadySignedMsg(const QString &msg);
    // 纯函数：剥 UTF-8 BOM（Python 2.7.8 的 try_parse_json_object）。
    static QByteArray StripBom(const QByteArray &plain);
    qint64 Uid() const { return uid_; }
    // 会话恢复：AVS 与 uid 一起落库，冷启动后打卡仍可用
    void SetUid(qint64 uid) { uid_ = uid; }

    // 首页：/promote 返回全部推荐区块；/latest 返回"最新上传"。
    // 两者都是 data 段解密后的 JSON 数组（见 Python ToolUtil.ParseIndex2/ParseLatest2）。
    void FetchPromote(int page = 0);
    void FetchLatestPage(int page = 0);

    QString AppVersion() const { return appVersion_; }
    QString UserName() const { return userName_; }
    // UA 钩子：外壳（UA 池）注册后每次请求都用它给的 UA；不注册时用内置默认 UA。
    // 用钩子而不是直接依赖 ui/ua_pool，是为了让 jm_api 保持与 UI 层解耦
    // （Android 骨架 c1shell 只链内核，不该被 UA 池的落库依赖拖进来）。
    using UaProvider = std::function<QString()>;
    void SetUserAgentProvider(UaProvider provider);
    bool LoggedIn() const { return !avs_.isEmpty(); }
    QByteArray Avs() const { return avs_; }

    // 启动时恢复上次登录：AVS 来自 session.ini，之后所有请求自动带 Cookie。
    void RestoreSession(const QByteArray &avs, const QString &userName);
    // 主动退出登录：清掉进程内 AVS/uid/展示名，保证后续请求不再带旧 Cookie。
    void ClearSession();

signals:
    void SettingReady(bool ok, const QString &version, const QString &error);
    // token：调用方（SearchVm）用来丢弃迟到响应；其他调用方传默认 0 即可。
    void SearchReady(bool ok, const QVector<JmComicItem> &items, int total, int page,
                     const QString &error, int token);
    void AlbumReady(bool ok, const JmAlbum &album, const QString &error);
    void ChapterReady(bool ok, const JmChapterDetail &chapter, const QString &error);
    void LoginReady(bool ok, const JmUserInfo &user, const QString &error);
    void FavoriteReady(bool ok, const QVector<JmComicItem> &items, int total, const QString &error);
    // 带 folderId 与 folder_list 的收藏列表：书架页用它做「收藏夹切换」，
    // 并按 folderId 丢弃过期响应（快速切收藏夹会连发两次）。
    // FavoriteReady 保持原样，避免动到其它目标的接线。
    void FavoriteFolderListReady(bool ok, const QVector<JmComicItem> &items, int total,
                                 const QString &folderId,
                                 const QVector<JmFavoriteFolder> &folders, const QString &error);
    // 收藏夹 add/del/move 的统一结果：ok 时 message 是服务端 msg 文案。
    void FavoriteFolderOpReady(bool ok, const QString &message, const QString &error);
    // 加/取消收藏：与列表分开，避免"谁在飞"只能靠一个 int 猜（列表请求把
    // 加收藏的响应当成自己的，刷新收藏页时会出现空列表/错提示）。
    void FavoriteAddReady(bool ok, const QString &albumId, const QString &error);
    // 观看记录：page 原样带回，调用方据此丢弃过期响应（快速切页会并发两页）
    void WatchListReady(bool ok, const QVector<JmComicItem> &items, int total, int page,
                        const QString &error);
    void MyCommentsReady(bool ok, const QVector<JmComment> &items, int total, int page,
                         const QString &error);
    void SerializationReady(bool ok, const QVector<JmComicItem> &items, int total, int page,
                            int day, const QString &error);
    // 分类树与筛选结果：slug 原样带回，调用方据此丢弃过期响应（快速切分类会连发）
    void CategoriesReady(bool ok, const QVector<JmCategory> &categories,
                         const QVector<JmCategoryBlock> &blocks, const QString &error);
    void CategoryFilterReady(bool ok, const QVector<JmComicItem> &items, int total, int page,
                             const QString &slug, const QString &error);
    void CommentsReady(bool ok, const QVector<JmComment> &items, int total, int page,
                       const QString &albumId, const QString &error);
    // 全站评论：mode 原样带回，调用方据此丢弃过期响应（快速切「所有/漫画/闲聊」会连发）
    void ForumReady(bool ok, const QVector<JmComment> &items, int total, int page,
                    const QString &mode, const QString &error);
    void CommentSendReady(bool ok, const QString &message, const QString &error);
    // 会话失效（服务端 code 401）：AVS 已不可用，外壳必须清登录态并提示重新登录。
    // 实测 /favorite 匿名访问返回 {"code":401,"errorMsg":"請先登入會員"}。
    void SessionExpired(const QString &message);
    // 签到信息：signedToday 为"今天已打卡"，dailyId 为服务端下发的签到活动 id
    void DailyReady(bool ok, bool signedToday, int dailyId, const QString &message,
                    const QString &error);
    // 打卡结果：ok 表示签到成功（重复打卡也算成功，文案由 message 带回）
    void SignReady(bool ok, const QString &message, const QString &error);
    // 补签结果（与当日签到分开，避免两条在飞的操作互相把对方的响应当成自己的）
    void SignAgainReady(bool ok, const QString &message, const QString &error);
    // 签到详情：补签上限 / 已用次数 + 本月签到记录（补签界面用）
    void DailyDetailReady(bool ok, int dailyId, int makeupLimit, int makeupUsed,
                          const QMap<int, bool> &record, const QString &error);
    // Jcoin 购买结果
    void BuyReady(bool ok, const QString &message, const QString &error);
    void PromoteReady(bool ok, const QVector<JmHomeBlock> &blocks, const QString &error);
    void LatestReady(bool ok, const QVector<JmComicItem> &items, int page, const QString &error);
    void Log(const QString &line);

private:
    using Job = std::function<void()>;
    // 第二个参数是本次尝试实际使用的 ts：域名轮换后 ts 会变，解密必须用对应的那个，
    // 否则解出来是乱码（这个坑在 Python 版里表现为"偶发解密失败"）。
    using Handler = std::function<void(const NetResult &, const QString &ts)>;

    void Enqueue(const Job &job, const QString &tracePath = QString());
    // 登录/收藏这类"用户正在等"的请求插队：首页拉取可能正占着单通道，
    // 不插队的话点登录后要等前面 20~40s 的请求跑完（真机实测）。
    void EnqueueFront(const Job &job, const QString &tracePath = QString());
    void Pump();
    // /favorite 响应处理（真实 Unwrap + 解析 + 信号发射）。FavoriteFolder 的网络
    // 回调与 DeliverFavoriteResponseForTest 共用这一份实现。
    void HandleFavoriteFolderResponse(int page, const QString &fid, const NetResult &r,
                                      const QString &ts);
    // POST /favorite_folder 的公共实现：type 之外的业务字段由 form 给出。
    void FavoriteFolderOp(const QString &type, const QVector<QPair<QString, QString>> &form,
                          int retries = 1);
    // retries：NetClient 的额外尝试次数（总尝试 1+retries）。非幂等写操作
    // （收藏 toggle / 新建收藏夹 / 评论 / 购买 / 签到）必须传 0，避免超时重发
    // 导致评论重复、收藏状态反转（Python 2.7.15 对 fetchPost 一律不重试）。
    void Request(const QString &path, const QVector<QPair<QString, QString>> &query,
                 const Handler &handler, bool post = false, const QByteArray &body = QByteArray(),
                 const QString &secret = QString(), qint64 maxBytes = 512 * 1024,
                 bool withSession = true, int retries = 1);
    void FetchAlbumAttempt(const QString &albumId, bool allowRedirect);
    void FetchChapterAttempt(const QString &chapterId, int emptyRetries);
    using ToggleDone = std::function<void(bool ok, const QString &msg, const QString &error)>;
    void PostFavoriteToggle(const QString &aid, const QString &expectedType, bool rollback,
                            const ToggleDone &done);
    void RotateDomain(const QString &why);
    QString Ts() const;
    QByteArray Unwrap(const NetResult &r, const QString &ts, QString *error,
                      int *code = nullptr) const;

    NetClient *net_ = nullptr;
    QStringList domains_;
    QStringList imageDomains_;
    int index_ = 0;
    int imageIndex_ = 0;
    QVector<Job> jobs_;
    bool pumping_ = false;
    Handler handler_;
    QStringList queuedPathTrace_;   // 回归观测：入队请求路径（见 TakeRequestQueueTrace）
    QString appVersion_ = QString::fromLatin1(JmCrypto::kAppVersion);
    QString userName_;
    QByteArray avs_;
    // ---- 签到 ----
    qint64 uid_ = 0;
    int dailyId_ = 0;
    bool signedToday_ = false;
    bool pendingSign_ = false;    // 拿到 daily_id 后自动补发一次 /daily_chk
    int makeupLimit_ = 0;         // /daily makeup_limit（服务端下发的补签上限）
    int makeupUsed_ = 0;          // /daily makeup_used
    QMap<int, bool> signRecord_;  // 本月签到记录：日 -> 是否已签
    QString nodeIp_;          // 空 = 不覆盖
    bool nodeOverride_ = false;
    QString proxyHost_;       // US 反代域名，空 = 不改写
    QString proxyOrigin_;     // 被反代的原始 host
    UaProvider uaProvider_;   // 空 = 用内置默认 UA
};
