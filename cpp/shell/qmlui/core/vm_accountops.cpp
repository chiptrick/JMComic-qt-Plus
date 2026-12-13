#include "vm_accountops.h"

#include "appcontext.h"
#include "jm_account.h"

AccountOpsVm &AccountOpsVm::I()
{
    static AccountOpsVm vm;
    return vm;
}

AccountOpsVm::AccountOpsVm()
{
    JmAccount *acc = AppContext::I().account();
    if (!acc)
        return;

    connect(acc, &JmAccount::RegisterFinished, this,
            [this](bool ok, const QString &msg) { Finish(ok, msg); });
    connect(acc, &JmAccount::ResetPasswordFinished, this,
            [this](bool ok, const QString &msg) { Finish(ok, msg); });
    connect(acc, &JmAccount::VerifyMailFinished, this,
            [this](bool ok, const QString &msg) { Finish(ok, msg); });

    connect(acc, &JmAccount::CaptchaReady, this,
            [this](bool ok, const QByteArray &image, const QString &contentType,
                   const QString &err) {
                captchaLoading_ = false;
                if (!ok || image.isEmpty()) {
                    captchaError_ = err.isEmpty() ? QStringLiteral("验证码获取失败") : err;
                    captchaSource_.clear();
                    emit captchaChanged();
                    return;
                }
                captchaError_.clear();
                // content-type 可能带 charset（"image/png; charset=..."），只取前半段
                QString mime = contentType.split(QLatin1Char(';')).first().trimmed();
                if (mime.isEmpty() || !mime.startsWith(QLatin1String("image/")))
                    mime = QStringLiteral("image/png");
                captchaSource_ = QStringLiteral("data:%1;base64,%2")
                                     .arg(mime, QString::fromLatin1(image.toBase64()));
                emit captchaChanged();
            });
}

bool AccountOpsVm::Begin(const QString &what)
{
    if (busy_) {
        emit toast(QStringLiteral("上一个操作还没完成"), QStringLiteral("danger"));
        return false;
    }
    busy_ = true;
    message_.clear();
    messageOk_ = false;
    error_.clear();
    emit stateChanged();
    Q_UNUSED(what);
    return true;
}

void AccountOpsVm::Finish(bool ok, const QString &text)
{
    busy_ = false;
    messageOk_ = ok;
    if (ok) {
        message_ = text;
        error_.clear();
    } else {
        error_ = text.isEmpty() ? QStringLiteral("操作失败") : text;
        message_.clear();
    }
    emit stateChanged();
    if (ok)
        emit toast(message_.isEmpty() ? QStringLiteral("已提交") : message_,
                   QStringLiteral("success"));
    else
        emit toast(error_, QStringLiteral("danger"));
}

bool AccountOpsVm::registerAccount(const QString &user, const QString &email,
                                   const QString &password, const QString &password2,
                                   const QString &gender, const QString &captcha)
{
    const QString u = user.trimmed();
    const QString e = email.trimmed();
    if (u.isEmpty() || e.isEmpty() || password.isEmpty()) {
        emit toast(QStringLiteral("用户名 / 邮箱 / 密码都不能为空"), QStringLiteral("danger"));
        return false;
    }
    if (password != password2) {
        emit toast(QStringLiteral("两次输入的密码不一致"), QStringLiteral("danger"));
        return false;
    }
    if (captcha.trimmed().isEmpty()) {
        emit toast(QStringLiteral("请填写验证码"), QStringLiteral("danger"));
        return false;
    }
    if (!Begin(QStringLiteral("register")))
        return false;
    AppContext::I().account()->Register(u, e, password, password2,
                                        gender.isEmpty() ? QStringLiteral("Male") : gender,
                                        captcha.trimmed());
    return true;
}

bool AccountOpsVm::resetPassword(const QString &email)
{
    const QString e = email.trimmed();
    if (e.isEmpty()) {
        emit toast(QStringLiteral("请填写邮箱"), QStringLiteral("danger"));
        return false;
    }
    if (!Begin(QStringLiteral("reset")))
        return false;
    AppContext::I().account()->ResetPassword(e);
    return true;
}

bool AccountOpsVm::resendVerifyMail(const QString &user, const QString &password)
{
    const QString u = user.trimmed();
    if (u.isEmpty() || password.isEmpty()) {
        emit toast(QStringLiteral("用户名与密码都不能为空"), QStringLiteral("danger"));
        return false;
    }
    if (!Begin(QStringLiteral("verify")))
        return false;
    AppContext::I().account()->ResendVerifyMail(u, password);
    return true;
}

void AccountOpsVm::refreshCaptcha()
{
    if (captchaLoading_)
        return;
    JmAccount *acc = AppContext::I().account();
    if (!acc) {
        captchaError_ = QStringLiteral("账号服务不可用");
        emit captchaChanged();
        return;
    }
    captchaLoading_ = true;
    captchaError_.clear();
    emit captchaChanged();
    acc->FetchCaptcha();
}

void AccountOpsVm::clearMessage()
{
    if (message_.isEmpty() && error_.isEmpty())
        return;
    message_.clear();
    error_.clear();
    messageOk_ = false;
    emit stateChanged();
}
