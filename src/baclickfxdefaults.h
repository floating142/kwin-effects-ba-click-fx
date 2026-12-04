// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file
 * @brief 定义特效本体与 KCM 共用的配置键、默认值和取值范围。
 *
 * 这里只定义平台相关偏好和功能开关。颜色、拖尾宽度、距离发射间距及辉光参数均由
 * Unity 数据确定，并在子系统参数中完成换算，不作为用户配置项。
 */

#pragma once

#include <algorithm>

namespace baclickfx::defaults
{

/** @name 配置组与配置键
 * @{
 */

/// KWin 配置文件中的特效配置组。
inline constexpr const char *kGroup = "Effect-ba-click-fx";

/// 运行时日志级别的配置键。
inline constexpr const char *kLogLevel = "LogLevel";

/// 重绘区域可视化开关的配置键。
inline constexpr const char *kDebugDamage = "DebugDamage";

/// 动画时间倍率的配置键。
inline constexpr const char *kTimeScale = "TimeScale";
inline constexpr const char *kFrameRateLimit = "FrameRateLimit";
inline constexpr const char *kBatteryFrameRateLimit = "BatteryFrameRateLimit";
inline constexpr const char *kPauseAlwaysTrailOnBattery = "PauseAlwaysTrailOnBattery";
inline constexpr const char *kProtectDesktop = "ProtectDesktop";
inline constexpr const char *kSkipBackground = "SkipBackground";
inline constexpr const char *kLegacyLinearBlending = "LinearBlending";

/// 特效整体缩放倍率的配置键。
inline constexpr const char *kGlobalScale = "GlobalScale";
inline constexpr const char *kOutputScaleOverrides = "OutputScaleOverrides";
inline constexpr const char *kOutputScaleEnabled = "OutputScaleEnabled";

/// 拖尾开关的配置键。
inline constexpr const char *kEnableTrail = "EnableTrail";

/// 无需按住鼠标即可产生拖尾的配置键。
inline constexpr const char *kAlwaysTrail = "AlwaysTrail";
inline constexpr const char *kTrailDurationScale = "TrailDurationScale";
inline constexpr const char *kTrailWidthScale = "TrailWidthScale";

/// 距离发射器开关的配置键。
inline constexpr const char *kEnableDistanceEmitter = "EnableDistanceEmitter";

/// 仅施加点击迸发（Ring/Ring3/MeshTri）的配置键。
inline constexpr const char *kEnableClick = "EnableClick";

/// 点击与按住拖尾共用的触发按键位掩码。
inline constexpr const char *kTriggerButtons = "TriggerButtons";

/// 指针下窗口全屏时禁用点击与拖尾的配置键。
inline constexpr const char *kDisableOnFullscreen = "DisableOnFullscreen";

/// 仅在桌面（壁纸层）上触发特效的配置键。
inline constexpr const char *kDesktopOnly = "DesktopOnly";

/// 应用排除规则的开关与 JSON 列表。
inline constexpr const char *kExcludeApplications = "ExcludeApplications";
inline constexpr const char *kExcludedApplications = "ExcludedApplications";
inline constexpr const char *kLegacyExcludedApplicationRules = "ExcludedApplicationRules";
inline constexpr const char *kLegacyExcludedApplicationRulesV2 = "ExcludedApplicationRulesV2";

/** @} */

/**
 * @name 默认值与取值范围
 *
 * 特效侧限制与配置页控件共用这些范围，确保界面可选值与运行时有效值一致。
 * @{
 */

enum class LogLevel : int {
    Off = 0,
    Error,
    Instance,
    Frame,
    Verbose,
};

inline constexpr LogLevel kLogLevelDefault = LogLevel::Off;

/// 默认关闭重绘区域可视化。
inline constexpr bool kDebugDamageDefault = false;

inline constexpr int kFrameRateLimitDefault = 0;
inline constexpr int kBatteryFrameRateLimitDefault = 0;
inline constexpr bool kPauseAlwaysTrailOnBatteryDefault = false;
inline constexpr bool kProtectDesktopDefault = false;
inline constexpr bool kSkipBackgroundDefault = false;

// When both options were saved, linear blending took precedence.
constexpr bool migratedSkipBackground(bool skipBackground, bool legacyLinearBlending)
{
    return skipBackground && !legacyLinearBlending;
}
inline constexpr int kFrameRateLimitMin = 15;
inline constexpr int kFrameRateLimitMax = 360;

constexpr int normalizedFrameRateLimit(int fps)
{
    if (fps <= 0) {
        return kFrameRateLimitDefault;
    }
    return fps < kFrameRateLimitMin ? kFrameRateLimitMin
        : fps > kFrameRateLimitMax ? kFrameRateLimitMax
        : fps;
}

constexpr int normalizedBatteryFrameRateLimit(int fps)
{
    return fps == 30 || fps == 60 ? fps : kBatteryFrameRateLimitDefault;
}

/// 默认动画时间倍率。
inline constexpr double kTimeScaleDefault = 1.0;

/// 动画时间倍率下限。
inline constexpr double kTimeScaleMin = 0.2;

/// 动画时间倍率上限。
inline constexpr double kTimeScaleMax = 5.0;

/// 默认特效整体缩放倍率。
inline constexpr double kGlobalScaleDefault = 1.0;

/// 特效整体缩放倍率下限。
inline constexpr double kGlobalScaleMin = 0.05;

/// 特效整体缩放倍率上限。
inline constexpr double kGlobalScaleMax = 5.0;
inline constexpr bool kOutputScaleEnabledDefault = false;

/// 默认启用拖尾。
inline constexpr bool kEnableTrailDefault = true;

/// 默认仅由左键触发（Qt::LeftButton = 1）；右键为 2，中键为 4。
inline constexpr int kTriggerButtonsDefault = 1;

/// 默认仅在按住所选按键时产生拖尾。
inline constexpr bool kAlwaysTrailDefault = false;

// Zero keeps the inherited animation speed or effect scale.
inline constexpr double kTrailScaleInherit = 0.0;
inline constexpr double kTrailDurationScaleMin = 0.2;
inline constexpr double kTrailDurationScaleMax = 5.0;
inline constexpr double kTrailWidthScaleMin = 0.05;
inline constexpr double kTrailWidthScaleMax = 5.0;

constexpr double normalizedTrailDurationScale(double scale)
{
    return scale > 0.0 ? std::clamp(scale, kTrailDurationScaleMin, kTrailDurationScaleMax) : kTrailScaleInherit;
}

constexpr double normalizedTrailWidthScale(double scale)
{
    return scale > 0.0 ? std::clamp(scale, kTrailWidthScaleMin, kTrailWidthScaleMax) : kTrailScaleInherit;
}

/// 默认启用距离发射器。
inline constexpr bool kEnableDistanceEmitterDefault = true;

/// 默认启用点击迸发。
inline constexpr bool kEnableClickDefault = true;

/// 默认允许全屏窗口上的点击和拖尾，由用户按需开启抑制。
inline constexpr bool kDisableOnFullscreenDefault = false;

/// 默认不限制触发来源，任意位置均触发特效。
inline constexpr bool kDesktopOnlyDefault = false;

/// 默认不排除任何应用。
inline constexpr bool kExcludeApplicationsDefault = false;

/** @} */

} // namespace baclickfx::defaults
