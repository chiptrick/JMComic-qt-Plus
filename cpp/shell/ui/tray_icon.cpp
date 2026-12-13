#include "tray_icon.h"

#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QPixmap>

#if !defined(Q_OS_ANDROID) && !defined(JM_NO_TRAY)
#include <QAction>
#include <QMenu>
#include <QSystemTrayIcon>
#define JM_TRAY_ENABLED 1
#else
#define JM_TRAY_ENABLED 0
#endif

namespace {

#if JM_TRAY_ENABLED
QSystemTrayIcon *g_tray = nullptr;
QMenu *g_menu = nullptr;
#endif

}  // namespace

QPixmap TrayIcon::MakePixmap(int size)
{
    const int s = qMax(8, size);
    QPixmap pm(s, s);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(QColor(0xFF, 0x7B, 0x00));
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(0, 0, s, s), s * 0.22, s * 0.22);
    QFont f = p.font();
    f.setPixelSize(int(s * 0.5));
    f.setBold(true);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(0, 0, s, s), Qt::AlignCenter, QStringLiteral("JM"));
    p.end();
    return pm;
}

bool TrayIcon::Supported()
{
#if JM_TRAY_ENABLED
    return QSystemTrayIcon::isSystemTrayAvailable();
#else
    return false;
#endif
}

bool TrayIcon::Setup(const QString &toolTip, const std::function<void()> &onShow,
                     const std::function<void()> &onQuit)
{
#if JM_TRAY_ENABLED
    if (g_tray)
        return true;
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return false;
    g_menu = new QMenu();
    QAction *showAct = g_menu->addAction(QObject::tr("显示主窗口"));
    g_menu->addSeparator();
    QAction *quitAct = g_menu->addAction(QObject::tr("退出"));
    QObject::connect(showAct, &QAction::triggered, [onShow] {
        if (onShow)
            onShow();
    });
    QObject::connect(quitAct, &QAction::triggered, [onQuit] {
        if (onQuit)
            onQuit();
    });

    g_tray = new QSystemTrayIcon(QIcon(MakePixmap(32)));
    g_tray->setToolTip(toolTip);
    g_tray->setContextMenu(g_menu);
    QObject::connect(g_tray, &QSystemTrayIcon::activated,
                     [onShow](QSystemTrayIcon::ActivationReason reason) {
                         if (reason == QSystemTrayIcon::Trigger
                             || reason == QSystemTrayIcon::DoubleClick) {
                             if (onShow)
                                 onShow();
                         }
                     });
    g_tray->show();
    return true;
#else
    Q_UNUSED(toolTip);
    Q_UNUSED(onShow);
    Q_UNUSED(onQuit);
    return false;
#endif
}

void TrayIcon::Shutdown()
{
#if JM_TRAY_ENABLED
    if (g_tray) {
        g_tray->hide();
        delete g_tray;
        g_tray = nullptr;
    }
    if (g_menu) {
        delete g_menu;
        g_menu = nullptr;
    }
#endif
}

bool TrayIcon::IsSetup()
{
#if JM_TRAY_ENABLED
    return g_tray != nullptr;
#else
    return false;
#endif
}

void TrayIcon::ShowMessage(const QString &title, const QString &text)
{
#if JM_TRAY_ENABLED
    if (g_tray)
        g_tray->showMessage(title, text);
#else
    Q_UNUSED(title);
    Q_UNUSED(text);
#endif
}
