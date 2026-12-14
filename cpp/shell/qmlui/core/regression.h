// 离线回归门禁（--regress）。
//
// 旧门禁是 `c1_ui_desktop_suite.py --only offline`（PASS 75 / FAIL 0 / SKIP 0），
// 它建立在已删除的 Widgets 页面上，没有迁移。新页面层只有 --smoke（逐页导航一遍）
// 与 --shot（每页截图），两者都**没有判定**：QML 报错只会出现在 stderr，
// 没人把"页面能起来"变成一个可以卡 CI 的数字。
//
// 这里补的是同一条"离线可判定"的语义：
//   * 断言全部在进程内完成，跑完打印 `PASS n / FAIL m / SKIP k`，FAIL>0 时以非 0 退出；
//   * SKIP 单列，不冒充通过（旧门禁的 D2 口径）；
//   * 全程不触网：接口/图床域名在断言前被指向本机死端口（blockNetwork），
//     且配置目录隔离到临时目录（UseIsolatedConfig），不读写真实 ui.ini / session.ini。
//
// 驱动在 QML 侧（qml/Regression.qml）：只有那里能同时拿到 Nav / Theme /
// 页面注册表与确认框的焦点。这里只负责计数、打印、收口退出码与看门狗。
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

class QQmlEngine;
class QQuickItem;

class Regression : public QObject
{
    Q_OBJECT
public:
    static Regression &I();

    // 必须在任何 AppPaths / UiPrefs / SessionStore 访问之前调用（main.cpp 里
    // DataMigrator::Run 之前）：把配置目录指到临时目录，回归跑的是干净环境。
    static void UseIsolatedConfig();

    // main.cpp 在 Main.qml 加载完成后调用：接管 QML 警告（页面实例化错误、
    // ReferenceError、Type unavailable 都会走这里）并启动看门狗。
    void Attach(QQmlEngine *engine);

    // ---- QML 侧（Regress 单例）用到的接口 ----
    // 阻断网络：接口/图床域名指向 127.0.0.1:1，节点覆盖与反代全部关掉，
    // 外加一个指向死端口的应用级代理兜底。任何请求都只会本机拒绝。
    Q_INVOKABLE void blockNetwork();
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
    Q_INVOKABLE void fakeSession(const QString &avs, const QString &name);
    // 测试支撑：构造「凭证还在但上次被标记失效」的启动状态（会话恢复用例）
    Q_INVOKABLE void fakeExpiredSession(const QString &avs, const QString &name);
    // 测试支撑：投递一次 /favorite 成功/失败响应，驱动会话恢复逻辑
    Q_INVOKABLE void emitFavoriteFolderReadyForTest(bool ok);
    Q_INVOKABLE QString apiAvs() const;
    Q_INVOKABLE bool apiLoggedIn() const;
    // 直接发 JmApi::SessionExpired，覆盖服务端 401 的整条外壳处理链路。
    Q_INVOKABLE void expireSession(const QString &message);
    Q_INVOKABLE void emitSearchReady(bool ok, int total, int page, const QString &err,
                                     int token);
    Q_INVOKABLE bool writeFile(const QString &path, const QString &text) const;
    // 把仓库 docs/testdata/http 中按名称排序的前 3 个 .png 复制到 dir，
    // 返回实际复制数。仓库根优先取 JM_REPO_ROOT，否则从 exe 所在目录
    // （cpp/shell/qmlui/build）向上 4 级；都找不到时返回 -1。
    Q_INVOKABLE int seedReaderImages(const QString &dir);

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
    // 接口队列是否已排空（没有在途/排队请求）。门禁用它决定何时发下一条请求，
    // 免得靠猜等待时长（离线请求每次要 4s 左右，队列里可能压着好几条）。
    Q_INVOKABLE bool apiIdle() const;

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
    QStringList failed_;
    QTimer watchdog_;
    bool finished_ = false;
    int pass_ = 0;
    int fail_ = 0;
    int skip_ = 0;
};
