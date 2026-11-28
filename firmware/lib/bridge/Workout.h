#pragma once

#include "Protocol.h"

namespace treadpod {

enum class WorkoutEnd { WatchLeft, BeltIdle, R2Drop, StatusTimeout };

struct WorkoutSummary {
    TimeMs startMs = 0;
    TimeMs endMs = 0;
    TimeMs runningMs = 0;
    double distanceM = 0;
    int r2DistanceRaw = 0;
    int r2TimeS = 0;
    int steps = 0;
    double maxKmh = 0;
    double cadenceSpmMs = 0;
    WorkoutEnd reason = WorkoutEnd::WatchLeft;

    double avgKmh() const { return runningMs ? distanceM * 3600 / runningMs : 0; }
    double avgSpm() const { return runningMs ? cadenceSpmMs / runningMs : 0; }
};

class Workout {
public:
    // Returns true on the first state-1 packet of a workout.
    bool sample(TimeMs now, const R2Status& status, int cadenceSpm);
    std::optional<WorkoutSummary> finish(TimeMs now, WorkoutEnd reason);

private:
    void integrateUntil(TimeMs now);

    WorkoutSummary summary_;
    TimeMs lastMs_ = 0;
    double speedKmh_ = 0;
    int cadenceSpm_ = 0;
    bool active_ = false;
    bool running_ = false;
};

}  // namespace treadpod
