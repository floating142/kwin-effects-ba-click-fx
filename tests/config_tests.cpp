// SPDX-License-Identifier: GPL-3.0-or-later
#include <KCModule>
#include <KConfigGroup>
#include <KPluginFactory>
#include <KPluginMetaData>
#include <KSharedConfig>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QFile>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QScreen>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>

class EffectsStub final : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.kwin.Effects")
public:
    QJsonObject lastPreview;
    bool delayOutputReply = false;
    int outputRequests = 0;
    QDBusMessage outputRequest;

    void replyWithOutputs(const QJsonArray &outputs)
    {
        const auto payload = QString::fromUtf8(QJsonDocument(outputs).toJson(QJsonDocument::Compact));
        QDBusConnection(QStringLiteral("ba-click-fx-test-service")).send(outputRequest.createReply(payload));
        outputRequest = {};
        delayOutputReply = false;
    }

public Q_SLOTS:
    QString debug(const QString &, const QString &parameter)
    {
        if (parameter.startsWith(QLatin1String("preview:"))) {
            lastPreview = QJsonDocument::fromJson(parameter.mid(8).toUtf8()).object();
        }
        if (parameter == QLatin1String("outputs-json")) {
            ++outputRequests;
            if (delayOutputReply) {
                setDelayedReply(true);
                outputRequest = message();
            }
            return QStringLiteral("[]");
        }
        return {};
    }
    void reconfigureEffect(const QString &) {}
};

class ConfigTests final : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void installedTranslations();
    void triggerButtonsSavePreviewCancelAndDefaults();
    void frameRatePresetsAndCustomPersist();
    void batterySettingsPreviewAndPersist();
    void trailAppearanceSavesPreviewsAndRestores();
    void newDisplayKeepsDefaultScaleWhenSavingOtherSettings();
    void delayedOutputMetadataUsesUuidWhenEditingScale();
    void screenRefreshWaitsForPendingEdits();

private:
    EffectsStub m_effects;
};

void ConfigTests::initTestCase()
{
    // 在加载模块前取得服务名；若误连宿主会话，此处失败，绝不发送预览。
    // 使用独立连接，让测试桩能延后回复异步请求。
    auto service = QDBusConnection::connectToBus(
        QDBusConnection::SessionBus, QStringLiteral("ba-click-fx-test-service"));
    QVERIFY(service.registerService(QStringLiteral("org.kde.KWin")));
    QVERIFY(service.registerObject(
        QStringLiteral("/Effects"), &m_effects, QDBusConnection::ExportAllSlots));
}

void ConfigTests::installedTranslations()
{
    const QString pluginPath = qEnvironmentVariable("BA_CLICK_FX_TEST_INSTALLED_KCM");
    if (pluginPath.isEmpty()) {
        QSKIP("Requires a staged installation with its own translation catalog");
    }
    const KPluginMetaData metadata(pluginPath);
    auto module = std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    QVERIFY(module);
    const auto *protection = module->widget()->findChild<QCheckBox *>(QStringLiteral("protectDesktopCheckBox"));
    QVERIFY(protection);
    const bool traditional = qEnvironmentVariable("LANGUAGE") == QStringLiteral("zh_TW");
    QCOMPARE(protection->text(), (traditional ? QStringLiteral("優先維持桌面流暢") : QStringLiteral("优先保证桌面流畅")));
    QVERIFY(protection->toolTip().startsWith(traditional ? QStringLiteral("算繪餘裕不足時") : QStringLiteral("渲染余量不足时")));
    const auto *duration = module->widget()->findChild<QCheckBox *>(QStringLiteral("customTrailDurationCheckBox"));
    const auto *width = module->widget()->findChild<QCheckBox *>(QStringLiteral("customTrailWidthCheckBox"));
    QVERIFY(duration && width);
    QCOMPARE(duration->text(), traditional ? QStringLiteral("自訂拖尾持續時間") : QStringLiteral("自定义拖尾持续时间"));
    QCOMPARE(width->text(), traditional ? QStringLiteral("自訂拖尾寬度") : QStringLiteral("自定义拖尾宽度"));
    const auto *battery = module->widget()->findChild<QGroupBox *>(QStringLiteral("batteryGroupBox"));
    const auto *pause = module->widget()->findChild<QCheckBox *>(QStringLiteral("pauseAlwaysTrailOnBatteryCheckBox"));
    QVERIFY(battery && pause);
    QCOMPARE(battery->title(), traditional ? QStringLiteral("電池供電") : QStringLiteral("电池供电"));
    QCOMPARE(pause->text(), traditional ? QStringLiteral("暫停「始終顯示拖尾」") : QStringLiteral("暂停「始终显示拖尾」"));
}

void ConfigTests::batterySettingsPreviewAndPersist()
{
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    const auto createModule = [&] {
        return std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    };
    auto module = createModule();
    QVERIFY(module);
    module->load();
    auto *limit = module->widget()->findChild<QComboBox *>(QStringLiteral("batteryFrameRateLimitComboBox"));
    auto *pause = module->widget()->findChild<QCheckBox *>(QStringLiteral("pauseAlwaysTrailOnBatteryCheckBox"));
    QVERIFY(limit && pause);
    QCOMPARE(limit->currentData(), QVariant(0));
    QVERIFY(!pause->isChecked());

    const QString limitKey = QStringLiteral("batteryFrameRateLimit");
    const QString pauseKey = QStringLiteral("pauseAlwaysTrailOnBattery");
    limit->setCurrentIndex(limit->findData(60));
    QTRY_COMPARE(m_effects.lastPreview.value(limitKey).toInt(-1), 60);
    QVERIFY(!m_effects.lastPreview.value(pauseKey).toBool(true));
    pause->setChecked(true);
    limit->setCurrentIndex(limit->findData(30));
    QTRY_COMPARE(m_effects.lastPreview.value(limitKey).toInt(-1), 30);
    QVERIFY(m_effects.lastPreview.value(pauseKey).toBool());
    module->save();
    module.reset();

    module = createModule();
    QVERIFY(module);
    module->load();
    limit = module->widget()->findChild<QComboBox *>(QStringLiteral("batteryFrameRateLimitComboBox"));
    pause = module->widget()->findChild<QCheckBox *>(QStringLiteral("pauseAlwaysTrailOnBatteryCheckBox"));
    QVERIFY(limit && pause);
    QCOMPARE(limit->currentData(), QVariant(30));
    QVERIFY(pause->isChecked());
    module->defaults();
    QCOMPARE(limit->currentData(), QVariant(0));
    QVERIFY(!pause->isChecked());
    QTRY_COMPARE(m_effects.lastPreview.value(limitKey).toInt(-1), 0);
    QVERIFY(!m_effects.lastPreview.value(pauseKey).toBool(true));
    module.reset();
    QTRY_COMPARE(m_effects.lastPreview.value(limitKey).toInt(-1), 30);
    QVERIFY(m_effects.lastPreview.value(pauseKey).toBool());
}

void ConfigTests::trailAppearanceSavesPreviewsAndRestores()
{
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    KConfigGroup group(KSharedConfig::openConfig(QStringLiteral("kwinrc")),
                       QStringLiteral("Effect-ba-click-fx"));
    group.writeEntry("TrailDurationMs", 850);
    group.writeEntry("TrailWidthPercent", 160);
    group.sync();
    const auto createModule = [&] {
        return std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    };
    auto module = createModule();
    QVERIFY(module);
    module->load();
    auto *trail = module->widget()->findChild<QCheckBox *>(QStringLiteral("enableTrailCheckBox"));
    auto *customDuration = module->widget()->findChild<QCheckBox *>(QStringLiteral("customTrailDurationCheckBox"));
    auto *customWidth = module->widget()->findChild<QCheckBox *>(QStringLiteral("customTrailWidthCheckBox"));
    auto *duration = module->widget()->findChild<QSlider *>(QStringLiteral("trailDurationSlider"));
    auto *width = module->widget()->findChild<QSlider *>(QStringLiteral("trailWidthSlider"));
    const auto *durationValue = module->widget()->findChild<QLabel *>(QStringLiteral("trailDurationValueLabel"));
    const auto *widthValue = module->widget()->findChild<QLabel *>(QStringLiteral("trailWidthValueLabel"));
    QVERIFY(trail && customDuration && customWidth && duration && width && durationValue && widthValue);
    QVERIFY(!customDuration->isChecked() && !customWidth->isChecked());
    QVERIFY(!duration->isEnabled() && !width->isEnabled());
    QCOMPARE(durationValue->text(), QStringLiteral("1.00"));
    QCOMPARE(widthValue->text(), QStringLiteral("1.00"));
    QCOMPARE(duration->minimum(), 20);
    QCOMPARE(width->maximum(), 500);

    customDuration->setChecked(true);
    QVERIFY(duration->isEnabled() && !width->isEnabled());
    QTest::keyClick(duration, Qt::Key_End);
    QCOMPARE(duration->value(), 500);
    QCOMPARE(durationValue->text(), QStringLiteral("5.00"));
    duration->setValue(283);
    QCOMPARE(durationValue->text(), QStringLiteral("2.83"));
    const QString durationKey = QStringLiteral("trailDurationScale");
    const QString widthKey = QStringLiteral("trailWidthScale");
    QTRY_COMPARE(m_effects.lastPreview.value(durationKey).toDouble(-1.0), 2.83);
    QCOMPARE(m_effects.lastPreview.value(widthKey).toDouble(-1.0), 0.0);

    customWidth->setChecked(true);
    QTest::keyClick(width, Qt::Key_Home);
    QCOMPARE(width->value(), 5);
    QCOMPARE(widthValue->text(), QStringLiteral("0.05"));
    QTest::keyClick(width, Qt::Key_Right);
    QCOMPARE(widthValue->text(), QStringLiteral("0.06"));
    width->setValue(421);
    QCOMPARE(widthValue->text(), QStringLiteral("4.21"));
    QTRY_COMPARE(m_effects.lastPreview.value(widthKey).toDouble(-1.0), 4.21);
    trail->setChecked(false);
    QVERIFY(!customDuration->isEnabled() && !customWidth->isEnabled());
    QVERIFY(!duration->isEnabled() && !width->isEnabled());
    trail->setChecked(true);
    QVERIFY(duration->isEnabled() && width->isEnabled());
    module->save();
    QCOMPARE(group.readEntry("TrailDurationScale", 0.0), 2.83);
    QCOMPARE(group.readEntry("TrailWidthScale", 0.0), 4.21);

    module.reset();
    module = createModule();
    QVERIFY(module);
    module->load();
    duration = module->widget()->findChild<QSlider *>(QStringLiteral("trailDurationSlider"));
    width = module->widget()->findChild<QSlider *>(QStringLiteral("trailWidthSlider"));
    QVERIFY(duration && width);
    QVERIFY(duration->isEnabled() && width->isEnabled());
    QCOMPARE(duration->value(), 283);
    QCOMPARE(width->value(), 421);
    module->defaults();
    QVERIFY(!duration->isEnabled() && !width->isEnabled());
    QTRY_COMPARE(m_effects.lastPreview.value(durationKey).toDouble(-1.0), 0.0);
    QCOMPARE(m_effects.lastPreview.value(widthKey).toDouble(-1.0), 0.0);
    module.reset();
    QTRY_COMPARE(m_effects.lastPreview.value(durationKey).toDouble(-1.0), 2.83);
    QCOMPARE(m_effects.lastPreview.value(widthKey).toDouble(-1.0), 4.21);
}

void ConfigTests::frameRatePresetsAndCustomPersist()
{
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    KConfigGroup group(KSharedConfig::openConfig(QStringLiteral("kwinrc")),
                             QStringLiteral("Effect-ba-click-fx"));
    group.deleteEntry("ProtectDesktop");
    group.sync();
    const auto createModule = [&] {
        return std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    };
    auto module = createModule();
    QVERIFY(module);
    module->load();
    auto *preset = module->widget()->findChild<QComboBox *>(QStringLiteral("frameRateLimitComboBox"));
    auto *custom = module->widget()->findChild<QSpinBox *>(QStringLiteral("customFrameRateSpinBox"));
    auto *background = module->widget()->findChild<QCheckBox *>(QStringLiteral("skipBackgroundCheckBox"));
    auto *protection = module->widget()->findChild<QCheckBox *>(QStringLiteral("protectDesktopCheckBox"));
    QVERIFY(preset && custom && background && protection);
    QVERIFY(!protection->isChecked());
    QVERIFY(!background->isChecked());
    QVERIFY(background->isEnabled());
    QVERIFY(!module->widget()->findChild<QCheckBox *>(QStringLiteral("linearBlendingCheckBox")));
    QCOMPARE(preset->currentData().toInt(), 0);
    QVERIFY(custom->isHidden());
    for (int fps : {30, 60, 120}) {
        QVERIFY(preset->findData(fps) >= 0);
        preset->setCurrentIndex(preset->findData(fps));
        QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("frameRateLimit")).toInt(-1), fps);
    }
    preset->setCurrentIndex(preset->findData(-1));
    QVERIFY(!custom->isHidden());
    custom->setValue(90);
    background->setChecked(true);
    protection->setChecked(true);
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("frameRateLimit")).toInt(-1), 90);
    QTRY_VERIFY(m_effects.lastPreview.value(QStringLiteral("skipBackground")).toBool());
    QTRY_VERIFY(m_effects.lastPreview.value(QStringLiteral("protectDesktop")).toBool());
    module->save();
    QCOMPARE(group.readEntry("FrameRateLimit", -1), 90);
    QVERIFY(group.readEntry("SkipBackground", false));
    QVERIFY(group.readEntry("ProtectDesktop", false));
    module.reset();

    module = createModule();
    QVERIFY(module);
    module->load();
    preset = module->widget()->findChild<QComboBox *>(QStringLiteral("frameRateLimitComboBox"));
    custom = module->widget()->findChild<QSpinBox *>(QStringLiteral("customFrameRateSpinBox"));
    background = module->widget()->findChild<QCheckBox *>(QStringLiteral("skipBackgroundCheckBox"));
    protection = module->widget()->findChild<QCheckBox *>(QStringLiteral("protectDesktopCheckBox"));
    QVERIFY(background && background->isChecked());
    QVERIFY(protection && protection->isChecked());
    QCOMPARE(preset->currentData().toInt(), -1);
    QCOMPARE(custom->value(), 90);
    module->defaults();
    QCOMPARE(preset->currentData().toInt(), 0);
    QVERIFY(!background->isChecked());
    QVERIFY(background->isEnabled());
    QVERIFY(!protection->isChecked());
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("frameRateLimit")).toInt(-1), 0);
    QTRY_VERIFY(!m_effects.lastPreview.value(QStringLiteral("skipBackground")).toBool());
    QTRY_VERIFY(!m_effects.lastPreview.value(QStringLiteral("protectDesktop")).toBool(true));
    module.reset();
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("frameRateLimit")).toInt(-1), 90);
    QTRY_VERIFY(m_effects.lastPreview.value(QStringLiteral("skipBackground")).toBool());
    QTRY_VERIFY(m_effects.lastPreview.value(QStringLiteral("protectDesktop")).toBool());

    // Older configs could save both options. Keep the previously active mode
    // and retire the obsolete entry when the new settings are applied.
    group.writeEntry("LinearBlending", true);
    group.sync();
    module = createModule();
    QVERIFY(module);
    module->load();
    background = module->widget()->findChild<QCheckBox *>(QStringLiteral("skipBackgroundCheckBox"));
    QVERIFY(background && background->isEnabled() && !background->isChecked());
    background->setChecked(true);
    module->save();
    QVERIFY(group.readEntry("SkipBackground", false));
    QVERIFY(!group.hasKey("LinearBlending"));
}

void ConfigTests::triggerButtonsSavePreviewCancelAndDefaults()
{
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    const auto createModule = [&]() {
        return std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    };
    const auto buttons = [](KCModule *module) {
        int mask = 0;
        const auto *root = module->widget();
        if (root->findChild<QCheckBox *>(QStringLiteral("leftButtonCheckBox"))->isChecked()) mask |= 1;
        if (root->findChild<QCheckBox *>(QStringLiteral("rightButtonCheckBox"))->isChecked()) mask |= 2;
        if (root->findChild<QCheckBox *>(QStringLiteral("middleButtonCheckBox"))->isChecked()) mask |= 4;
        return mask;
    };
    auto module = createModule();
    QVERIFY(module);
    module->load();
    for (const auto *name : {"leftButtonCheckBox", "rightButtonCheckBox", "middleButtonCheckBox"}) {
        QVERIFY(module->widget()->findChild<QCheckBox *>(QLatin1String(name)));
    }
    QCOMPARE(buttons(module.get()), 1); // 没有新配置的用户仍仅由左键触发。
    auto *left = module->widget()->findChild<QCheckBox *>(QStringLiteral("leftButtonCheckBox"));
    auto *right = module->widget()->findChild<QCheckBox *>(QStringLiteral("rightButtonCheckBox"));
    auto *middle = module->widget()->findChild<QCheckBox *>(QStringLiteral("middleButtonCheckBox"));
    left->setChecked(false);
    right->setChecked(true);
    middle->setChecked(true);
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("triggerButtons")).toInt(-1), 6);
    module->save();
    const auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    const KConfigGroup group(config, QStringLiteral("Effect-ba-click-fx"));
    QCOMPARE(group.readEntry("TriggerButtons", -1), 6);
    module.reset();

    module = createModule();
    QVERIFY(module);
    module->load();
    QCOMPARE(buttons(module.get()), 6);
    module->defaults();
    QCOMPARE(buttons(module.get()), 1);
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("triggerButtons")).toInt(-1), 1);
    QCOMPARE(group.readEntry("TriggerButtons", -1), 6); // 未应用默认值不得覆盖持久配置。
    module.reset(); // 取消默认值预览，应将已保存的右键 + 中键发回 KWin。
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("triggerButtons")).toInt(-1), 6);

    module = createModule();
    QVERIFY(module);
    module->load();
    QCOMPARE(buttons(module.get()), 6);
    for (const auto *name : {"leftButtonCheckBox", "rightButtonCheckBox", "middleButtonCheckBox"}) {
        module->widget()->findChild<QCheckBox *>(QLatin1String(name))->setChecked(false);
    }
    auto *alwaysTrail = module->widget()->findChild<QCheckBox *>(QStringLiteral("alwaysTrailCheckBox"));
    QVERIFY(alwaysTrail);
    QVERIFY(alwaysTrail->isEnabled());
    alwaysTrail->setChecked(true);
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("triggerButtons")).toInt(-1), 0);
    QTRY_VERIFY(m_effects.lastPreview.value(QStringLiteral("alwaysTrail")).toBool());
    module->save();
    module->load();
    QCOMPARE(buttons(module.get()), 0);
    QVERIFY(alwaysTrail->isChecked());
}

void ConfigTests::newDisplayKeepsDefaultScaleWhenSavingOtherSettings()
{
    const auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup group(config, QStringLiteral("Effect-ba-click-fx"));
    group.writeEntry("GlobalScale", 1.5);
    group.writeEntry("OutputScaleEnabled", true);
    const QJsonObject savedOverrides{{QStringLiteral("disconnected-display"), 1.234}};
    group.writeEntry("OutputScaleOverrides", QJsonDocument(savedOverrides).toJson(QJsonDocument::Compact));
    group.sync();

    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    auto module = std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    QVERIFY(module);
    module->load();
    auto *editor = module->widget()->findChild<QGroupBox *>(QStringLiteral("outputScaleGroupBox"));
    QVERIFY(editor);
    auto *slider = editor->findChild<QSlider *>();
    QVERIFY(slider);
    QCOMPARE(slider->value(), 100);

    auto *click = module->widget()->findChild<QCheckBox *>(QStringLiteral("enableClickCheckBox"));
    QVERIFY(click);
    click->toggle();
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("outputScaleOverrides")).toObject(), savedOverrides);
    module->save();
    QCOMPARE(QJsonDocument::fromJson(group.readEntry("OutputScaleOverrides", QByteArray())).object(),
             savedOverrides);
}

void ConfigTests::delayedOutputMetadataUsesUuidWhenEditingScale()
{
    const auto config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    KConfigGroup group(config, QStringLiteral("Effect-ba-click-fx"));
    const QString uuid = QStringLiteral("display-uuid");
    QCOMPARE(QGuiApplication::primaryScreen()->name(), QStringLiteral("Test-1"));
    const QJsonObject savedOverrides{{uuid, 1.4}, {QStringLiteral("disconnected-display"), 1.234}};
    group.writeEntry("OutputScaleEnabled", true);
    group.writeEntry("OutputScaleOverrides", QJsonDocument(savedOverrides).toJson(QJsonDocument::Compact));
    group.sync();

    m_effects.delayOutputReply = true;
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    auto module = std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    QVERIFY(module);
    module->load();
    auto *editor = module->widget()->findChild<QGroupBox *>(QStringLiteral("outputScaleGroupBox"));
    QVERIFY(editor);
    const auto slider = [editor]() { return editor->findChild<QSlider *>(); };
    QVERIFY(slider());
    QVERIFY(!slider()->isEnabled());

    // 即使其他选项已经编辑，收到 UUID 后也应加载正确的逐屏值。
    module->widget()->findChild<QCheckBox *>(QStringLiteral("enableClickCheckBox"))->toggle();
    QTRY_COMPARE(m_effects.outputRequest.type(), QDBusMessage::MethodCallMessage);
    m_effects.replyWithOutputs({QJsonObject{{QStringLiteral("name"), QGuiApplication::primaryScreen()->name()},
                                           {QStringLiteral("uuid"), uuid},
                                           {QStringLiteral("pixelWidth"), 128},
                                           {QStringLiteral("pixelHeight"), 96}}});
    QTRY_VERIFY(slider() && slider()->isEnabled());
    QCOMPARE(slider()->value(), 140);
    slider()->setValue(165);
    QJsonObject expected = savedOverrides;
    expected.insert(uuid, 1.65);
    QTRY_COMPARE(m_effects.lastPreview.value(QStringLiteral("outputScaleOverrides")).toObject(), expected);
    module->save();
    QCOMPARE(QJsonDocument::fromJson(group.readEntry("OutputScaleOverrides", QByteArray())).object(), expected);
}

void ConfigTests::screenRefreshWaitsForPendingEdits()
{
    const int beforeLoad = m_effects.outputRequests;
    const KPluginMetaData metadata(QStringLiteral(BA_CLICK_FX_CONFIG_PLUGIN_PATH));
    auto module = std::unique_ptr<KCModule>(KPluginFactory::instantiatePlugin<KCModule>(metadata).plugin);
    QVERIFY(module);
    module->load();
    auto *editor = module->widget()->findChild<QGroupBox *>(QStringLiteral("outputScaleGroupBox"));
    QVERIFY(editor);
    const auto slider = [editor]() { return editor->findChild<QSlider *>(); };
    QTRY_COMPARE(m_effects.outputRequests, beforeLoad + 1);
    QTRY_VERIFY(slider() && slider()->isEnabled());
    slider()->setValue(125);
    QVERIFY(module->needsSave());

    Q_EMIT qApp->screenAdded(QGuiApplication::primaryScreen());
    Q_EMIT qApp->screenRemoved(QGuiApplication::primaryScreen());
    QTest::qWait(150);
    QCOMPARE(m_effects.outputRequests, beforeLoad + 1);
    QCOMPARE(slider()->value(), 125);

    module->save();
    QTRY_COMPARE(m_effects.outputRequests, beforeLoad + 2);
    QTRY_VERIFY(slider() && slider()->isEnabled());
    QCOMPARE(slider()->value(), 125);
}

int main(int argc, char **argv)
{
    QTemporaryDir config;
    if (!config.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    const auto displayConfig = config.filePath(QStringLiteral("offscreen.json"));
    QFile displays(displayConfig);
    if (!displays.open(QIODevice::WriteOnly)
        || displays.write(R"({"screens":[{"name":"Test-1","width":1024,"height":768}]})") < 0) {
        return 1;
    }
    displays.close();
    const QByteArray platform = "offscreen:configfile=" + displayConfig.toUtf8();
    qputenv("QT_QPA_PLATFORM", platform);
    QApplication app(argc, argv);
    ConfigTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "config_tests.moc"
