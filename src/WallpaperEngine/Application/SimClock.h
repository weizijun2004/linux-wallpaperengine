#pragma once

#include <algorithm>
#include <chrono>

namespace WallpaperEngine::Application {

/**
 * Monotonic simulation clock with pause support and clamped delta time.
 *
 * Separates simulation time from wall-clock elapsed time so fullscreen pauses,
 * DPMS blackouts, or brief stalls never inject multi-minute dt spikes into
 * SceneScript, parallax, or particle simulations.
 */
class SimClock {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit SimClock (float maxDeltaSeconds = 0.1f) :
	m_maxDeltaSeconds (maxDeltaSeconds), m_lastTick (Clock::now ()) { }

    void reset (TimePoint now = Clock::now ()) {
	this->m_elapsedSeconds = 0.0;
	this->m_lastDeltaSeconds = 0.0f;
	this->m_lastTick = now;
	this->m_pauseStart = {};
	this->m_paused = false;
	this->m_hasTicked = false;
    }

    void setPaused (bool paused, TimePoint now = Clock::now ()) {
	if (this->m_paused == paused) {
	    return;
	}

	this->m_paused = paused;

	if (paused) {
	    this->m_pauseStart = now;
	    this->m_lastDeltaSeconds = 0.0f;
	} else {
	    // Re-anchor m_lastTick so the paused wall-clock duration is excluded from dt.
	    this->m_lastTick = now;
	    this->m_lastDeltaSeconds = 0.0f;
	}
    }

    /**
     * Advances simulation time to `now` (no-op while paused).
     * Returns the clamped delta time in seconds.
     */
    float tick (TimePoint now = Clock::now ()) {
	if (this->m_paused) {
	    this->m_lastDeltaSeconds = 0.0f;
	    return 0.0f;
	}

	if (!this->m_hasTicked) {
	    this->m_hasTicked = true;
	    this->m_lastTick = now;
	    this->m_lastDeltaSeconds = 0.0f;
	    return 0.0f;
	}

	const double rawDt = std::chrono::duration<double> (now - this->m_lastTick).count ();
	this->m_lastTick = now;

	const double clampedDt = std::clamp (rawDt, 0.0, static_cast<double> (this->m_maxDeltaSeconds));
	this->m_elapsedSeconds += clampedDt;
	this->m_lastDeltaSeconds = static_cast<float> (clampedDt);
	return this->m_lastDeltaSeconds;
    }

    [[nodiscard]] float elapsedSeconds () const { return static_cast<float> (this->m_elapsedSeconds); }
    [[nodiscard]] float deltaSeconds () const { return this->m_lastDeltaSeconds; }
    [[nodiscard]] bool isPaused () const { return this->m_paused; }
    [[nodiscard]] TimePoint pauseStart () const { return this->m_pauseStart; }

private:
    float m_maxDeltaSeconds;
    double m_elapsedSeconds = 0.0;
    float m_lastDeltaSeconds = 0.0f;
    TimePoint m_lastTick {};
    TimePoint m_pauseStart {};
    bool m_paused = false;
    bool m_hasTicked = false;
};

} // namespace WallpaperEngine::Application
