// 首页（QML 单例 Home）：最新上传 + /promote 的推荐区块。
#pragma once

#include <QObject>
#include <QVariantList>
#include <QVector>

#include "jm_api.h"
#include "models.h"

class ComicListModel;
class QTimer;

class HomeVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList sections READ sections NOTIFY sectionsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged)
    Q_PROPERTY(bool refreshing READ refreshing NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(bool latestHasMore READ latestHasMore NOTIFY stateChanged)
    // 观测：load() 被成功受理的累计次数（回归用它证明启动后首页自己发起过加载）。
    Q_PROPERTY(int loadCount READ loadCount NOTIFY stateChanged)

public:
    static HomeVm &I();

    QVariantList sections() const { return sections_; }
    bool loading() const { return loading_; }
    bool refreshing() const { return refreshing_; }
    QString error() const { return error_; }
    bool latestHasMore() const { return latestHasMore_; }
    int loadCount() const { return loadCount_; }

    Q_INVOKABLE void load();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void loadMoreLatest();
    // 测试支撑：直接触发 15s 超时收口，不真的等。
    Q_INVOKABLE void simulateTimeoutForTest() { OnTimeout(); }
    // QML 侧把卡片显示宽度告诉模型，封面按实际尺寸请求（provider 不再缩放）
    Q_INVOKABLE void setCoverWidth(int w);

signals:
    void sectionsChanged();
    void stateChanged();

private:
    HomeVm();
    void Wire();
    void Rebuild();
    void OnTimeout();
    ComicListModel *latestModel() const { return latestModel_; }

    QVariantList sections_;
    QVector<ComicListModel *> models_;
    ComicListModel *latestModel_ = nullptr;
    QVector<Comic> latestItems_;
    QVector<JmHomeBlock> promoteBlocks_;

    bool loading_ = false;
    bool refreshing_ = false;
    QString error_;
    bool latestDone_ = false;
    bool promoteDone_ = false;
    QString latestError_;
    QString promoteError_;
    int latestPage_ = 0;
    bool latestHasMore_ = true;
    int coverW_ = 160;
    QTimer *timeout_ = nullptr;
    int loadCount_ = 0;
};
