// 设计令牌：新页面层唯一的视觉来源。
//
// 旧页面层是「C++ UiTokens + 基座 QSS 字面量 + 642 行 C++ 覆盖层 + 26 处内联
// setStyleSheet」四层并存，同一个主色在 qss 里出现 24 次，改一处要同步多处；
// 自绘控件里还写死了只对深色成立的颜色（浅色主题下描边直接不可见）。
// 这里把颜色 / 间距 / 圆角 / 字号 / 动效时长收敛成一个 QObject 单例，QML 只读它，
// 不允许任何组件自带颜色字面量。
#pragma once

#include <QColor>
#include <QObject>
#include <QString>

class QTimer;

class Theme : public QObject
{
    Q_OBJECT

    // 模式与强调色（写盘到 ui.ini [ui]，与旧层的 "theme" 键兼容）
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY changed)
    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(QString accentName READ accentName WRITE setAccentName NOTIFY changed)
    Q_PROPERTY(QString themeName READ themeName NOTIFY changed)
    // 界面整体缩放：同时缩放字体、间距、圆角、触控尺寸与卡片
    Q_PROPERTY(qreal fontScale READ fontScale WRITE setFontScale NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY changed)

    // 颜色
    Q_PROPERTY(QColor bg READ bg NOTIFY changed)
    Q_PROPERTY(QColor bgAlt READ bgAlt NOTIFY changed)
    Q_PROPERTY(QColor surface READ surface NOTIFY changed)
    Q_PROPERTY(QColor surfaceAlt READ surfaceAlt NOTIFY changed)
    Q_PROPERTY(QColor surfaceHover READ surfaceHover NOTIFY changed)
    Q_PROPERTY(QColor overlay READ overlay NOTIFY changed)
    Q_PROPERTY(QColor text READ text NOTIFY changed)
    Q_PROPERTY(QColor textDim READ textDim NOTIFY changed)
    Q_PROPERTY(QColor textFaint READ textFaint NOTIFY changed)
    Q_PROPERTY(QColor onAccent READ onAccent NOTIFY changed)
    Q_PROPERTY(QColor divider READ divider NOTIFY changed)
    Q_PROPERTY(QColor dividerStrong READ dividerStrong NOTIFY changed)
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentHover READ accentHover NOTIFY changed)
    Q_PROPERTY(QColor accentSoft READ accentSoft NOTIFY changed)
    Q_PROPERTY(QColor danger READ danger NOTIFY changed)
    Q_PROPERTY(QColor dangerSoft READ dangerSoft NOTIFY changed)
    Q_PROPERTY(QColor success READ success NOTIFY changed)
    Q_PROPERTY(QColor warning READ warning NOTIFY changed)
    Q_PROPERTY(QColor info READ info NOTIFY changed)
    Q_PROPERTY(QColor scrim READ scrim NOTIFY changed)
    Q_PROPERTY(QColor shadow READ shadow NOTIFY changed)
    // 阅读器遮罩：亮度压暗（纯黑）与夜间滤镜（琥珀色），与主题深浅无关
    Q_PROPERTY(QColor readerDim READ readerDim CONSTANT)
    Q_PROPERTY(QColor nightTint READ nightTint CONSTANT)

    // 间距（4 的倍数，已乘 fontScale）
    Q_PROPERTY(int spaceXs READ spaceXs NOTIFY changed)
    Q_PROPERTY(int spaceSm READ spaceSm NOTIFY changed)
    Q_PROPERTY(int spaceMd READ spaceMd NOTIFY changed)
    Q_PROPERTY(int spaceLg READ spaceLg NOTIFY changed)
    Q_PROPERTY(int spaceXl READ spaceXl NOTIFY changed)
    Q_PROPERTY(int spaceXxl READ spaceXxl NOTIFY changed)

    // 圆角（已乘 fontScale）
    Q_PROPERTY(int radiusSm READ radiusSm NOTIFY changed)
    Q_PROPERTY(int radiusMd READ radiusMd NOTIFY changed)
    Q_PROPERTY(int radiusLg READ radiusLg NOTIFY changed)

    // 字号（已乘 fontScale）
    Q_PROPERTY(int fontCaption READ fontCaption NOTIFY changed)
    Q_PROPERTY(int fontBody READ fontBody NOTIFY changed)
    Q_PROPERTY(int fontSubtitle READ fontSubtitle NOTIFY changed)
    Q_PROPERTY(int fontTitle READ fontTitle NOTIFY changed)
    Q_PROPERTY(int fontDisplay READ fontDisplay NOTIFY changed)

    // 动效：motionEnabled 是最终生效值（用户开关 + 系统减少动效 + --no-anim 三者取与）；
    // duration* 在动效关闭时返回 0，所有 QML 动画直接读令牌即可，逻辑不变只退化为终值。
    Q_PROPERTY(bool motionEnabled READ motionEnabled WRITE setMotionEnabled NOTIFY changed)
    Q_PROPERTY(bool systemReducedMotion READ systemReducedMotion NOTIFY changed)
    Q_PROPERTY(bool lowPerformance READ lowPerformance NOTIFY changed)
    Q_PROPERTY(bool shimmerEnabled READ shimmerEnabled NOTIFY changed)
    Q_PROPERTY(bool autoDegradeEnabled READ autoDegradeEnabled CONSTANT)
    Q_PROPERTY(qreal motionScale READ motionScale NOTIFY changed)
    Q_PROPERTY(int durationFast READ durationFast NOTIFY changed)
    Q_PROPERTY(int durationBase READ durationBase NOTIFY changed)
    Q_PROPERTY(int durationSlow READ durationSlow NOTIFY changed)

    // 触控命中区下限（dp，已乘 fontScale）：旧层 PolishHitTargets 强制 44dp，新层统一遵守
    Q_PROPERTY(int touchMin READ touchMin NOTIFY changed)

public:
    static Theme &I();

    // 读盘 + 跟随系统深浅色 + 跟随 AppFont；必须在 QML 引擎加载前调用
    void Init();

    QString mode() const { return mode_; }
    bool dark() const { return dark_; }
    QString accentName() const { return accentName_; }
    QString themeName() const;
    qreal fontScale() const { return fontScale_; }
    QString fontFamily() const { return fontFamily_; }

    void setMode(const QString &mode);
    void setAccentName(const QString &name);
    void setFontScale(qreal scale);

    // 旧层兼容：接受 "dark_orange" / "light_teal" 这类名字
    Q_INVOKABLE void applyThemeName(const QString &name);
    // 供 QML 做透明度派生，避免组件里自己写 rgba 字面量
    Q_INVOKABLE QColor withAlpha(const QColor &c, qreal alpha) const;

    QColor bg() const { return bg_; }
    QColor bgAlt() const { return bgAlt_; }
    QColor surface() const { return surface_; }
    QColor surfaceAlt() const { return surfaceAlt_; }
    QColor surfaceHover() const { return surfaceHover_; }
    QColor overlay() const { return overlay_; }
    QColor text() const { return text_; }
    QColor textDim() const { return textDim_; }
    QColor textFaint() const { return textFaint_; }
    QColor onAccent() const { return onAccent_; }
    QColor divider() const { return divider_; }
    QColor dividerStrong() const { return dividerStrong_; }
    QColor accent() const { return accent_; }
    QColor accentHover() const { return accentHover_; }
    QColor accentSoft() const { return accentSoft_; }
    QColor danger() const { return danger_; }
    QColor dangerSoft() const { return dangerSoft_; }
    QColor success() const { return success_; }
    QColor warning() const { return warning_; }
    QColor info() const { return info_; }
    QColor scrim() const { return scrim_; }
    QColor shadow() const { return shadow_; }
    QColor readerDim() const { return readerDim_; }
    QColor nightTint() const { return nightTint_; }

    int spaceXs() const { return scaled(4); }
    int spaceSm() const { return scaled(8); }
    int spaceMd() const { return scaled(12); }
    int spaceLg() const { return scaled(16); }
    int spaceXl() const { return scaled(24); }
    int spaceXxl() const { return scaled(32); }

    int radiusSm() const { return scaled(4); }
    int radiusMd() const { return scaled(8); }
    int radiusLg() const { return scaled(12); }

    int fontCaption() const { return scaled(12); }
    int fontBody() const { return scaled(14); }
    int fontSubtitle() const { return scaled(16); }
    int fontTitle() const { return scaled(20); }
    int fontDisplay() const { return scaled(24); }

    bool motionEnabled() const;
    bool systemReducedMotion() const { return systemReducedMotion_; }
    bool lowPerformance() const { return lowPerformance_; }
    bool autoDegradeEnabled() const { return autoDegradeEnabled_; }
    // 低性能档关闭微光/自旋等纯装饰循环，但保留必要的位移动画（时长减半）。
    bool shimmerEnabled() const { return motionEnabled() && !lowPerformance_; }
    void setMotionEnabled(bool on);
    void SetLowPerformance(bool on);
    void SetAutoDegradeEnabled(bool on) { autoDegradeEnabled_ = on; }
    // QML 帧率探针在持续掉帧时运行期降档。
    Q_INVOKABLE void EnableLowPerformance() { SetLowPerformance(true); }
    // 全局时长倍率（DPR/刷新率/低性能档之外的微调），必须在 Init() 前设置。
    qreal motionScale() const { return motionScale_; }
    void SetMotionScale(qreal scale) { motionScale_ = qBound(0.5, scale, 2.0); }

    // --no-anim：只对本次进程生效，不写 ui.ini；必须在 Init() 之前设置。
    void SetCommandLineMotionDisabled(bool disabled) { forceMotionDisabled_ = disabled; }
    bool motionForcedOff() const { return forceMotionDisabled_; }

    int durationFast() const { return scalarDuration(lowPerformance_ ? 60 : 120); }
    int durationBase() const { return scalarDuration(lowPerformance_ ? 90 : 180); }
    int durationSlow() const { return scalarDuration(lowPerformance_ ? 120 : 240); }

    int touchMin() const { return scaled(44); }

signals:
    void changed();

private:
    Theme() = default;
    void Rebuild();
    void Persist() const;
    int scaled(int px) const;
    void SyncSystemScheme();
    void RefreshSystemMotion();
    int scalarDuration(int baseMs) const
    {
        if (!motionEnabled())
            return 0;
        return qMax(1, qRound(baseMs * motionScale_));
    }

    QString mode_ = QStringLiteral("system");
    QString accentName_ = QStringLiteral("orange");
    bool dark_ = true;
    qreal fontScale_ = 1.0;
    QString fontFamily_;

    bool motionEnabledPref_ = true;   // 用户开关（写盘）
    bool systemReducedMotion_ = false;
    bool forceMotionDisabled_ = false;   // --no-anim
    bool lowPerformance_ = false;        // 启动时按环境/渲染后端判定
    bool autoDegradeEnabled_ = true;
    qreal motionScale_ = 1.0;
    QTimer *motionPoll_ = nullptr;        // 系统设置可能在运行中变化

    QColor bg_, bgAlt_, surface_, surfaceAlt_, surfaceHover_, overlay_;
    QColor text_, textDim_, textFaint_, onAccent_;
    QColor divider_, dividerStrong_;
    QColor accent_, accentHover_, accentSoft_;
    QColor danger_, dangerSoft_, success_, warning_, info_;
    QColor scrim_, shadow_;
    QColor readerDim_, nightTint_;
};
