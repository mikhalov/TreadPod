#include "Workout.h"

#include <algorithm>

namespace treadpod {

bool Workout::sample(TimeMs now, const R2Status& status, int cadenceSpm) {
    const bool started = !active_ && status.isRunning();
    if (started) {
        summary_ = WorkoutSummary{};
        summary_.startMs = now;
        active_ = true;
    }
    if (active_) {
        integrateUntil(now);
        running_ = status.isRunning();
        speedKmh_ = status.speedKmh;
        cadenceSpm_ = cadenceSpm;
        if (running_) {
            summary_.maxKmh = std::max(summary_.maxKmh, speedKmh_);
        }
        summary_.r2DistanceRaw = status.distanceDecameters;
        summary_.r2TimeS = status.timeSeconds;
        summary_.steps = status.steps;
    }
    return started;
}

std::optional<WorkoutSummary> Workout::finish(TimeMs now, WorkoutEnd reason) {
    if (!active_) {
        return std::nullopt;
    }
    integrateUntil(now);
    summary_.endMs = now;
    summary_.reason = reason;
    active_ = running_ = false;
    return summary_;
}

void Workout::integrateUntil(TimeMs now) {
    // The bridge holds the last sample until another accepted packet or a release.
    if (running_) {
        const auto elapsed = now - lastMs_;
        summary_.runningMs += elapsed;
        summary_.distanceM += speedKmh_ * elapsed / 3600;
        summary_.cadenceSpmMs += static_cast<double>(cadenceSpm_) * elapsed;
    }
    lastMs_ = now;
}

}  // namespace treadpod
