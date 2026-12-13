#include "vm_update.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include "appcontext.h"
#include "update_checker.h"

namespace {

QString SummarizeConfig(const UpdateChecker::Config &cfg)
{
    return QStringLiteral("Ver %1（%2）· 接口域名 %3 条 · 图床 %4 条 · HeaderVer %5")
        .arg(cfg.ver)
        .arg(cfg.verTime.isEmpty() ? QStringLiteral("-") : cfg.verTime)
        .arg(cfg.apiUrls.size())
        .arg(cfg.imageUrls.size())
        .arg(cfg.headerVer.isEmpty() ? QStringLiteral("-") : cfg.headerVer);
}

}  // namespace

UpdateVm &UpdateVm::I()
{
    static UpdateVm vm;
    return vm;
}

UpdateVm::UpdateVm()
{
    ApplyPackage();

    if (UpdateChecker *uc = AppContext::I().updates()) {
        preRelease_ = uc->PreRelease();
        connect(uc, &UpdateChecker::CheckFinished, this,
                [this](bool ok, bool hasUpdate, const QString &ver, const QString &err) {
                    checking_ = false;
                    hasUpdate_ = ok && hasUpdate;
                    newVersion_ = ver;
                    checkError_ = ok ? QString() : err;
                    if (!hasUpdate_)
                        changelog_.clear();
                    emit stateChanged();
                    if (!ok)
                        emit toast(QStringLiteral("检查更新失败：%1").arg(err),
                                   QStringLiteral("danger"));
                    else
                        emit toast(hasUpdate_ ? QStringLiteral("发现新版本 %1").arg(ver)
                                              : QStringLiteral("已是最新（%1）").arg(ver),
                                   hasUpdate_ ? QStringLiteral("success") : QStringLiteral("text"));
                });
        connect(uc, &UpdateChecker::ChangelogReady, this,
                [this](bool ok, const QString &, const QString &text, const QString &err) {
                    changelog_ = ok ? text : QStringLiteral("（更新日志获取失败：%1）").arg(err);
                    emit stateChanged();
                });
        connect(uc, &UpdateChecker::ConfigReady, this,
                [this](bool ok, const UpdateChecker::Config &cfg, const QString &err) {
                    configSummary_ = ok ? SummarizeConfig(cfg)
                                        : QStringLiteral("配置拉取失败：%1").arg(err);
                    emit stateChanged();
                    emit toast(ok ? QStringLiteral("更新配置文件已同步") : configSummary_,
                               ok ? QStringLiteral("success") : QStringLiteral("danger"));
                });
    }
}

void UpdateVm::check()
{
    UpdateChecker *uc = AppContext::I().updates();
    if (!uc || checking_)
        return;
    checking_ = true;
    checkError_.clear();
    emit stateChanged();
    uc->Check();
}

void UpdateVm::fetchConfig()
{
    if (UpdateChecker *uc = AppContext::I().updates())
        uc->FetchConfig();
}

void UpdateVm::ApplyPackage()
{
    const UpdateChecker::PackageInfo p = UpdateChecker::Package();
    pageUrl_ = UpdateChecker::DownloadPageUrl();
    packageUrl_ = p.url;
    packageName_ = p.fileName;
    sha256_ = p.sha256;
    dir_ = p.dir;
    filePath_ = p.path;
    fileExists_ = p.exists;
}

QString UpdateVm::installNote() const
{
#ifdef Q_OS_ANDROID
    return QStringLiteral("本应用不能自动安装更新：安装 APK 需要 REQUEST_INSTALL_PACKAGES "
                          "权限，当前安装包未声明。请下载后手动安装。");
#else
    return QStringLiteral("本应用不能自动安装更新：发布形态是便携压缩包，没有安装器。"
                          "请下载后手动解压/安装，本页不会覆盖当前版本。");
#endif
}

void UpdateVm::reload()
{
    ApplyPackage();
    if (UpdateChecker *uc = AppContext::I().updates())
        preRelease_ = uc->PreRelease();
    emit stateChanged();
}

void UpdateVm::startDownload()
{
    if (busy_)
        return;

    // 重新读一次配置：ui.ini 可能在运行期被改过。
    ApplyPackage();
    if (packageUrl_.isEmpty()) {
        emit toast(QStringLiteral("更新服务没有提供安装包地址，无法在应用内下载"),
                   QStringLiteral("danger"));
        emit stateChanged();
        return;
    }
    if (filePath_.isEmpty()) {
        emit toast(QStringLiteral("无法确定下载目录"), QStringLiteral("danger"));
        emit stateChanged();
        return;
    }

    busy_ = true;
    state_ = QStringLiteral("downloading");
    error_.clear();
    received_ = 0;
    total_ = 0;
    progress_ = 0;
    const quint64 token = ++token_;
    cancel_ = std::make_shared<std::atomic_bool>(false);
    const std::shared_ptr<std::atomic_bool> cancel = cancel_;
    const QString url = packageUrl_;
    const QString dest = filePath_;
    const QString sha = sha256_;
    // 错误串/取消标记在 worker 线程写、finished 回调在主线程读，用共享指针传递。
    const auto errPtr = std::make_shared<QString>();
    const auto cancelledPtr = std::make_shared<bool>(false);
    emit stateChanged();

    auto *watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this,
            [this, watcher, token, errPtr, cancelledPtr] {
                const bool ok = watcher->result();
                watcher->deleteLater();
                if (token != token_)
                    return;   // 已被新一轮下载接管
                busy_ = false;
                cancel_.reset();
                if (ok) {
                    state_ = QStringLiteral("done");
                    error_.clear();
                    progress_ = 100;
                    fileExists_ = QFileInfo::exists(filePath_);
                    emit stateChanged();
                    emit toast(QStringLiteral("更新包已下载：%1").arg(filePath_),
                               QStringLiteral("success"));
                    return;
                }
                error_ = errPtr->isEmpty() ? QStringLiteral("下载失败") : *errPtr;
                state_ = *cancelledPtr ? QStringLiteral("cancelled") : QStringLiteral("failed");
                emit stateChanged();
                emit toast(*cancelledPtr ? QStringLiteral("下载已取消")
                                         : QStringLiteral("下载失败：%1").arg(error_),
                           *cancelledPtr ? QStringLiteral("text") : QStringLiteral("danger"));
            });

    watcher->setFuture(QtConcurrent::run([this, token, url, dest, sha, cancel, errPtr,
                                          cancelledPtr] {
        QString err;
        bool cancelled = false;
        const bool ok = UpdateChecker::DownloadPackage(
            url, dest, sha,
            [this, token, cancel](qint64 done, qint64 total) {
                if (cancel->load())
                    return;
                // 进度回调在 worker 线程里触发，用 queued 调用回主线程刷新界面。
                QMetaObject::invokeMethod(
                    this,
                    [this, token, done, total] {
                        if (token != token_)
                            return;
                        received_ = double(done);
                        total_ = double(total);
                        progress_ = total > 0 ? int(100.0 * done / total) : -1;
                        emit stateChanged();
                    },
                    Qt::QueuedConnection);
            },
            [cancel] { return cancel->load(); }, &err, &cancelled);
        *errPtr = err;
        *cancelledPtr = cancelled;
        return ok;
    }));
}

void UpdateVm::cancel()
{
    if (!busy_ || !cancel_)
        return;
    cancel_->store(true);
    emit toast(QStringLiteral("正在取消下载…"), QStringLiteral("text"));
}

bool UpdateVm::openDir()
{
    if (dir_.isEmpty()) {
        emit toast(QStringLiteral("没有可打开的目录"), QStringLiteral("danger"));
        return false;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir_))) {
        emit toast(QStringLiteral("无法打开目录：%1").arg(dir_), QStringLiteral("danger"));
        return false;
    }
    return true;
}

bool UpdateVm::openPage()
{
    if (pageUrl_.isEmpty()) {
        emit toast(QStringLiteral("没有配置下载页地址"), QStringLiteral("danger"));
        return false;
    }
    if (!QDesktopServices::openUrl(QUrl(pageUrl_))) {
        emit toast(QStringLiteral("无法打开下载页：%1").arg(pageUrl_), QStringLiteral("danger"));
        return false;
    }
    return true;
}
