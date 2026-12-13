// 账号网页端点（QML 单例 AccountOps）：注册 / 找回密码 / 重发验证邮件 / 图形验证码。
//
// 内核 JmAccount 早已实现这四条流程（走站点网页表单，不走加密 API），之前缺的只是
// 界面。这里只做适配：把 JmAccount 的信号转成界面能绑定的属性，验证码图片转成
// QML Image 能直接吃的 data URI。
//
// 不做的事：登录本身仍在 AppVm（走 JmApi 的加密 /login）。
#pragma once

#include <QObject>
#include <QString>

class JmAccount;

class AccountOpsVm : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)
    Q_PROPERTY(bool messageOk READ messageOk NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // 验证码：data URI（image/png;base64,...），空串 = 还没取
    Q_PROPERTY(QString captchaSource READ captchaSource NOTIFY captchaChanged)
    Q_PROPERTY(bool captchaLoading READ captchaLoading NOTIFY captchaChanged)
    Q_PROPERTY(QString captchaError READ captchaError NOTIFY captchaChanged)

public:
    static AccountOpsVm &I();

    bool busy() const { return busy_; }
    QString message() const { return message_; }
    bool messageOk() const { return messageOk_; }
    QString error() const { return error_; }
    QString captchaSource() const { return captchaSource_; }
    bool captchaLoading() const { return captchaLoading_; }
    QString captchaError() const { return captchaError_; }

    Q_INVOKABLE bool registerAccount(const QString &user, const QString &email,
                                     const QString &password, const QString &password2,
                                     const QString &gender, const QString &captcha);
    Q_INVOKABLE bool resetPassword(const QString &email);
    Q_INVOKABLE bool resendVerifyMail(const QString &user, const QString &password);
    Q_INVOKABLE void refreshCaptcha();
    Q_INVOKABLE void clearMessage();

signals:
    void stateChanged();
    void captchaChanged();
    void toast(QString text, QString tone);

private:
    AccountOpsVm();
    // 所有提交共用：非空校验 + 防连点 + 状态复位
    bool Begin(const QString &what);
    void Finish(bool ok, const QString &text);

    bool busy_ = false;
    QString message_;
    bool messageOk_ = false;
    QString error_;
    QString captchaSource_;
    bool captchaLoading_ = false;
    QString captchaError_;
};
