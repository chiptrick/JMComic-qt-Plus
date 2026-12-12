// 分流与节点（QML 单例 Proxy）。
//
// 旧层的对应问题：代理模式下拉没有任何 connect；行描述硬编码「当前：直连」；
// 自定义 IP 零校验（原样落盘）；节点只有单选、没有批量测速。
// 这里：线路/节点选择立即生效并回写，IP 输入做真实校验，测速可整批跑。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

class ProxyVm : public QObject
{
    Q_OBJECT
    // [{index, name, apiBase, imgBase, cdn, proxy}]
    Q_PROPERTY(QVariantList lines READ lines NOTIFY changed)
    Q_PROPERTY(int apiLine READ apiLine WRITE setApiLine NOTIFY changed)
    Q_PROPERTY(int imgLine READ imgLine WRITE setImgLine NOTIFY changed)
    // [{index, pingOk, delayMs, pingText, speedOk, speedText, error}]
    Q_PROPERTY(QVariantList lineResults READ lineResults NOTIFY changed)
    // [{ip, name, shortName, delayMs, downloadMs, score, failed, country, asn, selected}]
    Q_PROPERTY(QVariantList nodes READ nodes NOTIFY changed)
    Q_PROPERTY(QString selectedIp READ selectedIp NOTIFY changed)
    Q_PROPERTY(bool testingLines READ testingLines NOTIFY stateChanged)
    Q_PROPERTY(bool testingNodes READ testingNodes NOTIFY stateChanged)
    Q_PROPERTY(bool echEnabled READ echEnabled WRITE setEchEnabled NOTIFY changed)
    Q_PROPERTY(bool http3Enabled READ http3Enabled WRITE setHttp3Enabled NOTIFY changed)
    Q_PROPERTY(bool dohEnabled READ dohEnabled WRITE setDohEnabled NOTIFY changed)
    Q_PROPERTY(QString dohAddress READ dohAddress WRITE setDohAddress NOTIFY changed)
    Q_PROPERTY(QString customIpText READ customIpText NOTIFY changed)
    Q_PROPERTY(int speedThreads READ speedThreads WRITE setSpeedThreads NOTIFY changed)
    Q_PROPERTY(QString customIpError READ customIpError NOTIFY stateChanged)

public:
    static ProxyVm &I();

    QVariantList lines() const { return lines_; }
    int apiLine() const;
    int imgLine() const;
    QVariantList lineResults() const { return lineResults_; }
    QVariantList nodes() const { return nodes_; }
    QString selectedIp() const;
    bool testingLines() const { return testingLines_; }
    bool testingNodes() const { return testingNodes_; }
    bool echEnabled() const;
    bool http3Enabled() const;
    bool dohEnabled() const;
    QString dohAddress() const;
    QString customIpText() const { return customIpText_; }
    int speedThreads() const;
    QString customIpError() const { return customIpError_; }

    void setApiLine(int index);
    void setImgLine(int index);
    void setEchEnabled(bool on);
    void setHttp3Enabled(bool on);
    void setDohEnabled(bool on);
    void setDohAddress(const QString &url);
    void setSpeedThreads(int n);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void testLines();
    Q_INVOKABLE void testNodes();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void selectNode(const QString &ip);
    // 测试支撑：不发网络请求地进入/收口一轮节点测速。
    Q_INVOKABLE void beginNodeTestForTest();
    Q_INVOKABLE void simulateNodesFinishedForTest(const QString &selected);
    // 返回是否通过校验；不通过时 customIpError 给出原因，且不落盘
    Q_INVOKABLE bool applyCustomIps(const QString &text);

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    ProxyVm();
    void Wire();
    void Rebuild();

    QVariantList lines_;
    QVariantList lineResults_;
    QVariantList nodes_;
    QString customIpText_;
    QString customIpError_;
    bool testingLines_ = false;
    bool testingNodes_ = false;
};
