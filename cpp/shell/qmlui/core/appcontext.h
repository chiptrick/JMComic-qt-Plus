// 应用上下文：持有内核对象并负责它们的装配顺序。
//
// 旧层把这些对象挂在 MainWindow 上（net_/api_/pageLoader_/downloads_/updates_/
// account_ 全是 new X(this)），新页面层没有 MainWindow，改由这里统一持有，
// 析构顺序也由这里保证（JmApi 依赖 NetClient，PageLoader/DownloadManager 依赖 JmApi）。
#pragma once

#include <QObject>

class NetClient;
class JmApi;
class PageLoader;
class DownloadManager;
class UpdateChecker;
class JmAccount;
class NodeTester;

class AppContext : public QObject
{
    Q_OBJECT
public:
    static AppContext &I();

    // 必须在 QML 引擎加载前调用：建对象、恢复会话、应用分流、恢复下载队列。
    void Init();

    JmApi *api() const { return api_; }
    PageLoader *pages() const { return pages_; }
    DownloadManager *downloads() const { return downloads_; }
    UpdateChecker *updates() const { return updates_; }
    JmAccount *account() const { return account_; }
    NodeTester *nodes() const { return nodes_; }

    // 分流设置 → JmApi（域名 / 节点覆盖 / 反代）。设置页与代理页改动后都要调。
    void ApplyProxySettings();
    // 会话恢复：把 session.ini 里的 AVS 交给 JmApi。
    void RestoreSession();

private:
    AppContext() = default;

    NetClient *net_ = nullptr;
    JmApi *api_ = nullptr;
    PageLoader *pages_ = nullptr;
    DownloadManager *downloads_ = nullptr;
    UpdateChecker *updates_ = nullptr;
    JmAccount *account_ = nullptr;
    NodeTester *nodes_ = nullptr;
};
