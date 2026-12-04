// SPDX-License-Identifier: GPL-3.0-or-later
// BA Click FX KCM 实现。配置键、默认值和范围与特效本体共用 baclickfxdefaults.h。

#include "baclickfxconfig.h"

#include "baclickfxdefaults.h"
#include "render/outputscaleutils.h"
#include "input/mousebuttonutils.h"

#include <KConfigGroup>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KService>
#include <KSharedConfig>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QApplication>
#include <QGuiApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QProcess>
#include <QTimer>
#include <QStandardPaths>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QScreen>
#include <QSlider>
#include <QPushButton>
#include <QToolButton>
#include <QIcon>
#include <QLabel>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace def = baclickfx::defaults;

namespace
{
// QSlider 仅保存整数，因此小数配置统一缩放 100 倍。
constexpr int kSliderScale = 100;
constexpr int kCustomFrameRate = -1;

QString sliderScaleText(int value)
{
    return QString::number(value / double(kSliderScale), 'f', 2);
}

QString applicationIdentifier(const baclickfx::ExcludedApplication &application)
{
    const baclickfx::ApplicationIdentity &identity = application.identity;
    switch (identity.kind) {
    case baclickfx::ApplicationIdentityKind::DesktopFile:
        return i18n("Desktop file · %1", identity.value);
    case baclickfx::ApplicationIdentityKind::Launcher: {
        const QString id = identity.value.section(u':', 1);
        const QString component = identity.qualifier;
        return i18n("Steam · %1", QStringLiteral("%1 · %2").arg(id, component));
    }
    case baclickfx::ApplicationIdentityKind::Process:
        return i18n("Process · %1", identity.value.section(u'/', -1));
    case baclickfx::ApplicationIdentityKind::WindowClass: {
        const QString windowClass = identity.qualifier.isEmpty()
            ? identity.value
            : QStringLiteral("%1 / %2").arg(identity.value, identity.qualifier);
        return i18n("Window class · %1", windowClass);
    }
    case baclickfx::ApplicationIdentityKind::Invalid:
        return {};
    }
    return {};
}

QString applicationIdentityDetails(const baclickfx::ExcludedApplication &application)
{
    const baclickfx::ApplicationIdentity &identity = application.identity;
    switch (identity.kind) {
    case baclickfx::ApplicationIdentityKind::DesktopFile:
        return identity.value;
    case baclickfx::ApplicationIdentityKind::Launcher:
        return QStringLiteral("%1\n%2").arg(identity.value, identity.qualifier);
    case baclickfx::ApplicationIdentityKind::Process:
        return identity.qualifier.isEmpty()
            ? identity.value
            : QStringLiteral("%1\n%2").arg(identity.value, identity.qualifier);
    case baclickfx::ApplicationIdentityKind::WindowClass:
        return identity.qualifier.isEmpty()
            ? identity.value
            : QStringLiteral("%1 / %2").arg(identity.value, identity.qualifier);
    case baclickfx::ApplicationIdentityKind::Invalid:
        return {};
    }
    return {};
}

QString applicationDisplayName(const baclickfx::ApplicationIdentity &identity,
                               const baclickfx::ProcessIdentity &process,
                               const QString &caption)
{
    if (identity.kind == baclickfx::ApplicationIdentityKind::DesktopFile) {
        const KService::Ptr service = KService::serviceByDesktopName(identity.value);
        if (service && !service->name().isEmpty()) {
            return service->name();
        }
    }
    if (!process.command.isEmpty()) {
        return process.command.section(u'/', -1);
    }
    if (identity.isValid()) {
        return identity.value;
    }
    return caption.trimmed();
}

}

K_PLUGIN_CLASS(BaClickFxEffectConfig)

BaClickFxEffectConfig::BaClickFxEffectConfig(QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data)
{
    const QFileInfo plugin(data.fileName());
    if (plugin.isAbsolute()) {
        // Keep the loaded module and its catalog together when both user and
        // system installations exist. The relative path also works in staging.
        KLocalizedString::addDomainLocaleDir(QByteArrayLiteral(TRANSLATION_DOMAIN),
            QDir::cleanPath(plugin.absoluteDir().absoluteFilePath(QStringLiteral(BA_CLICK_FX_CONFIG_LOCALE_DIR))));
    }
    // setupUi() 负责为 KCModule 页面安装布局。
    m_ui.setupUi(widget());

    // 运行时范围来自共享默认值；.ui 中的范围仅用于 Designer 预览。
    m_ui.timeScaleSlider->setRange(int(def::kTimeScaleMin * kSliderScale),
                                   int(def::kTimeScaleMax * kSliderScale));
    m_ui.globalScaleSlider->setRange(int(def::kGlobalScaleMin * kSliderScale),
                                     int(def::kGlobalScaleMax * kSliderScale));
    m_ui.trailDurationSlider->setRange(qRound(def::kTrailDurationScaleMin * kSliderScale),
                                      qRound(def::kTrailDurationScaleMax * kSliderScale));
    m_ui.trailWidthSlider->setRange(qRound(def::kTrailWidthScaleMin * kSliderScale),
                                   qRound(def::kTrailWidthScaleMax * kSliderScale));
    m_ui.trailDurationValueLabel->setMinimumWidth(m_ui.trailDurationValueLabel->fontMetrics()
        .horizontalAdvance(sliderScaleText(m_ui.trailDurationSlider->maximum())));
    m_ui.trailWidthValueLabel->setMinimumWidth(m_ui.trailWidthValueLabel->fontMetrics()
        .horizontalAdvance(sliderScaleText(m_ui.trailWidthSlider->maximum())));
    setTrailAppearance(def::kTrailScaleInherit, def::kTrailScaleInherit);
    updateValueLabels();
    int index = 0;
    for (int fps : {def::kFrameRateLimitDefault, 30, 60, 120, kCustomFrameRate}) {
        m_ui.frameRateLimitComboBox->setItemData(index++, fps);
    }
    index = 0;
    for (int fps : {def::kBatteryFrameRateLimitDefault, 60, 30}) {
        m_ui.batteryFrameRateLimitComboBox->setItemData(index++, fps);
    }
    connect(m_ui.batteryFrameRateLimitComboBox, &QComboBox::currentIndexChanged, this, [this] {
        markAsChanged();
        sendPreview();
    });
    m_ui.customFrameRateSpinBox->setRange(def::kFrameRateLimitMin, def::kFrameRateLimitMax);
    m_ui.customFrameRateSpinBox->hide();
    connect(m_ui.frameRateLimitComboBox, &QComboBox::currentIndexChanged, this, [this] {
        m_ui.customFrameRateSpinBox->setVisible(
            m_ui.frameRateLimitComboBox->currentData().toInt() == kCustomFrameRate);
        markAsChanged();
        sendPreview();
    });
    connect(m_ui.customFrameRateSpinBox, &QSpinBox::valueChanged, this, [this] {
        if (m_ui.frameRateLimitComboBox->currentData().toInt() == kCustomFrameRate) {
            markAsChanged();
            sendPreview();
        }
    });
    for (auto *checkBox : {m_ui.protectDesktopCheckBox, m_ui.skipBackgroundCheckBox,
                          m_ui.pauseAlwaysTrailOnBatteryCheckBox}) {
        connect(checkBox, &QCheckBox::toggled, this, [this] {
            markAsChanged();
            sendPreview();
        });
    }

    // 所有可编辑控件变化时由 KCModule 更新「应用」按钮状态。
    connect(m_ui.enableClickCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.enableClickCheckBox, &QCheckBox::toggled, this, [this] { sendPreview(); });
    for (auto *checkBox : {m_ui.leftButtonCheckBox, m_ui.rightButtonCheckBox, m_ui.middleButtonCheckBox}) {
        connect(checkBox, &QCheckBox::toggled, this, [this] {
            markAsChanged();
            sendPreview();
        });
    }
    connect(m_ui.disableOnFullscreenCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.disableOnFullscreenCheckBox, &QCheckBox::toggled,
            this, [this] { sendPreview(); });
    connect(m_ui.desktopOnlyCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.desktopOnlyCheckBox, &QCheckBox::toggled,
            this, [this] { sendPreview(); });
    connect(m_ui.excludeApplicationsCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.excludeApplicationsCheckBox, &QCheckBox::toggled,
            this, [this](bool enabled) {
        m_ui.excludedApplicationsGroupBox->setVisible(enabled);
        sendPreview();
    });
    connect(m_ui.addExcludedApplicationButton, &QPushButton::clicked,
            this, &BaClickFxEffectConfig::pickExcludedApplication);
    connect(m_ui.removeExcludedApplicationButton, &QPushButton::clicked,
            this, &BaClickFxEffectConfig::removeSelectedExcludedApplications);
    connect(m_ui.excludedApplicationsTreeWidget, &QTreeWidget::itemSelectionChanged,
            this, [this]() {
        m_ui.removeExcludedApplicationButton->setEnabled(
            !m_ui.excludedApplicationsTreeWidget->selectedItems().isEmpty());
    });
    m_ui.excludedApplicationsGroupBox->setVisible(false);
    connect(m_ui.timeScaleSlider, &QSlider::valueChanged,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.globalScaleSlider, &QSlider::valueChanged,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.timeScaleSlider, &QSlider::valueChanged, this, [this] { sendPreview(); });
    connect(m_ui.globalScaleSlider, &QSlider::valueChanged, this, [this] { sendPreview(); });
    connect(m_ui.enableTrailCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.enableTrailCheckBox, &QCheckBox::toggled,
            this, [this] { sendPreview(); });
    connect(m_ui.alwaysTrailCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.alwaysTrailCheckBox, &QCheckBox::toggled,
            this, [this] { sendPreview(); });
    connect(m_ui.enableDistanceEmitterCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.enableDistanceEmitterCheckBox, &QCheckBox::toggled,
            this, [this] { sendPreview(); });
    connect(m_ui.enableTrailCheckBox, &QCheckBox::toggled, this, &BaClickFxEffectConfig::updateTrailOptions);
    for (const auto &[checkBox, slider] : {
             std::pair{m_ui.customTrailDurationCheckBox, m_ui.trailDurationSlider},
             std::pair{m_ui.customTrailWidthCheckBox, m_ui.trailWidthSlider},
         }) {
        connect(checkBox, &QCheckBox::toggled, this, [this] {
            updateTrailOptions();
            markAsChanged();
            sendPreview();
        });
        connect(slider, &QSlider::valueChanged, this, [this] {
            updateValueLabels();
            markAsChanged();
            sendPreview();
        });
    }
    connect(m_ui.logLevelComboBox, &QComboBox::currentIndexChanged,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.debugDamageCheckBox, &QCheckBox::toggled,
            this, &BaClickFxEffectConfig::markAsChanged);
    connect(m_ui.copyDiagnosticsButton, &QPushButton::clicked, this, [this]() {
        QDBusMessage message = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.KWin"),
            QStringLiteral("/Effects"),
            QStringLiteral("org.kde.kwin.Effects"),
            QStringLiteral("debug"));
        message << QStringLiteral("kwin4_effect_ba_click_fx")
                << QStringLiteral("diagnostics");

        auto *watcher = new QDBusPendingCallWatcher(
            QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this](QDBusPendingCallWatcher *call) {
            const QDBusPendingReply<QString> reply = *call;
            if (!reply.isError() && !reply.value().isEmpty()) {
                QApplication::clipboard()->setText(reply.value());
                m_ui.copyDiagnosticsButton->setText(i18n("Copied"));
                QTimer::singleShot(1500, this, [this]() {
                    m_ui.copyDiagnosticsButton->setText(i18n("Copy diagnostics"));
                });
            } else {
                m_ui.copyDiagnosticsButton->setText(i18n("Failed"));
                QTimer::singleShot(1500, this, [this]() {
                    m_ui.copyDiagnosticsButton->setText(i18n("Copy diagnostics"));
                });
            }
            call->deleteLater();
        });
    });
    connect(m_ui.openDiagnosticsDirButton, &QPushButton::clicked, this, []() {
        const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
            + QStringLiteral("/ba-click-fx/diagnostics");
        QDir().mkpath(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    });
    connect(m_ui.generateDiagnosticsButton, &QPushButton::clicked, this, [this]() {
        QDBusMessage message = QDBusMessage::createMethodCall(
            QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
            QStringLiteral("org.kde.kwin.Effects"), QStringLiteral("debug"));
        message << QStringLiteral("kwin4_effect_ba_click_fx")
                << QStringLiteral("diagnostics");
        auto *watcher = new QDBusPendingCallWatcher(
            QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this](QDBusPendingCallWatcher *call) {
            const QDBusPendingReply<QString> reply = *call;
            if (!reply.isError() && !reply.value().isEmpty()) {
                const QString dir = QStandardPaths::writableLocation(
                    QStandardPaths::GenericCacheLocation)
                    + QStringLiteral("/ba-click-fx/diagnostics");
                QDir().mkpath(dir);
                const QString path = dir + QStringLiteral("/ba-click-fx-")
                    + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))
                    + QStringLiteral(".txt");
                QFile report(path);
                if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    report.write("[diagnostics]\n");
                    report.write(reply.value().toUtf8());
                    report.write("\n\n[recent_logs]\n");
                    report.close();
                    auto *journal = new QProcess(this);
                    const QString reportPath = path;
                    connect(journal, &QProcess::finished, this,
                            [this, journal, reportPath](int, QProcess::ExitStatus) {
                        QFile reportFile(reportPath);
                        if (reportFile.open(QIODevice::Append | QIODevice::Text)) {
                            reportFile.write(journal->readAllStandardOutput());
                            reportFile.close();
                            m_ui.generateDiagnosticsButton->setText(i18n("Generated"));
                        } else {
                            m_ui.generateDiagnosticsButton->setText(i18n("Failed"));
                        }
                        QTimer::singleShot(1500, this, [this]() {
                            m_ui.generateDiagnosticsButton->setText(i18n("Generate report"));
                        });
                        journal->deleteLater();
                    });
                    journal->start(QStringLiteral("journalctl"),
                                   {QStringLiteral("--user"), QStringLiteral("--since=-2min"),
                                    QStringLiteral("-n"), QStringLiteral("200"),
                                    QStringLiteral("-o"), QStringLiteral("cat"),
                                    QStringLiteral("QT_CATEGORY=kwin_effect_ba_click_fx")});
                } else {
                    m_ui.generateDiagnosticsButton->setText(i18n("Failed"));
                    QTimer::singleShot(1500, this, [this]() {
                        m_ui.generateDiagnosticsButton->setText(i18n("Generate report"));
                    });
                }
            } else {
                m_ui.generateDiagnosticsButton->setText(i18n("Failed"));
                QTimer::singleShot(1500, this, [this]() {
                    m_ui.generateDiagnosticsButton->setText(i18n("Generate report"));
                });
            }
            call->deleteLater();
        });
    });

    // 滑块变化时同步刷新数值标签。
    connect(m_ui.timeScaleSlider, &QSlider::valueChanged, this, [this](int value) {
        m_ui.timeScaleValueLabel->setText(QString::number(value / double(kSliderScale), 'f', 2));
    });
    connect(m_ui.globalScaleSlider, &QSlider::valueChanged, this, [this](int value) {
        m_ui.globalScaleValueLabel->setText(QString::number(value / double(kSliderScale), 'f', 2));
    });
    connect(m_ui.showOutputScaleCheckBox, &QCheckBox::toggled, this, [this](bool enabled) {
        m_ui.outputScaleGroupBox->setVisible(enabled && !m_outputSliders.isEmpty());
        updateGlobalScaleVisibility();
        markAsChanged();
        sendPreview();
    });
    const auto scheduleOutputRefresh = [this]() {
        m_outputRefreshPending = true;
        if (!needsSave()) m_outputRefreshDebounce.start();
    };
    connect(qApp, &QGuiApplication::screenAdded, this, scheduleOutputRefresh);
    connect(qApp, &QGuiApplication::screenRemoved, this, scheduleOutputRefresh);
    connect(this, &KCModule::needsSaveChanged, this, [this]() {
        if (!needsSave() && m_outputRefreshPending) m_outputRefreshDebounce.start();
    });
    m_outputRefreshDebounce.setSingleShot(true);
    m_outputRefreshDebounce.setInterval(100);
    connect(&m_outputRefreshDebounce, &QTimer::timeout, this, [this]() {
        if (!needsSave()) refreshOutputMetadata();
    });
    m_previewDebounce.setSingleShot(true);
    m_previewDebounce.setInterval(75);
    connect(&m_previewDebounce, &QTimer::timeout,
            this, &BaClickFxEffectConfig::dispatchPreview);
}

BaClickFxEffectConfig::~BaClickFxEffectConfig()
{
    // 预览只修改 KWin 内存状态；关闭页面时恢复 kwinrc 中最后保存的值，
    // 使取消操作真正撤销预览。
    restorePersistedPreview();
}

void BaClickFxEffectConfig::rebuildExcludedApplications()
{
    QTreeWidget *tree = m_ui.excludedApplicationsTreeWidget;
    tree->clear();
    for (int index = 0; index < m_excludedApplications.size(); ++index) {
        const baclickfx::ExcludedApplication &application = m_excludedApplications.at(index);
        const QString identifier = applicationIdentifier(application);
        const QString displayName = !application.displayName.isEmpty()
            ? application.displayName
            : identifier;
        auto *item = new QTreeWidgetItem(tree, {displayName, identifier});
        item->setData(0, Qt::UserRole, index);
        item->setToolTip(0, displayName);
        item->setToolTip(1, applicationIdentityDetails(application));
    }
    tree->resizeColumnToContents(0);
    m_ui.removeExcludedApplicationButton->setEnabled(false);
}

void BaClickFxEffectConfig::pickExcludedApplication()
{
    if (m_windowPickerWatcher) {
        return;
    }

    // KWin 原生选窗会正确处理 Wayland/X11，并在 Esc 时以 UserCancel 结束。
    // 配置页只消费它返回的稳定应用标识，不自行抓取全局输入。
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/KWin"),
        QStringLiteral("org.kde.KWin"), QStringLiteral("queryWindowInfo"));
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(
            message, std::numeric_limits<int>::max()), this);
    m_windowPickerWatcher = watcher;
    m_ui.addExcludedApplicationButton->setEnabled(false);
    m_ui.addExcludedApplicationButton->setText(i18n("Click a window…"));

    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher *call) {
        const QDBusPendingReply<QVariantMap> reply = *call;
        if (m_windowPickerWatcher == call) {
            m_windowPickerWatcher = nullptr;
        }
        m_ui.addExcludedApplicationButton->setEnabled(true);
        m_ui.addExcludedApplicationButton->setText(i18n("Pick window…"));
        call->deleteLater();

        if (reply.isError()) {
            if (reply.error().name() != QLatin1String("org.kde.KWin.Error.UserCancel")) {
                QMessageBox::warning(widget(), i18n("Window selection failed"),
                                     reply.error().message());
            }
            return;
        }

        const QVariantMap info = reply.value();
        const qint64 pid = info.value(QStringLiteral("pid")).toLongLong();
        const QString desktopFile = baclickfx::normalizeApplicationId(
            info.value(QStringLiteral("desktopFile")).toString());
        // desktop-file ID 足以代表整个应用；仅在缺失时读取进程身份。
        const baclickfx::ProcessIdentity process = desktopFile.isEmpty()
            ? baclickfx::processIdentity(pid) : baclickfx::ProcessIdentity();
        const baclickfx::ApplicationIdentity identity = baclickfx::identifyApplication(
            desktopFile,
            info.value(QStringLiteral("resourceClass")).toString(),
            info.value(QStringLiteral("resourceName")).toString(),
            process);
        baclickfx::ExcludedApplication application{
            .identity = identity,
            .displayName = applicationDisplayName(
                identity, process, info.value(QStringLiteral("caption")).toString()),
        };
        if (!application.identity.isValid()) {
            QMessageBox::warning(widget(), i18n("Application cannot be identified"),
                                 i18n("The selected window does not provide a stable application identifier."));
            return;
        }
        if (baclickfx::containsExcludedApplication(m_excludedApplications, application)) {
            QMessageBox::information(widget(), i18n("Application already excluded"),
                                     i18n("This application is already in the exclusion list."));
            return;
        }

        const QString identifier = applicationIdentifier(application);
        const QString displayName = !application.displayName.isEmpty()
            ? application.displayName
            : identifier;
        const QString confirmation = i18n(
            "Exclude all windows belonging to %1?\n\nApplication identifier: %2",
            displayName, identifier);
        QMessageBox confirmationBox(QMessageBox::Question, i18n("Exclude application"),
                                    confirmation, QMessageBox::Cancel, widget());
        QPushButton *excludeButton = confirmationBox.addButton(
            i18n("Exclude"), QMessageBox::AcceptRole);
        confirmationBox.setDefaultButton(excludeButton);
        confirmationBox.exec();
        if (confirmationBox.clickedButton() != excludeButton) {
            return;
        }

        m_excludedApplications.push_back(std::move(application));
        rebuildExcludedApplications();
        markAsChanged();
        sendPreview();
    });
}

void BaClickFxEffectConfig::removeSelectedExcludedApplications()
{
    QList<int> indices;
    for (QTreeWidgetItem *item : m_ui.excludedApplicationsTreeWidget->selectedItems()) {
        indices.append(item->data(0, Qt::UserRole).toInt());
    }
    std::sort(indices.begin(), indices.end(), std::greater<int>());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    for (int index : indices) {
        if (index >= 0 && index < m_excludedApplications.size()) {
            m_excludedApplications.removeAt(index);
        }
    }
    if (!indices.isEmpty()) {
        rebuildExcludedApplications();
        markAsChanged();
        sendPreview();
    }
}

void BaClickFxEffectConfig::rebuildOutputScaleEditors()
{
    auto *layout = m_ui.outputScaleGroupBox->findChild<QVBoxLayout *>(QStringLiteral("outputScaleLayout"));
    if (!layout) return;
    layout->setContentsMargins(12, 8, 12, 10);
    layout->setSpacing(8);
    if (m_outputScaleContainer) {
        layout->removeWidget(m_outputScaleContainer);
        m_outputScaleContainer->hide();
        m_outputScaleContainer->deleteLater();
        m_outputScaleContainer = nullptr;
    }
    m_outputSliders.clear();
    m_outputLabels.clear();
    m_outputResetButtons.clear();
    m_outputOverrides.clear();
    auto *container = new QWidget(m_ui.outputScaleGroupBox);
    auto *rows = new QVBoxLayout(container);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(8);
    m_outputScaleContainer = container;
    container->setEnabled(!m_outputRefreshWatcher);
    const QJsonObject values = editedOutputScaleOverrides();
    for (QScreen *screen : QGuiApplication::screens()) {
        const QString fallbackId = baclickfx::outputScaleId(
            screen->manufacturer(), screen->model(), screen->serialNumber(), screen->name());
        const QString id = m_outputIds.value(screen->name(), fallbackId);
        auto *rowWidget = new QWidget(container);
        auto *row = new QHBoxLayout(rowWidget);
        row->setContentsMargins(0, 0, 0, 0);
        const QSize native = m_outputNativeSizes.value(screen->name(), screen->size());
        const QString displayName = QStringLiteral("%1 (%2x%3)")
            .arg(screen->name())
            .arg(native.width())
            .arg(native.height());
        auto *name = new QLabel(displayName, rowWidget);
        name->setMinimumWidth(180);
        auto *slider = new QSlider(Qt::Horizontal, rowWidget);
        auto *value = new QLabel(rowWidget);
        auto *reset = new QToolButton(rowWidget);
        reset->setIcon(QIcon::fromTheme(QStringLiteral("edit-undo")));
        reset->setAccessibleName(i18n("Reset to 1.00"));
        slider->setRange(int(def::kGlobalScaleMin * kSliderScale), int(def::kGlobalScaleMax * kSliderScale));
        slider->setValue(int(std::lround(baclickfx::configuredOutputScale(values, id, fallbackId)
                                        * kSliderScale)));
        value->setMinimumWidth(40);
        reset->setAutoRaise(true);
        row->addWidget(name);
        row->addWidget(slider, 1);
        row->addWidget(value);
        row->addWidget(reset);
        rows->addWidget(rowWidget);
        m_outputSliders.insert(id, slider);
        m_outputLabels.insert(id, value);
        m_outputResetButtons.insert(id, reset);
        value->setText(QString::number(slider->value() / double(kSliderScale), 'f', 2));
        reset->setEnabled(slider->value() != int(def::kGlobalScaleDefault * kSliderScale));
        connect(slider, &QSlider::valueChanged, this, [this, id](int v) {
            m_outputOverrides.insert(id);
            m_outputLabels.value(id)->setText(QString::number(v / double(kSliderScale), 'f', 2));
            m_outputResetButtons.value(id)->setEnabled(
                v != int(def::kGlobalScaleDefault * kSliderScale));
            markAsChanged();
            sendPreview();
        });
        connect(reset, &QToolButton::clicked, this, [this, id]() {
            QSlider *output = m_outputSliders.value(id);
            if (!output) return;
            QSignalBlocker blocker(output);
            output->setValue(int(def::kGlobalScaleDefault * kSliderScale));
            m_outputOverrides.insert(id);
            m_outputLabels.value(id)->setText(QString::number(
                def::kGlobalScaleDefault, 'f', 2));
            m_outputResetButtons.value(id)->setEnabled(false);
            markAsChanged();
            sendPreview();
        });
    }
    layout->addWidget(container);
    m_ui.outputScaleGroupBox->setVisible(m_ui.showOutputScaleCheckBox->isChecked()
                                         && !m_outputSliders.isEmpty());
}

void BaClickFxEffectConfig::refreshOutputMetadata()
{
    m_outputRefreshPending = false;
    m_outputRefreshDebounce.stop();
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
        QStringLiteral("org.kde.kwin.Effects"), QStringLiteral("debug"));
    message << QStringLiteral("kwin4_effect_ba_click_fx") << QStringLiteral("outputs-json");
    if (m_outputRefreshWatcher) {
        m_outputRefreshWatcher->disconnect(this);
        m_outputRefreshWatcher->deleteLater();
    }
    // 防止 KWin 返回 UUID 前把用户修改写入优先级较低的备用键。
    if (m_outputScaleContainer) m_outputScaleContainer->setEnabled(false);
    auto *watcher = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(message, 2000), this);
    m_outputRefreshWatcher = watcher;
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this](QDBusPendingCallWatcher *call) {
        const QDBusPendingReply<QString> reply = *call;
        if (!reply.isError()) {
            const QJsonDocument document = QJsonDocument::fromJson(reply.value().toUtf8());
            if (document.isArray()) {
                m_outputIds.clear();
                m_outputNativeSizes.clear();
                for (const QJsonValue &value : document.array()) {
                    const QJsonObject output = value.toObject();
                    const QString name = output.value(QStringLiteral("name")).toString();
                    const QString id = output.value(QStringLiteral("uuid")).toString().isEmpty()
                        ? output.value(QStringLiteral("id")).toString()
                        : output.value(QStringLiteral("uuid")).toString();
                    if (name.isEmpty() || id.isEmpty()) continue;
                    m_outputIds.insert(name, id);
                    m_outputNativeSizes.insert(name, QSize(
                        output.value(QStringLiteral("pixelWidth")).toInt(),
                        output.value(QStringLiteral("pixelHeight")).toInt()));
                }
            }
        }
        m_outputRefreshWatcher = nullptr;
        call->deleteLater();
        rebuildOutputScaleEditors();
    });
}

void BaClickFxEffectConfig::load()
{
    KCModule::load();
    m_outputOverridesReset = false;

    const KConfigGroup conf = KSharedConfig::openConfig(QStringLiteral("kwinrc"))
                                  ->group(QLatin1String(def::kGroup));

    m_ui.timeScaleSlider->setValue(
        int(conf.readEntry(def::kTimeScale, def::kTimeScaleDefault) * kSliderScale));
    setFrameRateLimit(conf.readEntry(def::kFrameRateLimit, def::kFrameRateLimitDefault));
    const int batteryLimit = def::normalizedBatteryFrameRateLimit(
        conf.readEntry(def::kBatteryFrameRateLimit, def::kBatteryFrameRateLimitDefault));
    m_ui.batteryFrameRateLimitComboBox->setCurrentIndex(m_ui.batteryFrameRateLimitComboBox->findData(batteryLimit));
    m_ui.pauseAlwaysTrailOnBatteryCheckBox->setChecked(
        conf.readEntry(def::kPauseAlwaysTrailOnBattery, def::kPauseAlwaysTrailOnBatteryDefault));
    m_ui.protectDesktopCheckBox->setChecked(conf.readEntry(def::kProtectDesktop, def::kProtectDesktopDefault));
    m_ui.skipBackgroundCheckBox->setChecked(def::migratedSkipBackground(
        conf.readEntry(def::kSkipBackground, def::kSkipBackgroundDefault),
        conf.readEntry(def::kLegacyLinearBlending, false)));
    m_ui.globalScaleSlider->setValue(
        int(conf.readEntry(def::kGlobalScale, def::kGlobalScaleDefault) * kSliderScale));
    {
        QSignalBlocker blocker(m_ui.showOutputScaleCheckBox);
        m_ui.showOutputScaleCheckBox->setChecked(
            conf.readEntry(def::kOutputScaleEnabled, def::kOutputScaleEnabledDefault));
    }
    refreshOutputMetadata();
    rebuildOutputScaleEditors();

    m_ui.enableClickCheckBox->setChecked(
        conf.readEntry(def::kEnableClick, def::kEnableClickDefault));
    setTriggerButtons(conf.readEntry(def::kTriggerButtons, def::kTriggerButtonsDefault));
    m_ui.disableOnFullscreenCheckBox->setChecked(
        conf.readEntry(def::kDisableOnFullscreen, def::kDisableOnFullscreenDefault));
    m_ui.desktopOnlyCheckBox->setChecked(
        conf.readEntry(def::kDesktopOnly, def::kDesktopOnlyDefault));
    m_ui.excludeApplicationsCheckBox->setChecked(
        conf.readEntry(def::kExcludeApplications, def::kExcludeApplicationsDefault));
    m_excludedApplications = baclickfx::parseExcludedApplications(
        conf.readEntry(def::kExcludedApplications, QByteArray()));
    rebuildExcludedApplications();
    m_ui.excludedApplicationsGroupBox->setVisible(
        m_ui.excludeApplicationsCheckBox->isChecked());

    m_ui.enableTrailCheckBox->setChecked(
        conf.readEntry(def::kEnableTrail, def::kEnableTrailDefault));
    m_ui.alwaysTrailCheckBox->setChecked(
        conf.readEntry(def::kAlwaysTrail, def::kAlwaysTrailDefault));
    m_ui.enableDistanceEmitterCheckBox->setChecked(
        conf.readEntry(def::kEnableDistanceEmitter, def::kEnableDistanceEmitterDefault));
    setTrailAppearance(conf.readEntry(def::kTrailDurationScale, def::kTrailScaleInherit),
                       conf.readEntry(def::kTrailWidthScale, def::kTrailScaleInherit));
    m_ui.logLevelComboBox->setCurrentIndex(std::clamp(
        conf.readEntry(def::kLogLevel, int(def::kLogLevelDefault)),
        int(def::LogLevel::Off), int(def::LogLevel::Verbose)));
    m_ui.debugDamageCheckBox->setChecked(
        conf.readEntry(def::kDebugDamage, def::kDebugDamageDefault));
    updateGlobalScaleVisibility();

    // setValue() 在数值未变化时不会发出信号，因此加载后显式刷新标签。
    updateValueLabels();
    setNeedsSave(false);
}

double BaClickFxEffectConfig::selectedTrailDurationScale() const
{
    return m_ui.customTrailDurationCheckBox->isChecked()
        ? m_ui.trailDurationSlider->value() / double(kSliderScale) : def::kTrailScaleInherit;
}

double BaClickFxEffectConfig::selectedTrailWidthScale() const
{
    return m_ui.customTrailWidthCheckBox->isChecked()
        ? m_ui.trailWidthSlider->value() / double(kSliderScale) : def::kTrailScaleInherit;
}

void BaClickFxEffectConfig::setTrailAppearance(double durationScale, double widthScale)
{
    durationScale = def::normalizedTrailDurationScale(durationScale);
    widthScale = def::normalizedTrailWidthScale(widthScale);
    m_ui.trailDurationSlider->setValue(qRound((durationScale > 0.0 ? durationScale : 1.0) * kSliderScale));
    m_ui.trailWidthSlider->setValue(qRound((widthScale > 0.0 ? widthScale : 1.0) * kSliderScale));
    m_ui.customTrailDurationCheckBox->setChecked(durationScale > 0.0);
    m_ui.customTrailWidthCheckBox->setChecked(widthScale > 0.0);
    updateTrailOptions();
}

void BaClickFxEffectConfig::updateTrailOptions()
{
    const bool enabled = m_ui.enableTrailCheckBox->isChecked();
    m_ui.alwaysTrailCheckBox->setEnabled(enabled);
    m_ui.enableDistanceEmitterCheckBox->setEnabled(enabled);
    m_ui.customTrailDurationCheckBox->setEnabled(enabled);
    m_ui.customTrailWidthCheckBox->setEnabled(enabled);
    const bool customDuration = enabled && m_ui.customTrailDurationCheckBox->isChecked();
    const bool customWidth = enabled && m_ui.customTrailWidthCheckBox->isChecked();
    m_ui.trailDurationSlider->setEnabled(customDuration);
    m_ui.trailDurationValueLabel->setEnabled(customDuration);
    m_ui.trailWidthSlider->setEnabled(customWidth);
    m_ui.trailWidthValueLabel->setEnabled(customWidth);
}

QJsonObject BaClickFxEffectConfig::editedOutputScaleOverrides() const
{
    const KConfigGroup conf = KSharedConfig::openConfig(QStringLiteral("kwinrc"))
                                  ->group(QLatin1String(def::kGroup));
    QJsonObject overrides = m_outputOverridesReset
        ? QJsonObject()
        : QJsonDocument::fromJson(conf.readEntry(def::kOutputScaleOverrides, QByteArray())).object();
    for (auto it = m_outputSliders.cbegin(); it != m_outputSliders.cend(); ++it) {
        if (m_outputOverrides.contains(it.key())) {
            overrides.insert(it.key(), it.value()->value() / double(kSliderScale));
        }
    }
    return overrides;
}

void BaClickFxEffectConfig::save()
{
    KConfigGroup conf = KSharedConfig::openConfig(QStringLiteral("kwinrc"))
                            ->group(QLatin1String(def::kGroup));

    conf.writeEntry(def::kTimeScale, m_ui.timeScaleSlider->value() / double(kSliderScale));
    conf.writeEntry(def::kFrameRateLimit, selectedFrameRateLimit());
    conf.writeEntry(def::kBatteryFrameRateLimit, m_ui.batteryFrameRateLimitComboBox->currentData().toInt());
    conf.writeEntry(def::kPauseAlwaysTrailOnBattery, m_ui.pauseAlwaysTrailOnBatteryCheckBox->isChecked());
    conf.writeEntry(def::kProtectDesktop, m_ui.protectDesktopCheckBox->isChecked());
    conf.writeEntry(def::kSkipBackground, m_ui.skipBackgroundCheckBox->isChecked());
    conf.deleteEntry(def::kLegacyLinearBlending);
    conf.writeEntry(def::kGlobalScale, m_ui.globalScaleSlider->value() / double(kSliderScale));
    conf.writeEntry(def::kOutputScaleOverrides,
                    QJsonDocument(editedOutputScaleOverrides()).toJson(QJsonDocument::Compact));
    conf.writeEntry(def::kOutputScaleEnabled, m_ui.showOutputScaleCheckBox->isChecked());

    conf.writeEntry(def::kEnableClick, m_ui.enableClickCheckBox->isChecked());
    conf.writeEntry(def::kTriggerButtons, selectedTriggerButtons());
    conf.writeEntry(def::kDisableOnFullscreen, m_ui.disableOnFullscreenCheckBox->isChecked());
    conf.writeEntry(def::kDesktopOnly, m_ui.desktopOnlyCheckBox->isChecked());
    conf.writeEntry(def::kExcludeApplications,
                    m_ui.excludeApplicationsCheckBox->isChecked());
    conf.writeEntry(def::kExcludedApplications,
                    baclickfx::serializeExcludedApplications(m_excludedApplications));
    // 新格式直接占用稳定键名；旧实验键不迁移，保存时一并清理。
    conf.deleteEntry(def::kLegacyExcludedApplicationRules);
    conf.deleteEntry(def::kLegacyExcludedApplicationRulesV2);

    conf.writeEntry(def::kEnableTrail, m_ui.enableTrailCheckBox->isChecked());
    conf.writeEntry(def::kAlwaysTrail, m_ui.alwaysTrailCheckBox->isChecked());
    conf.writeEntry(def::kTrailDurationScale, selectedTrailDurationScale());
    conf.writeEntry(def::kTrailWidthScale, selectedTrailWidthScale());
    conf.writeEntry(def::kEnableDistanceEmitter,
                    m_ui.enableDistanceEmitterCheckBox->isChecked());
    conf.writeEntry(def::kLogLevel, m_ui.logLevelComboBox->currentIndex());
    conf.writeEntry(def::kDebugDamage, m_ui.debugDamageCheckBox->isChecked());

    conf.sync();
    m_outputOverrides.clear();
    m_outputOverridesReset = false;

    KCModule::save();

    // 使用进程内 D-Bus 通知 KWin 重新读取配置，避免依赖发行版特定的 qdbus 名称。
    // KWin 或特效未运行时异步调用可安全失败。
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"),
        QStringLiteral("/Effects"),
        QStringLiteral("org.kde.kwin.Effects"),
        QStringLiteral("reconfigureEffect"));
    message << QStringLiteral("kwin4_effect_ba_click_fx");
    QDBusConnection::sessionBus().asyncCall(message);
}

void BaClickFxEffectConfig::sendPreview()
{
    // 快速拖动滑条时合并请求，避免连续发送大量 DBus 消息。
    m_previewDebounce.start();
}

int BaClickFxEffectConfig::selectedTriggerButtons() const
{
    Qt::MouseButtons buttons;
    if (m_ui.leftButtonCheckBox->isChecked()) buttons |= Qt::LeftButton;
    if (m_ui.rightButtonCheckBox->isChecked()) buttons |= Qt::RightButton;
    if (m_ui.middleButtonCheckBox->isChecked()) buttons |= Qt::MiddleButton;
    return buttons.toInt();
}

void BaClickFxEffectConfig::setTriggerButtons(int buttons)
{
    const auto triggers = baclickfx::normalizedTriggerButtons(buttons);
    m_ui.leftButtonCheckBox->setChecked(triggers.testFlag(Qt::LeftButton));
    m_ui.rightButtonCheckBox->setChecked(triggers.testFlag(Qt::RightButton));
    m_ui.middleButtonCheckBox->setChecked(triggers.testFlag(Qt::MiddleButton));
}

int BaClickFxEffectConfig::selectedFrameRateLimit() const
{
    const int preset = m_ui.frameRateLimitComboBox->currentData().toInt();
    return preset == kCustomFrameRate ? m_ui.customFrameRateSpinBox->value() : preset;
}

void BaClickFxEffectConfig::setFrameRateLimit(int fps)
{
    fps = def::normalizedFrameRateLimit(fps);
    auto *combo = m_ui.frameRateLimitComboBox;
    const int preset = combo->findData(fps);
    if (preset < 0) {
        m_ui.customFrameRateSpinBox->setValue(fps);
    }
    combo->setCurrentIndex(preset >= 0 ? preset : combo->findData(kCustomFrameRate));
}

void BaClickFxEffectConfig::dispatchPreview()
{
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
        QStringLiteral("org.kde.kwin.Effects"), QStringLiteral("debug"));
    QJsonObject preview{{QStringLiteral("timeScale"),
                               m_ui.timeScaleSlider->value() / double(kSliderScale)},
                              {QStringLiteral("frameRateLimit"), selectedFrameRateLimit()},
                              {QStringLiteral("batteryFrameRateLimit"),
                               m_ui.batteryFrameRateLimitComboBox->currentData().toInt()},
                              {QStringLiteral("pauseAlwaysTrailOnBattery"),
                               m_ui.pauseAlwaysTrailOnBatteryCheckBox->isChecked()},
                              {QStringLiteral("protectDesktop"), m_ui.protectDesktopCheckBox->isChecked()},
                              {QStringLiteral("skipBackground"), m_ui.skipBackgroundCheckBox->isChecked()},
                              {QStringLiteral("globalScale"),
                               m_ui.globalScaleSlider->value() / double(kSliderScale)},
                              {QStringLiteral("desktopOnly"),
                               m_ui.desktopOnlyCheckBox->isChecked()},
                              {QStringLiteral("enableClick"),
                               m_ui.enableClickCheckBox->isChecked()},
                              {QStringLiteral("triggerButtons"), selectedTriggerButtons()},
                              {QStringLiteral("disableOnFullscreen"),
                               m_ui.disableOnFullscreenCheckBox->isChecked()},
                              {QStringLiteral("excludeApplications"),
                               m_ui.excludeApplicationsCheckBox->isChecked()},
                              {QStringLiteral("outputScaleEnabled"),
                               m_ui.showOutputScaleCheckBox->isChecked()}};
    preview.insert(QStringLiteral("excludedApplications"),
                   baclickfx::excludedApplicationsToJson(m_excludedApplications));
    preview.insert(QStringLiteral("outputScaleOverrides"), editedOutputScaleOverrides());
    preview.insert(QStringLiteral("enableTrail"), m_ui.enableTrailCheckBox->isChecked());
    preview.insert(QStringLiteral("alwaysTrail"), m_ui.alwaysTrailCheckBox->isChecked());
    preview.insert(QStringLiteral("trailDurationScale"), selectedTrailDurationScale());
    preview.insert(QStringLiteral("trailWidthScale"), selectedTrailWidthScale());
    preview.insert(QStringLiteral("enableDistanceEmitter"),
                   m_ui.enableDistanceEmitterCheckBox->isChecked());
    // 先构造完整 QString，再作为 DBus 参数发送，避免 Qt 模板重载解析歧义。
    const QString payload = QStringLiteral("preview:")
        + QString::fromUtf8(QJsonDocument(preview).toJson(QJsonDocument::Compact));
    // Effects.debug 的第一个参数必须是特效插件名称，第二个才是具体命令。
    message << QStringLiteral("kwin4_effect_ba_click_fx") << payload;
    QDBusConnection::sessionBus().asyncCall(message);
}

void BaClickFxEffectConfig::restorePersistedPreview()
{
    const KConfigGroup conf = KSharedConfig::openConfig(QStringLiteral("kwinrc"))
        ->group(QLatin1String(def::kGroup));
    QJsonObject preview{
        {QStringLiteral("timeScale"), conf.readEntry(def::kTimeScale, def::kTimeScaleDefault)},
        {QStringLiteral("frameRateLimit"), conf.readEntry(def::kFrameRateLimit, def::kFrameRateLimitDefault)},
        {QStringLiteral("batteryFrameRateLimit"),
         conf.readEntry(def::kBatteryFrameRateLimit, def::kBatteryFrameRateLimitDefault)},
        {QStringLiteral("pauseAlwaysTrailOnBattery"),
         conf.readEntry(def::kPauseAlwaysTrailOnBattery, def::kPauseAlwaysTrailOnBatteryDefault)},
        {QStringLiteral("protectDesktop"), conf.readEntry(def::kProtectDesktop, def::kProtectDesktopDefault)},
        {QStringLiteral("skipBackground"), def::migratedSkipBackground(
            conf.readEntry(def::kSkipBackground, def::kSkipBackgroundDefault),
            conf.readEntry(def::kLegacyLinearBlending, false))},
        {QStringLiteral("globalScale"), conf.readEntry(def::kGlobalScale, def::kGlobalScaleDefault)},
        {QStringLiteral("desktopOnly"),
         conf.readEntry(def::kDesktopOnly, def::kDesktopOnlyDefault)},
        {QStringLiteral("enableClick"),
         conf.readEntry(def::kEnableClick, def::kEnableClickDefault)},
        {QStringLiteral("triggerButtons"),
         conf.readEntry(def::kTriggerButtons, def::kTriggerButtonsDefault)},
        {QStringLiteral("disableOnFullscreen"),
         conf.readEntry(def::kDisableOnFullscreen, def::kDisableOnFullscreenDefault)},
        {QStringLiteral("excludeApplications"),
         conf.readEntry(def::kExcludeApplications, def::kExcludeApplicationsDefault)},
        {QStringLiteral("outputScaleEnabled"),
         conf.readEntry(def::kOutputScaleEnabled, def::kOutputScaleEnabledDefault)},
        {QStringLiteral("enableTrail"), conf.readEntry(def::kEnableTrail, def::kEnableTrailDefault)},
        {QStringLiteral("alwaysTrail"), conf.readEntry(def::kAlwaysTrail, def::kAlwaysTrailDefault)},
        {QStringLiteral("trailDurationScale"),
         conf.readEntry(def::kTrailDurationScale, def::kTrailScaleInherit)},
        {QStringLiteral("trailWidthScale"),
         conf.readEntry(def::kTrailWidthScale, def::kTrailScaleInherit)},
        {QStringLiteral("enableDistanceEmitter"),
                        conf.readEntry(def::kEnableDistanceEmitter,
                                       def::kEnableDistanceEmitterDefault)},
    };
    const QJsonDocument overrides = QJsonDocument::fromJson(
        conf.readEntry(def::kOutputScaleOverrides, QByteArray()));
    preview.insert(QStringLiteral("outputScaleOverrides"),
                   overrides.isObject() ? overrides.object() : QJsonObject());
    preview.insert(QStringLiteral("excludedApplications"),
                   baclickfx::excludedApplicationsToJson(
                       baclickfx::parseExcludedApplications(
                           conf.readEntry(def::kExcludedApplications, QByteArray()))));
    const QString payload = QStringLiteral("preview:")
        + QString::fromUtf8(QJsonDocument(preview).toJson(QJsonDocument::Compact));
    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
        QStringLiteral("org.kde.kwin.Effects"), QStringLiteral("debug"));
    message << QStringLiteral("kwin4_effect_ba_click_fx") << payload;
    QDBusConnection::sessionBus().asyncCall(message);
}

void BaClickFxEffectConfig::updateGlobalScaleVisibility()
{
    // 启用显示器单独缩放后，整体缩放不再参与计算，隐藏避免用户误调。
    const bool visible = !m_ui.showOutputScaleCheckBox->isChecked();
    m_ui.globalScaleLabel->setVisible(visible);
    m_ui.globalScaleSlider->setVisible(visible);
    m_ui.globalScaleValueLabel->setVisible(visible);
}

void BaClickFxEffectConfig::defaults()
{
    m_ui.timeScaleSlider->setValue(int(def::kTimeScaleDefault * kSliderScale));
    setFrameRateLimit(def::kFrameRateLimitDefault);
    m_ui.batteryFrameRateLimitComboBox->setCurrentIndex(
        m_ui.batteryFrameRateLimitComboBox->findData(def::kBatteryFrameRateLimitDefault));
    m_ui.pauseAlwaysTrailOnBatteryCheckBox->setChecked(def::kPauseAlwaysTrailOnBatteryDefault);
    m_ui.protectDesktopCheckBox->setChecked(def::kProtectDesktopDefault);
    m_ui.skipBackgroundCheckBox->setChecked(def::kSkipBackgroundDefault);
    m_ui.globalScaleSlider->setValue(int(def::kGlobalScaleDefault * kSliderScale));
    m_ui.showOutputScaleCheckBox->setChecked(def::kOutputScaleEnabledDefault);
    updateGlobalScaleVisibility();
    m_outputOverrides.clear();
    // 标记为待保存清空，避免显示器元数据尚未刷新时旧覆盖值被保留下来。
    m_outputOverridesReset = true;
    for (auto it = m_outputSliders.cbegin(); it != m_outputSliders.cend(); ++it) {
        QSignalBlocker blocker(it.value());
        it.value()->setValue(int(def::kGlobalScaleDefault * kSliderScale));
        if (QLabel *label = m_outputLabels.value(it.key())) {
            label->setText(QStringLiteral("1.00"));
        }
        if (QToolButton *reset = m_outputResetButtons.value(it.key())) {
            reset->setEnabled(false);
        }
    }
    // Defaults must not destroy and recreate child widgets while KCModule is
    // processing its reset action. The persisted overrides are cleared on save.

    m_ui.enableClickCheckBox->setChecked(def::kEnableClickDefault);
    setTriggerButtons(def::kTriggerButtonsDefault);
    m_ui.disableOnFullscreenCheckBox->setChecked(def::kDisableOnFullscreenDefault);
    m_ui.desktopOnlyCheckBox->setChecked(def::kDesktopOnlyDefault);
    m_ui.excludeApplicationsCheckBox->setChecked(def::kExcludeApplicationsDefault);
    m_excludedApplications.clear();
    rebuildExcludedApplications();

    m_ui.enableTrailCheckBox->setChecked(def::kEnableTrailDefault);
    m_ui.alwaysTrailCheckBox->setChecked(def::kAlwaysTrailDefault);
    m_ui.enableDistanceEmitterCheckBox->setChecked(def::kEnableDistanceEmitterDefault);
    setTrailAppearance(def::kTrailScaleInherit, def::kTrailScaleInherit);
    m_ui.logLevelComboBox->setCurrentIndex(int(def::kLogLevelDefault));
    m_ui.debugDamageCheckBox->setChecked(def::kDebugDamageDefault);

    updateValueLabels();
    markAsChanged();

    KCModule::defaults();
}

void BaClickFxEffectConfig::updateValueLabels()
{
    m_ui.timeScaleValueLabel->setText(
        QString::number(m_ui.timeScaleSlider->value() / double(kSliderScale), 'f', 2));
    m_ui.globalScaleValueLabel->setText(
        QString::number(m_ui.globalScaleSlider->value() / double(kSliderScale), 'f', 2));
    m_ui.trailDurationValueLabel->setText(sliderScaleText(m_ui.trailDurationSlider->value()));
    m_ui.trailWidthValueLabel->setText(sliderScaleText(m_ui.trailWidthSlider->value()));
}

#include "baclickfxconfig.moc"
