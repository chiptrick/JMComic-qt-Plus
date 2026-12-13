// 阅读器（QML 单例 Reader）：章节页加载 + 阅读偏好 + 按页超分。
//
// 页面层是纯 QML 重写（旧层是 C++ 单视口自绘 ReaderView）。页图加载仍复用
// PageLoader（协议层：/chapter 页表、并发下载、WebP 解码、scramble 还原、落盘）。
//
// 阅读偏好沿用旧层的落盘位置与键名（ui.ini 的 reader/*），升级后不丢设置。
//
// 超分（对齐旧层 ReaderView 的两个入口「本张超分 / 自动超分」）：
//   * 判定只用 SrEngine::CanAttempt()（纯文件系统判断，GUI 线程安全）；
//     Available()/Status() 会同步建会话、可能卡数秒，绝不在 UI 线程调用。
//   * 解码 + 推理 + 落盘全部在 QtConcurrent 工作线程里做，完成后用信号回主线程。
//   * 结果按「模型 + 倍数 + 页序」写成缓存文件，重复进入同一页不再重算。
//   * 一次只跑一页：ORT 会话内部串行，并发只会互相拖慢。
#pragma once

#include <QObject>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVector>

#include <atomic>
#include <memory>

template <typename T>
class QFutureWatcher;

class ReaderVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QStringList pages READ pages NOTIFY pagesChanged)
    Q_PROPERTY(int total READ total NOTIFY stateChanged)
    Q_PROPERTY(int done READ done NOTIFY stateChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(QString chapterId READ chapterId NOTIFY stateChanged)
    Q_PROPERTY(QString label READ label NOTIFY stateChanged)
    // 本地目录的章节目录列表（全部阅读用）：[{dir, name}]，空 = 非本地或没有章节
    Q_PROPERTY(QVariantList localChapters READ localChapters NOTIFY stateChanged)
    // 当前页所属的章节下标（本地全部阅读时才有意义）
    Q_PROPERTY(int localChapterIndex READ localChapterIndex NOTIFY stateChanged)

    Q_PROPERTY(int mode READ mode WRITE setMode NOTIFY prefsChanged)
    Q_PROPERTY(int zoom READ zoom WRITE setZoom NOTIFY prefsChanged)
    Q_PROPERTY(bool autoSr READ autoSr WRITE setAutoSr NOTIFY prefsChanged)
    Q_PROPERTY(int turnMs READ turnMs WRITE setTurnMs NOTIFY prefsChanged)
    Q_PROPERTY(int scrollStep READ scrollStep WRITE setScrollStep NOTIFY prefsChanged)
    Q_PROPERTY(int scrollMs READ scrollMs WRITE setScrollMs NOTIFY prefsChanged)
    // 亮度（10~100）与夜间滤镜：界面用一层遮罩实现，不动图片本身
    Q_PROPERTY(int brightness READ brightness WRITE setBrightness NOTIFY prefsChanged)
    Q_PROPERTY(bool nightFilter READ nightFilter WRITE setNightFilter NOTIFY prefsChanged)
    // 首次进入阅读器的帮助浮层是否已经「不再提示」（落盘 ui.ini 的 reader/helpShown）
    Q_PROPERTY(bool helpShown READ helpShown WRITE setHelpShown NOTIFY prefsChanged)

    // ---- 超分 ----
    // 与 pages 等长：某页已超分时是超分后文件的路径，否则是空串（界面用原图）。
    Q_PROPERTY(QStringList srPaths READ srPaths NOTIFY srPathsChanged)
    Q_PROPERTY(bool srAvailable READ srAvailable NOTIFY srStateChanged)
    Q_PROPERTY(QString srReason READ srReason NOTIFY srStateChanged)
    Q_PROPERTY(bool srBusy READ srBusy NOTIFY srStateChanged)
    Q_PROPERTY(int srBusyPage READ srBusyPage NOTIFY srStateChanged)
    Q_PROPERTY(QString srModel READ srModel NOTIFY srStateChanged)
    Q_PROPERTY(int srScale READ srScale NOTIFY srStateChanged)

public:
    static ReaderVm &I();

    QStringList pages() const { return pages_; }
    int total() const { return total_; }
    int done() const { return done_; }
    bool loading() const { return loading_; }
    QString error() const { return error_; }
    QString chapterId() const { return chapterId_; }
    QString label() const { return label_; }
    QVariantList localChapters() const { return localChapters_; }
    int localChapterIndex() const { return localChapterIndex_; }
    QVariantList chapters() const { return chapters_; }
    int chapterIndex() const { return chapterIndex_; }
    bool hasPrevChapter() const { return chapterIndex_ > 0; }
    bool hasNextChapter() const
    {
        return chapterIndex_ >= 0 && chapterIndex_ + 1 < chapters_.size();
    }

    int mode() const { return mode_; }
    int zoom() const { return zoom_; }
    bool autoSr() const { return autoSr_; }
    int turnMs() const { return turnMs_; }
    int scrollStep() const { return scrollStep_; }
    int scrollMs() const { return scrollMs_; }
    int brightness() const { return brightness_; }
    bool nightFilter() const { return nightFilter_; }
    bool helpShown() const { return helpShown_; }

    QStringList srPaths() const { return srPaths_; }
    bool srAvailable() const { return srAvailable_; }
    QString srReason() const { return srReason_; }
    bool srBusy() const { return srRunning_; }
    int srBusyPage() const { return srJobPage_; }
    QString srModel() const { return srModel_; }
    int srScale() const { return srScale_; }

    void setMode(int m);
    void setZoom(int percent);
    void setAutoSr(bool on);
    void setTurnMs(int ms);
    void setScrollStep(int px);
    void setScrollMs(int ms);
    void setBrightness(int percent);
    void setNightFilter(bool on);
    void setHelpShown(bool shown);

    Q_INVOKABLE void open(const QString &chapterId, const QString &label);
    // 本地目录（已下载的章节）：直接扫文件，不走网络
    Q_INVOKABLE void openLocal(const QString &dir);
    // 本地「全部阅读」：把多个章节目录按给定顺序串成一章，页序即章节序 × 章内文件名序。
    // dirs 传的是 [{dir, name}]（Library.localAlbumDirs 的输出）。
    Q_INVOKABLE void openLocalMany(const QVariantList &dirs);
    // 记录一次阅读：历史页据此显示，清空历史时才真的删数据
    Q_INVOKABLE void recordRead(const QString &albumId, const QString &albumTitle,
                                const QString &chapterId, const QString &chapterName);
    Q_INVOKABLE void close();

    // ---- 超分 ----
    // 重新探测引擎可用性（菜单每次弹出时调用；CanAttempt 是纯文件系统判断）
    Q_INVOKABLE void refreshSr();
    // 该页是否已经换成超分后的图
    Q_INVOKABLE bool srActive(int index) const;
    // 该页是否正在排队 / 处理中
    Q_INVOKABLE bool srPending(int index) const;
    // 是否还有任何一页处于超分状态（菜单据此启用「取消超分」）
    Q_INVOKABLE bool srAnyActive() const;
    // 本张超分：已开则取消（回到原图），未开则发起
    Q_INVOKABLE void toggleSr(int index);
    // 取消全部超分并回到原图（缓存文件保留，下次再开不必重算）
    Q_INVOKABLE void cancelSrAll();
    // 界面翻页时告知当前页：自动超分据此把当前页插到队首
    Q_INVOKABLE void noteCurrentPage(int index);
    // 本地全部阅读时跳到指定章节（界面章节列表 / 上/下一章都走这里）。
    // 返回该章的起始页号；-1 = 越界（未做任何改动）。
    Q_INVOKABLE int jumpToLocalChapter(int chapterIndex);

    // ---- 跨章节连续阅读 ----
    // 同本子的其它章节（/chapter 的 series 字段）：[{id, name}]
    Q_PROPERTY(QVariantList chapters READ chapters NOTIFY chaptersChanged)
    Q_PROPERTY(int chapterIndex READ chapterIndex NOTIFY chaptersChanged)
    Q_PROPERTY(bool hasPrevChapter READ hasPrevChapter NOTIFY chaptersChanged)
    Q_PROPERTY(bool hasNextChapter READ hasNextChapter NOTIFY chaptersChanged)
    // 打开上/下一章；成功返回 true（界面据此复位页码与滚动位置）
    Q_INVOKABLE bool openPrevChapter();
    Q_INVOKABLE bool openNextChapter();
    Q_INVOKABLE bool openChapterAt(int index);

    // ---- 图片动作 ----
    // 把当前页复制到剪贴板 / 另存到下载根目录下的 saved/；成功返回 true
    Q_INVOKABLE bool copyImage(int index);
    Q_INVOKABLE bool saveImage(int index);
signals:
    void pagesChanged();
    void stateChanged();
    void prefsChanged();
    void chaptersChanged();
    // 某页的超分状态变了（已应用 / 已取消 / 失败）
    void srChanged(int index);
    void srPathsChanged();
    void srStateChanged();
    // 失败与完成都要如实反馈，界面用 Toasts 呈现
    void srToast(QString text, QString tone);

private:
    ReaderVm();
    void Wire();
    void LoadPrefs();
    void SavePref(const QString &key, const QVariant &value);

    // 一次超分任务的结果（工作线程返回，主线程消费）
    struct SrJob {
        int index = -1;
        int generation = 0;
        bool manual = false;
        bool ok = false;
        QString path;
        QString error;
        QString model;
        int scale = 0;
        double ms = 0.0;
    };

    void RefreshSrState();
    void SyncSrSize();
    void ResetSr();
    void StartSr(int index, bool manual);
    void EnqueueAuto(int index);
    void PumpSr();
    void OnSrFinished();
    QString ChapterKey() const;
    static QString SrCacheDir();

    QStringList pages_;
    int total_ = 0;
    int done_ = 0;
    bool loading_ = false;
    QString error_;
    QString chapterId_;
    QString label_;
    QVariantList localChapters_;
    // 每个章节在 pages_ 里的起始下标（与 localChapters_ 等长）
    QVector<int> localChapterStarts_;
    int localChapterIndex_ = -1;
    // 在线阅读时的同本子章节列表（/chapter 的 series）
    QVariantList chapters_;
    int chapterIndex_ = -1;

    int mode_ = 1;
    int zoom_ = 100;
    bool autoSr_ = false;
    int turnMs_ = 5000;
    int scrollStep_ = 20;
    int scrollMs_ = 100;
    int brightness_ = 100;
    bool nightFilter_ = false;
    bool helpShown_ = false;

    QStringList srPaths_;
    QSet<int> srWanted_;
    QSet<int> srPending_;
    QQueue<int> srQueue_;
    bool srRunning_ = false;
    int srJobPage_ = -1;
    // 换章 / 关闭时自增：在途任务回来后按 generation 丢弃
    int srGeneration_ = 0;
    std::shared_ptr<std::atomic_bool> srCancel_;
    QFutureWatcher<SrJob> *srWatcher_ = nullptr;

    bool srAvailable_ = false;
    QString srReason_;
    QString srModel_;
    int srScale_ = 0;

    int currentPage_ = 0;
};
