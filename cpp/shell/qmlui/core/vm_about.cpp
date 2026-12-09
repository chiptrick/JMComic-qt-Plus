#include "vm_about.h"

#include <QCoreApplication>

#include "appcontext.h"
#include "nas_store.h"
#include "update_checker.h"

AboutVm &AboutVm::I()
{
    static AboutVm vm;
    return vm;
}

AboutVm::AboutVm()
{
    UpdateChecker *u = AppContext::I().updates();
    if (!u)
        return;

    connect(u, &UpdateChecker::CheckFinished, this,
            [this](bool ok, bool hasUpdate, const QString &newVersion, const QString &err) {
                checking_ = false;
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                error_.clear();
                hasUpdate_ = hasUpdate;
                newVersion_ = newVersion;
                emit stateChanged();
            });

    connect(u, &UpdateChecker::ChangelogReady, this,
            [this](bool ok, const QString &, const QString &text, const QString &err) {
                if (!ok) {
                    error_ = err;
                    emit stateChanged();
                    return;
                }
                changelog_ = text;
                emit stateChanged();
            });
}

QString AboutVm::version() const
{
    return QCoreApplication::applicationVersion();
}

QString AboutVm::selfTest() const
{
    return NasStore::SelfTest();
}

void AboutVm::checkUpdate()
{
    if (checking_)
        return;
    checking_ = true;
    error_.clear();
    emit stateChanged();
    AppContext::I().updates()->Check();
}
