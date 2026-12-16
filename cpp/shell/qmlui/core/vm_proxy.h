// 分流与节点（QML 单例 Proxy）。
//
// 旧层的对应问题：代理模式下拉没有任何 connect；行描述硬编码「当前：直连」；
// 自定义 IP 零校验（原样落盘）；节点只有单选、没有批量测速。
// 这里：线路/节点选择立即生效并回写，IP 输入做真实校验，测速可整批跑。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>

#include "proxy_config.h"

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
    // ---- 代理类型（无 / HTTP / Socks5 / 系统）----
    Q_PROPERTY(int proxyMode READ proxyMode NOTIFY changed)
    Q_PROPERTY(QString proxyHost READ proxyHost NOTIFY changed)
    Q_PROPERTY(int proxyPort READ proxyPort NOTIFY changed)
    Q_PROPERTY(QString proxyUser READ proxyUser NOTIFY changed)
    Q_PROPERTY(QString proxyPass READ proxyPass NOTIFY changed)
    Q_PROPERTY(QString proxySummary READ proxySummary NOTIFY changed)
    // ---- 自定义域名（Python HostApiDomain / HostImgDomain）----
    Q_PROPERTY(QString customApiDomain READ customApiDomain NOTIFY changed)
    Q_PROPERTY(QString customImgDomain READ customImgDomain NOTIFY changed)
    // ---- 地区 / ASN 筛选与 IP 优选 ----
    Q_PROPERTY(QStringList regions READ regions NOTIFY changed)
    Q_PROPERTY(QStringList asns READ asns NOTIFY changed)
    Q_PROPERTY(QString regionFilter READ regionFilter NOTIFY changed)
    Q_PROPERTY(QString asnFilter READ asnFilter NOTIFY changed)
    Q_PROPERTY(int nodeTotal READ nodeTotal NOTIFY changed)
    // 迁移 QML 侧规避 `Proxy` 与 JS 全局构造函数同名：页面通过 Proxy.qmlSingleton
    // 取得本对象实例再交给 Connections.target（直接写 target: Proxy 会被遮蔽）。
    Q_PROPERTY(QObject *qmlSingleton READ qmlSingleton CONSTANT)

public:
    static ProxyVm &I();

    QVariantList lines() const { return lines_; }
    QObject *qmlSingleton() { return this; }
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

    int proxyMode() const;
    QString proxyHost() const;
    int proxyPort() const;
    QString proxyUser() const;
    QString proxyPass() const;
    QString proxySummary() const;
    QString customApiDomain() const;
    QString customImgDomain() const;
    QStringList regions() const { return regions_; }
    QStringList asns() const { return asns_; }
    QString regionFilter() const { return regionFilter_; }
    QString asnFilter() const { return asnFilter_; }
    int nodeTotal() const { return nodeTotal_; }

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
    // 测试支撑：不发网络请求地进入一轮节点测速状态。
    Q_INVOKABLE void beginNodeTestForTest();
    // 测试支撑：以真实的 NodeTester::NodesFinished 信号投递一轮完成结果
    // （取消后的丢弃由 Wire() 里的产品守卫负责，不在测试支撑里重复实现）。
    Q_INVOKABLE void simulateNodesFinishedForTest(const QString &selected);
    // 返回是否通过校验；不通过时 customIpError 给出原因，且不落盘
    Q_INVOKABLE bool applyCustomIps(const QString &text);
    // 代理类型 + 代理服务器。mode：0 无 / 1 HTTP / 2 Socks5 / 3 系统。
    // HTTP / Socks5 必须给主机与端口，否则不落盘并返回 false。
    Q_INVOKABLE bool applyProxy(int mode, const QString &host, int port, const QString &user,
                                const QString &pass);
    // 自定义接口 / 图床域名（空串 = 恢复线路域名）
    Q_INVOKABLE bool applyCustomDomains(const QString &api, const QString &img);
    // 节点筛选（空串 = 不过滤）与优选保留
    Q_INVOKABLE void setRegionFilter(const QString &region);
    Q_INVOKABLE void setAsnFilter(const QString &asn);
    Q_INVOKABLE int keepBest(int n);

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
    QStringList regions_;
    QStringList asns_;
    QString regionFilter_;
    QString asnFilter_;
    int nodeTotal_ = 0;
    bool testingLines_ = false;
    bool testingNodes_ = false;
    // 本轮/上次节点测速的节点快照。为空时 Rebuild 回落到 Results()，
    // 再空就回落到 AllNodes()——保证 Android 全新配置也能看到内置节点。
    QVector<NodeResult> liveNodes_;
};
