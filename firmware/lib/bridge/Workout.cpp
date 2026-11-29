#include "Workout.h"

#include <algorithm>

namespace treadpod {

bool Workout::sample(TimeMs now, const R2Status& status, int cadenceSpm, WorkoutKind kind) {
    if (!active_) {
        if (!status.isRunning()) {
            return false;
        }
        start(now, status, cadenceSpm, kind);
        return true;
    }
    integrate(summary_, now);
    lastMs_ = now;
    running_ = status.isRunning();
    speedKmh_ = status.speedKmh;
    cadenceSpm_ = cadenceSpm;
    if (running_) {
        summary_.maxKmh = std::max(summary_.maxKmh, speedKmh_);
    }
    summary_.r2DistanceRaw = status.distanceDecameters;
    summary_.r2TimeS = status.timeSeconds;
    summary_.steps += status.steps >= lastSteps_ ? status.steps - lastSteps_ : status.steps;
    lastSteps_ = status.steps;
    return false;
}

void Workout::start(TimeMs now, const R2Status& status, int cadenceSpm, WorkoutKind kind) {
    summary_ = WorkoutSummary{};
    summary_.startMs = now;
    summary_.kind = kind;
    lastMs_ = now;
    lastSteps_ = status.steps;
    active_ = true;
    running_ = false;
    sample(now, status, cadenceSpm);
}

void Workout::sampleStatusGap(TimeMs gap) {
    if (active_) {
        summary_.maxStatusGapMs = std::max(summary_.maxStatusGapMs, gap);
    }
}

void Workout::sampleR2Rssi(int rssi) {
    if (active_) {
        summary_.r2RssiMin = summary_.r2RssiSamples ? std::min(summary_.r2RssiMin, rssi) : rssi;
        summary_.r2RssiSum += rssi;
        ++summary_.r2RssiSamples;
    }
}

std::optional<WorkoutKind> Workout::kind() const {
    return active_ ? std::optional{summary_.kind} : std::nullopt;
}

std::optional<WorkoutSummary> Workout::current(TimeMs now) const {
    if (!active_) {
        return std::nullopt;
    }
    auto summary = summary_;
    summary.endMs = now;
    integrate(summary, now);
    return summary;
}

std::optional<WorkoutSummary> Workout::finish(TimeMs now, WorkoutEnd reason) {
    auto summary = current(now);
    if (summary) {
        summary->reason = reason;
    }
    active_ = running_ = false;
    return summary;
}

void Workout::integrate(WorkoutSummary& summary, TimeMs now) const {
    // The bridge holds the last sample until another accepted packet or a release.
    if (running_) {
        const auto elapsed = now - lastMs_;
        summary.runningMs += elapsed;
        summary.distanceM += speedKmh_ * elapsed / 3600;
        summary.cadenceSpmMs += static_cast<double>(cadenceSpm_) * elapsed;
    }
}

}  // namespace treadpod
