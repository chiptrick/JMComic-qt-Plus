// 更新包下载（QML 单例 Update）。
//
// 调研结论（2026-12-09，先查证再实现，不臆造）：
//   1. 更新服务只下发版本号（version.txt）、更新日志（<版本>.txt）与域名配置
//      （config.txt），**没有安装包地址，也没有 sha256** —— 所以"从哪下"只能显式
//      配置（JM_UPDATE_PACKAGE_URL / ui.ini [update] packageUrl），没配置就如实
//      告诉用户"无法在应用内下载"，只留「前往下载页」。
//   2. 本仓库不发布桌面安装器：Windows 产物是便携目录/压缩包（无安装器、无卸载器），
//      Android 产物是 APK；release.yml 里的 job 只在**上游仓库**跑，且产的是
//      Python 版桌面包（7z/dmg/deb/AppImage），与本 C++ 应用无关。
//   3. Android 侧装 APK 需要 REQUEST_INSTALL_PACKAGES 权限，现有 AndroidManifest
//      （Qt 模板生成）只有 INTERNET / ACCESS_NETWORK_STATE / WRITE_EXTERNAL_STORAGE
//      与 Qt 自带 FileProvider，**没有**该权限；补权限要改 CMake/清单，超出本次范围。
//   → 因此这里只做「下载到本地 + 打开所在目录」，不做任何自动安装或覆盖当前版本。
//      installSupported 恒为 false，installNote 在界面上如实说明原因。
//
// 下载不阻塞 UI：UpdateChecker::DownloadPackage 是同步阻塞实现（内部起局部事件循环），
// 必须放到 QtConcurrent 工作线程，进度与结果用 queued 调用回主线程（参考 vm_sr.cpp）。
#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class UpdateVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString pageUrl READ pageUrl NOTIFY stateChanged)
    Q_PROPERTY(QString packageUrl READ packageUrl NOTIFY stateChanged)
    Q_PROPERTY(QString packageName READ packageName NOTIFY stateChanged)
    Q_PROPERTY(QString sha256 READ sha256 NOTIFY stateChanged)
    Q_PROPERTY(QString dir READ dir NOTIFY stateChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY stateChanged)
    Q_PROPERTY(bool fileExists READ fileExists NOTIFY stateChanged)
    Q_PROPERTY(bool canDownload READ canDownload NOTIFY stateChanged)
    // 恒为 false：本应用没有可用的自动安装方式（见文件头调研结论）。
    Q_PROPERTY(bool installSupported READ installSupported CONSTANT)
    Q_PROPERTY(QString installNote READ installNote CONSTANT)
    // idle | downloading | done | failed | cancelled
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(int progress READ progress NOTIFY stateChanged)
    // 字节数用 double：QML 侧只有 JS number，避免 qint64 属性在绑定里产生转换告警。
    Q_PROPERTY(double received READ received NOTIFY stateChanged)
    Q_PROPERTY(double total READ total NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // ---- 检查更新 / 更新配置文件 / Beta 通道 ----
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(bool hasUpdate READ hasUpdate NOTIFY stateChanged)
    Q_PROPERTY(QString newVersion READ newVersion NOTIFY stateChanged)
    Q_PROPERTY(QString changelog READ changelog NOTIFY stateChanged)
    Q_PROPERTY(QString checkError READ checkError NOTIFY stateChanged)
    Q_PROPERTY(QString configSummary READ configSummary NOTIFY stateChanged)
    Q_PROPERTY(bool preRelease READ preRelease NOTIFY stateChanged)

public:
    static UpdateVm &I();

    QString pageUrl() const { return pageUrl_; }
    QString packageUrl() const { return packageUrl_; }
    QString packageName() const { return packageName_; }
    QString sha256() const { return sha256_; }
    QString dir() const { return dir_; }
    QString filePath() const { return filePath_; }
    bool fileExists() const { return fileExists_; }
    bool canDownload() const { return !packageUrl_.isEmpty() && !filePath_.isEmpty(); }
    bool installSupported() const { return false; }
    QString installNote() const;
    QString state() const { return state_; }
    bool busy() const { return busy_; }
    int progress() const { return progress_; }
    double received() const { return received_; }
    double total() const { return total_; }
    QString error() const { return error_; }
    bool checking() const { return checking_; }
    bool hasUpdate() const { return hasUpdate_; }
    QString newVersion() const { return newVersion_; }
    QString changelog() const { return changelog_; }
    QString checkError() const { return checkError_; }
    QString configSummary() const { return configSummary_; }
    bool preRelease() const { return preRelease_; }

    // 重新读取配置（ui.ini / 环境变量可能变了）
    Q_INVOKABLE void reload();
    // 开始下载（覆盖已有同名包）。危险操作，界面必须先弹 ConfirmDialog。
    Q_INVOKABLE void startDownload();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool openDir();
    Q_INVOKABLE bool openPage();
    // 检查更新（version.txt / version_pre.txt）與更新配置文件（config.txt）
    Q_INVOKABLE void check();
    Q_INVOKABLE void fetchConfig();

signals:
    void stateChanged();
    void toast(QString text, QString tone);

private:
    UpdateVm();
    void ApplyPackage();

    QString pageUrl_;
    QString packageUrl_;
    QString packageName_;
    QString sha256_;
    QString dir_;
    QString filePath_;
    bool fileExists_ = false;

    QString state_ = QStringLiteral("idle");
    bool busy_ = false;
    int progress_ = -1;
    double received_ = 0;
    double total_ = 0;
    QString error_;

    bool checking_ = false;
    bool hasUpdate_ = false;
    QString newVersion_;
    QString changelog_;
    QString checkError_;
    QString configSummary_;
    bool preRelease_ = false;

    // 每次开始下载换一个新令牌：迟到的进度回调靠它丢弃，避免覆盖终态。
    quint64 token_ = 0;
    std::shared_ptr<std::atomic_bool> cancel_;
};
