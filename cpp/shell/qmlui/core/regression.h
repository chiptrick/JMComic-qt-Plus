// 离线回归门禁（--regress）。
//
// 旧门禁是 `c1_ui_desktop_suite.py --only offline`（PASS 75 / FAIL 0 / SKIP 0），
// 它建立在已删除的 Widgets 页面上，没有迁移。新页面层只有 --smoke（逐页导航一遍）
// 与 --shot（每页截图），两者都**没有判定**：QML 报错只会出现在 stderr，
// 没人把"页面能起来"变成一个可以卡 CI 的数字。
//
// 这里补的是同一条"离线可判定"的语义：
//   * 断言全部在进程内完成，跑完打印 `PASS n / FAIL m / SKIP k`，FAIL>0 或有效断言数为 0
//     时以非 0 退出（全 SKIP / 0 断言不能冒充通过）；
//   * SKIP 单列，不冒充通过（旧门禁的 D2 口径）；
//   * 全程不触网的硬保证（C-01）：
//       - 进程级离线硬开关 JM_REGRESS_OFFLINE=1（UseIsolatedConfig / main.cpp 入口置位）：
//         ProxyConfig::Load 不预热 DoH，DohClient 不发起任何 DoH/ECH/系统 DNS，
//         代理工厂固定返回本机死端口 Socks5（覆盖 mode=None 的 NoProxy）；
//       - 隔离 ui.ini 显式关闭 ECH/H3；配置/数据目录隔离到临时目录（UseIsolatedConfig），
//         不读写真实 ui.ini / session.ini；
//       - 接口/图床域名在断言前指向本机死端口（blockNetwork）；
//       - finish 时断言出站计数 outbound == 0（DoH/ECH HTTP / 系统 DNS / 对外代理返回）。
//
// 驱动在 QML 侧（qml/Regression.qml）：只有那里能同时拿到 Nav / Theme /
// 页面注册表与确认框的焦点。这里只负责计数、打印、收口退出码与看门狗。
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

class QQmlEngine;
class QQuickItem;

class Regression : public QObject
{
    Q_OBJECT
public:
    static Regression &I();

    // 必须在任何 AppPaths / UiPrefs / SessionStore 访问之前调用（main.cpp 里
    // DataMigrator::Run 之前）：把配置目录指到临时目录并写入回归专用离线键
    // （proxy/enableEch=false、proxy/http3On=false），同时置 JM_REGRESS_OFFLINE=1；
    // 回归跑的是干净且强制离线的环境。
    static void UseIsolatedConfig();

    // main.cpp 在 Main.qml 加载完成后调用：接管 QML 警告（页面实例化错误、
    // ReferenceError、Type unavailable 都会走这里）并启动看门狗。
    void Attach(QQmlEngine *engine);

    // ---- QML 侧（Regress 单例）用到的接口 ----
    // 阻断网络：接口/图床域名指向 127.0.0.1:1，节点覆盖与反代全部关掉，
    // 外加一个指向死端口的应用级代理兜底。任何请求都只会本机拒绝。
    // 与离线硬开关（JM_REGRESS_OFFLINE）配合：代理工厂本身也固定返回死端口
    // Socks5，不会被 mode=None 的 NoProxy 覆盖；DoH/ECH/H3 在启动期即关闭。
    Q_INVOKABLE void blockNetwork();
    // C-01：回归期间真实外网 / 系统 DNS 触达计数（0 才通过）。汇总 doh_client.cpp 与
    // proxy_config.cpp 的埋点：DoH/ECH HTTP 请求 + QHostInfo 系统 DNS 兜底 + 离线模式
    // 下代理工厂对外返回非死端口代理的次数。QNAM 经死端口 Socks5 的本机连接不计入。
    Q_INVOKABLE int outboundAttempts() const;
    // 进程内离线硬开关（JM_REGRESS_OFFLINE=1）是否生效。
    Q_INVOKABLE bool regressOffline() const;
    Q_INVOKABLE QString apiDomain() const;
    Q_INVOKABLE QString tempDir(const QString &name) const;
    // 配置目录是否真的落在隔离目录里（隔离失败会让回归污染用户的 ui.ini / session.ini）。
    Q_INVOKABLE bool configIsIsolated() const;
    Q_INVOKABLE QString configDir() const;
    // --no-anim 是否由命令行强制关闭动效（QML 断言据此区分两种运行模式）。
    Q_INVOKABLE bool motionDisabledByCli() const;
    // 数据目录隔离（history.json / 下载队列 / 页缓存）。
    Q_INVOKABLE bool dataIsIsolated() const;
    Q_INVOKABLE QString dataDir() const;

    // ---- 第二批缺陷的测试支撑（只改测试路径，不影响产品逻辑） ----
    // 测试支撑：注入已登录会话（AVS / 昵称 / uid），只改内存状态，不发任何网络请求。
    Q_INVOKABLE void fakeSession(const QString &avs, const QString &name);
    // 测试支撑：构造「凭证还在但上次被标记失效」的持久化启动状态。真实走
    // SessionStore::Save → MarkExpired 落盘，清空内存后 SessionStore::Load 从
    // session.ini 读回，再按 AppContext::RestoreSession 恢复 JmApi 的 Cookie。
    Q_INVOKABLE bool prepareExpiredSessionForTest(const QString &avs, const QString &name);
    // 测试支撑：把一条原始 /favorite 响应（HTTP 状态码 + 正文）送进 JmApi 的真实
    // Unwrap + 解析 + 信号链路（不发网络请求），由 AppVm / LibraryVm 的 Wire 处理。
    Q_INVOKABLE void deliverFavoriteResponseForTest(int httpStatus, const QString &body,
                                                    const QString &ts);
    Q_INVOKABLE QString apiAvs() const;
    Q_INVOKABLE bool apiLoggedIn() const;
    // 直接发 JmApi::SessionExpired，覆盖服务端 401 的整条外壳处理链路。
    Q_INVOKABLE void expireSession(const QString &message);
    // 测试支撑：把一条 /album 明文 JSON 夹具经真实 ParseAlbumPayload 解析后，从
    // JmApi::AlbumReady 信号送入 DetailVm::Wire → HandleAlbumReady 写回（不走 setter）。
    Q_INVOKABLE bool deliverAlbumPayloadForTest(bool ok, const QString &albumId,
                                                const QString &plainJson, const QString &err);
    // session.ini 落盘读取（断言 loggedIn / avs / expiredReason / expiredAt）。
    Q_INVOKABLE QString sessionValue(const QString &key) const;
    Q_INVOKABLE bool sessionHasKey(const QString &key) const;
    Q_INVOKABLE bool writeFile(const QString &path, const QString &text) const;
    Q_INVOKABLE bool fileExists(const QString &path) const;
    // 自生成确定性阅读图片（不依赖仓库 docs/testdata）：在 dir 下写入 count 张
    // 同尺寸、内容可区分的 JPG（001.jpg...），返回实际写入张数；失败返回 -1。
    // 测试显式给出 count，不再依赖"前 3 张"这类隐含契约。
    Q_INVOKABLE int seedReaderImages(const QString &dir, int count = 3);
    // 下载任务落盘目录（任务不存在返回空串）。
    Q_INVOKABLE QString downloadDir(const QString &key) const;

    // ---- P1-9 / P1-10 / P1-12 / P1-15 的测试支撑（只走测试路径，不改产品逻辑）----
    //
    // 最小多帧 GIF 夹具：Qt 的图像插件只读 GIF、不能写，夹具必须自己拼字节。
    //   frames      帧数；0 = 只有文件头 + 循环扩展、没有任何图像块（零帧）
    //   delayCs     帧间隔（百分之一秒）
    //   truncateTo  >0 时只写前 N 个字节（截断 / 损坏夹具）
    // 逐帧换色（红 / 蓝），便于断言「帧确实在推进」。
    Q_INVOKABLE bool writeGif(const QString &path, int frames, int w, int h, int delayCs,
                              int truncateTo) const;

    // 真实输入注入：直接把事件发给 QQuickWindow，走的是与真实设备完全相同的
    // 派发链路（命中测试 → 祖先链上的 handler / Keys / 焦点项），因此能覆盖
    // 「handler 到底接没接上」这一层，而不是只测被抽出来的函数。
    // 返回 false 仅表示「没有窗口可发」；事件是否被处理由 QML 侧断言效果。
    //   * 按键 / 滚轮 / 单击：QQuickWindow 覆写了对应入口，合成事件可以送达；
    //   * 双指捏合：QQuickWindow 不覆写 touchEvent，合成触摸事件进不了派发链
    //     （实测：窗口收到事件但 PinchHandler 从未激活），所以双指只做接线断言 +
    //     走 handler 调用的同一组函数（pinchBegin / applyPinch）。
    Q_INVOKABLE bool sendKey(int key, const QString &text) const;
    Q_INVOKABLE bool sendWheel(QQuickItem *item, int angleDeltaY) const;
    // 在 item 的 (fx, fy) 相对位置（0..1）点一下（按下 + 抬起）。
    Q_INVOKABLE bool sendTap(QQuickItem *item, qreal fx, qreal fy) const;
    // 直接触发 PinchHandler 的 scaleChanged 信号：合成触摸事件进不了派发链
    // （QQuickWindow 不覆写 touchEvent），用它验证 QML 侧的 onScaleChanged
    // 处理函数确实接到了页面逻辑。
    Q_INVOKABLE bool emitScaleSignal(QObject *target, qreal value) const;

    Q_INVOKABLE void check(bool ok, const QString &name, const QString &expected,
                           const QString &actual);
    Q_INVOKABLE void skip(const QString &name, const QString &reason);
    Q_INVOKABLE void note(const QString &text);

    // 取走自上次调用以来收集到的 QML 警告（页面实例化是否干净的判据）。
    Q_INVOKABLE QString takeWarnings();
    // 取走自上次调用以来收集到的接口日志行（JmApi::Log）：用于断言"这次请求带没带
    // 会话 Cookie"这类只能从请求侧看出来的行为。
    Q_INVOKABLE QString takeApiLogs();
    // 接口队列是否已排空（没有在途/排队请求）。回归用它判断何时发下一条请求，
    // 免得靠猜等待时长；空白输入用例在队列空闲时要求它保持空闲。
    Q_INVOKABLE bool apiIdle() const;
    // 取走自上次调用以来的请求入队路径序列（JmApi::TakeRequestQueueTrace）：
    // 用于断言启动预热 /setting 排在 /promote、/latest 之后，以及空白输入不发起新请求。
    Q_INVOKABLE QVariantList takeRequestQueueTrace();
    // 会话/收藏/详情/搜索的测试支撑：把真实信号（JmApi::FavoriteAddReady /
    // JmApi::SearchReady 等）直接送进产品 Wire 链路，不发网络请求。
    Q_INVOKABLE void deliverFavoriteAddResultForTest(bool ok, const QString &albumId,
                                                     const QString &err);
    Q_INVOKABLE void deliverSearchReadyForTest(bool ok, int total, int page, int token,
                                               int itemCount, const QString &err);
    Q_INVOKABLE void deliverBuyResultForTest(bool ok, const QString &message,
                                             const QString &err);
    Q_INVOKABLE void deliverFavoriteFolderOpResultForTest(bool ok, const QString &message,
                                                          const QString &err);
    // 把 JmApi::ChapterReady(false, {id=chapterId}, err) 真实信号送进
    // DownloadManager 的 Wire（任务失败/重试用例不等待离线连接超时）。
    Q_INVOKABLE void deliverChapterFailedForTest(const QString &chapterId,
                                                 const QString &err);
    // 下载夹具模式开关：丢弃真实网络 ChapterReady，仅放行 deliverChapterFailedForTest。
    Q_INVOKABLE void suppressNetworkChapterForTest(bool on);
    // 取走自上次调用以来产品 ViewModel 真实 toast 信号的记录（"source|tone|text"）。
    Q_INVOKABLE QStringList takeToastLog();
    // 取走自上次调用以来 ProxyVm::toast 的发射次数（重置计数）。用于断言节点测速
    // 取消后不弹成功 toast / 未取消时确实弹 1 次（QML Connections 对名为 Proxy 的
    // C++ 单例存在 JS 全局同名冲突，直接在 C++ 侧观测真实信号）。
    Q_INVOKABLE int takeProxyToastCount();

    // 下载队列：用内核的入队接口造一条"假任务"，随后的暂停/继续/移除都在
    // 这条任务上做，且入队与暂停在同一个事件循环 tick 内完成，不给网络失败留窗口。
    Q_INVOKABLE void enqueueDownload(const QString &albumId, const QString &albumTitle,
                                     const QString &chapterId, const QString &chapterName);
    // 任务状态（DownloadTask::State），任务不存在返回 -1。
    Q_INVOKABLE int downloadState(const QString &key) const;
    // 直接读 ui.ini（"ui/themeMode"、"reader/zoom"…），验证"改了能读回"是真的落盘。
    Q_INVOKABLE QString iniValue(const QString &key) const;

    // 遍历页面项树，返回三类越界：left（左边界 < 0）、right（右边界 > 页面宽）、
    // bottom（下边界 > 页面高）。空列表 = 该类没有越界。
    //   * ListView / GridView 自己排版并裁剪，整棵子树跳过；
    //   * 横向 Flickable 的子树跳过（横向滚动是本职）；
    //   * 纵向 Flickable / 可双轴滚动的容器内，**只跳过下边界检查**——
    //     内容比页面高是正常的，但左右越界仍然是缺陷。
    Q_INVOKABLE QVariantMap boundsViolations(QQuickItem *root, int maxDepth = 24) const;

    Q_INVOKABLE void finish();

    int passes() const { return pass_; }
    int failures() const { return fail_; }
    int skips() const { return skip_; }

private:
    Regression() = default;

    void Out(const QString &line);

    QQmlEngine *engine_ = nullptr;
    QStringList warnings_;
    QStringList apiLogs_;
    QStringList toastLog_;
    QStringList failed_;
    QTimer watchdog_;
    bool finished_ = false;
    int pass_ = 0;
    int fail_ = 0;
    int skip_ = 0;
    int proxyToasts_ = 0;
};
