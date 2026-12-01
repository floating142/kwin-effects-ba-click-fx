// SPDX-License-Identifier: GPL-3.0-or-later
// BA Click FX 的 KCM 配置模块。

#pragma once

#include "input/applicationfilter.h"

#include <KCModule>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QSize>
#include <QTimer>

#include "ui_baclickfxconfig.h"

class QDBusPendingCallWatcher;
class QJsonObject;

/// 读写 BA Click FX 配置并通知 KWin 重新加载参数。
class BaClickFxEffectConfig : public KCModule
{
    Q_OBJECT

public:
    explicit BaClickFxEffectConfig(QObject *parent, const KPluginMetaData &data);
    ~BaClickFxEffectConfig() override;

public Q_SLOTS:
    void load() override;
    void save() override;
    void defaults() override;

private:
    /// 根据当前滑块值刷新数值标签。
    void updateValueLabels();
    void sendPreview();
    void dispatchPreview();
    void restorePersistedPreview();
    QJsonObject editedOutputScaleOverrides() const;
    int selectedTriggerButtons() const;
    void setTriggerButtons(int buttons);
    int selectedFrameRateLimit() const;
    void setFrameRateLimit(int fps);
    double selectedTrailDurationScale() const;
    double selectedTrailWidthScale() const;
    void setTrailAppearance(double durationScale, double widthScale);
    void updateTrailOptions();
    void updateGlobalScaleVisibility();
    void rebuildOutputScaleEditors();
    void refreshOutputMetadata();
    void rebuildExcludedApplications();
    void pickExcludedApplication();
    void removeSelectedExcludedApplications();
    QHash<QString, class QSlider *> m_outputSliders;
    QHash<QString, class QLabel *> m_outputLabels;
    QHash<QString, class QToolButton *> m_outputResetButtons;
    QPointer<QWidget> m_outputScaleContainer;
    QSet<QString> m_outputOverrides;
    bool m_outputOverridesReset = false;
    QHash<QString, QString> m_outputIds;
    QHash<QString, QSize> m_outputNativeSizes;
    QTimer m_outputRefreshDebounce;
    bool m_outputRefreshPending = false;
    QTimer m_previewDebounce;
    QPointer<QDBusPendingCallWatcher> m_outputRefreshWatcher;
    QPointer<QDBusPendingCallWatcher> m_windowPickerWatcher;
    QVector<baclickfx::ExcludedApplication> m_excludedApplications;

    Ui::BaClickFxEffectConfigForm m_ui;
};
