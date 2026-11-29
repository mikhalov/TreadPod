#pragma once

#include "Protocol.h"

namespace treadpod {

enum class WorkoutKind { Walk, Run };
enum class WorkoutEnd { WatchJoined, WatchLeft, BeltIdle, R2Drop, StatusTimeout };
inline constexpr TimeMs kMinimumWalkRunningMs = 120000;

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
    WorkoutKind kind = WorkoutKind::Run;
    WorkoutEnd reason = WorkoutEnd::WatchLeft;

    double avgKmh() const { return runningMs ? distanceM * 3600 / runningMs : 0; }
    double avgSpm() const { return runningMs ? cadenceSpmMs / runningMs : 0; }
    bool shouldSave() const { return kind == WorkoutKind::Run || runningMs >= kMinimumWalkRunningMs; }
};

class Workout {
public:
    // Returns true on the first state-1 packet of a workout.
    bool sample(TimeMs now, const R2Status& status, int cadenceSpm, WorkoutKind kind = WorkoutKind::Run);
    void start(TimeMs now, const R2Status& status, int cadenceSpm, WorkoutKind kind);
    std::optional<WorkoutKind> kind() const;
    std::optional<WorkoutSummary> current(TimeMs now) const;
    std::optional<WorkoutSummary> finish(TimeMs now, WorkoutEnd reason);

private:
    void integrate(WorkoutSummary& summary, TimeMs now) const;

    WorkoutSummary summary_;
    TimeMs lastMs_ = 0;
    double speedKmh_ = 0;
    int cadenceSpm_ = 0;
    int lastSteps_ = 0;
    bool active_ = false;
    bool running_ = false;
};

}  // namespace treadpod
