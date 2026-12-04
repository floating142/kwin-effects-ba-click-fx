// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace baclickfx {

struct OverlayCostEstimate
{
    using Clock = std::chrono::steady_clock;

    std::chrono::nanoseconds recent(Clock::time_point now) const
    {
        // Allow another sample after the workload or GPU power state changes.
        return now - sampledAt <= std::chrono::seconds(1) ? duration : std::chrono::nanoseconds{};
    }

    void sample(Clock::time_point at, std::chrono::nanoseconds cost)
    {
        if (at >= sampledAt) {
            const auto previous = recent(at);
            // React to expensive frames immediately and reduce the estimate gradually.
            duration = std::max(cost, previous - (previous - cost) / 4);
            sampledAt = at;
        }
    }

    Clock::time_point sampledAt{};
    std::chrono::nanoseconds duration{};
};

inline bool overlayFitsFrame(std::chrono::nanoseconds remaining, std::chrono::nanoseconds cpuCost,
                             std::chrono::nanoseconds gpuCost, bool reuseBloom)
{
    using namespace std::chrono_literals;
    const auto minimumCost = std::chrono::nanoseconds(reuseBloom ? 500us : 1ms);
    // CPU submits commands while the GPU executes them. Leave additional
    // time for KWin to finish and submit the composed output.
    return remaining >= std::max({minimumCost, cpuCost, gpuCost}) + 750us;
}

/// Back off the animation cadence when the driver output repeatedly misses updates.
class AdaptiveOverlayRate
{
public:
    using Clock = std::chrono::steady_clock;

    void setDriver(const void *driver)
    {
        if (driver != m_driver) {
            m_driver = driver;
            m_blockedUpdates = 0;
        }
    }

    void recordUpdate(Clock::time_point now, bool blocked)
    {
        using namespace std::chrono_literals;
        if (!blocked) {
            m_blockedUpdates = 0;
            return;
        }
        if (m_blockedUpdates == 0 || now - m_lastBlockedUpdate >= 250ms) {
            m_firstBlockedUpdate = now;
            m_blockedUpdates = 0;
        }
        m_lastBlockedUpdate = now;
        m_blockedUpdates = std::min(m_blockedUpdates + 1, 3);
        // A short burst of vblank retries should not change the animation cadence.
        if (m_blockedUpdates < 3 || now - m_firstBlockedUpdate < 30ms) {
            return;
        }
        const bool newlyCongested = !m_lastPressure || now - *m_lastPressure >= 350ms;
        m_lastPressure = now;
        if (newlyCongested || now - m_lastChange >= 35ms) {
            m_scale = std::max(180, m_scale * 82 / 100);
            m_lastChange = now;
        }
    }

    void recover(Clock::time_point now)
    {
        using namespace std::chrono_literals;
        if (m_lastPressure && now - *m_lastPressure >= 350ms && now - m_lastChange >= 120ms) {
            m_scale = std::min(1000, m_scale + 90);
            m_lastChange = now;
            if (m_scale == 1000) {
                m_lastPressure.reset();
            }
        }
    }

    int limit(int requested, int refreshMilliHz) const
    {
        if (m_scale == 1000) {
            return requested;
        }
        const int outputRate = refreshMilliHz > 0 ? std::max(1, (refreshMilliHz + 500) / 1000) : 60;
        const int baseRate = requested > 0 ? std::min(requested, outputRate) : outputRate;
        return std::max(std::min(15, baseRate), baseRate * m_scale / 1000);
    }

private:
    const void *m_driver = nullptr;
    int m_blockedUpdates = 0;
    Clock::time_point m_firstBlockedUpdate{};
    Clock::time_point m_lastBlockedUpdate{};
    int m_scale = 1000;
    Clock::time_point m_lastChange{};
    std::optional<Clock::time_point> m_lastPressure;
};

/// 只接受光标所在输出的呈现帧，限帧时用独立的更新期限。
class OutputFrameClock
{
public:
    struct Tick {
        bool accepted = false;
        std::chrono::nanoseconds elapsed{};
    };

    Tick take(std::uintptr_t output, std::uintptr_t driver, std::chrono::nanoseconds now, int limit = 0)
    {
        if (driver && output != driver) return {};
        setLimit(limit);
        if (!due(now)) return {};
        Tick tick{true, {}};
        if (m_started) tick.elapsed = now - m_lastSimulation;
        m_lastSimulation = now;
        m_started = true;
        if (limit > 0) {
            const auto period = std::chrono::nanoseconds(1'000'000'000 / limit);
            const auto deadline = m_nextTick.value_or(now);
            // Preserve the cadence through normal vblank jitter. If a whole
            // update was missed, start the next interval from this frame.
            m_nextTick = (now - deadline >= period ? now : deadline) + period;
        } else {
            m_nextTick.reset();
        }
        return tick;
    }

    bool due(std::chrono::nanoseconds now) const
    {
        // 换屏后的预测呈现时间也可能落后。不能把这种零时间帧当成采样帧，
        // 否则 updateDrag 会移动发射器起点，却因 dt=0 跳过这段距离的粒子。
        if (m_started && now <= m_lastSimulation) return false;
        // KWin 6.6 supplies millisecond timestamps. Allow that rounding
        // without letting an early frame shift the cadence or running catch-up ticks.
        return !m_nextTick || now + std::chrono::milliseconds(1) >= *m_nextTick;
    }

    void setLimit(int limit)
    {
        if (m_limit != limit) {
            m_limit = limit;
            m_nextTick.reset();
            if (m_started && limit > 0) {
                m_nextTick = m_lastSimulation + std::chrono::nanoseconds(1'000'000'000 / limit);
            }
        }
    }

    void deferUntil(std::chrono::nanoseconds retry)
    {
        m_nextTick = std::max(m_nextTick.value_or(retry), retry);
    }

    bool recentlyUpdated(std::chrono::nanoseconds now, std::chrono::nanoseconds maxAge) const
    {
        return m_started && now >= m_lastSimulation && now - m_lastSimulation < maxAge;
    }

    void reset() { *this = {}; }
    void resetDeadline() { m_nextTick.reset(); }
    std::optional<std::chrono::nanoseconds> nextTick() const { return m_nextTick; }

private:
    bool m_started = false;
    int m_limit = 0;
    std::chrono::nanoseconds m_lastSimulation{};
    std::optional<std::chrono::nanoseconds> m_nextTick;
};
}
