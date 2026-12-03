#pragma once

#include "Workout.h"

namespace treadpod {

enum class R2State { WaitingForWatch, Scanning, NotFound, ConnectedIdle, Running, ReleasedForKsFit };
enum class ScanResult { Pending, Failed, Connected };
enum class Action { None, StartScan, CancelScan, Poll, ReleaseForWatch, ReleaseForIdle, ReleaseForR2Drop };
enum class WorkoutLinkChange { Suspended, Resumed, WindowExpired, CountersRestarted };

struct WorkoutLinkEvent {
    WorkoutLinkChange change;
    WorkoutEnd reason;
    WorkoutGap gap{};
};

struct Snapshot {
    R2State r2 = R2State::WaitingForWatch;
    std::optional<uint8_t> beltState;
    double speedKmh = 0;
    int cadenceSpm = 0;          // sent to the watch: held through step-counter stalls, never 0 while running
    int measuredCadenceSpm = 0;  // from the step counter over the last 10 s, 0 when no steps
    int steps = 0;
};

class Bridge {
public:
    explicit Bridge(bool ksFitRelease = false) : ksFitRelease_(ksFitRelease) {}
    void setKsFitRelease(bool enabled);
    Action tick(TimeMs now, bool watchSubscribed, ScanResult scan = ScanResult::Pending);
    Action onPollResult(TimeMs now, bool success);
    std::optional<R2Status> onPacket(TimeMs now, const uint8_t* packet, std::size_t size);
    void sampleR2Rssi(int rssi) { if (!sessionSuspended()) workout_.sampleR2Rssi(rssi); }

    const Snapshot& snapshot() const { return snapshot_; }
    uint32_t statusTimeouts() const { return statusTimeouts_; }
    Measurement measurement() const;
    std::optional<WorkoutSummary> session(TimeMs now) const {
        return workout_.current(suspended_ ? suspended_->at : now);
    }
    std::optional<WorkoutKind> sessionKind() const { return workout_.kind(); }
    bool sessionSuspended() const { return suspended_.has_value(); }
    // Time left before a suspended workout closes on its own; empty when nothing is suspended.
    std::optional<TimeMs> resumeLeftMs(TimeMs now) const;
    // Ends the open or suspended workout now. The next workout starts only after the belt stops.
    bool endWorkout(TimeMs now);
    std::optional<WorkoutSummary> takeFinishedWorkout();
    std::optional<WorkoutLinkEvent> takeWorkoutLinkEvent();

private:
    struct Suspension {
        TimeMs at;
        WorkoutEnd reason;
        R2Status last;
    };

    bool r2Connected() const;
    void expireSuspension(TimeMs now);
    void closeSuspendedWorkout(WorkoutLinkChange change);
    void clearSuspension();
    void releaseBeltStopWait(TimeMs now, const R2Status& status);
    void updateWorkoutKind(TimeMs now);
    void finishIdleWalk(TimeMs now);
    void finishWorkout(TimeMs now, WorkoutEnd reason);
    void release(TimeMs now, WorkoutEnd reason, bool blockWorkout);
    void resetBackoff();

    Snapshot snapshot_;
    CadenceCalculator cadence_;
    Workout workout_;
    std::optional<WorkoutSummary> finishedWorkout_;
    std::optional<Suspension> suspended_;
    std::optional<WorkoutLinkEvent> workoutLinkEvent_;
    std::optional<R2Status> lastPacket_;
    std::optional<TimeMs> lastStatusPacket_;
    std::optional<TimeMs> lastWatchSeen_;
    std::optional<TimeMs> idleSince_;
    std::optional<TimeMs> beltStoppedSince_;
    TimeMs lastStatus_ = 0;
    TimeMs nextSearch_ = 0;
    TimeMs searchBackoff_ = 0;
    uint32_t statusTimeouts_ = 0;
    int lastNonZeroCadenceSpm_ = 0;
    bool ksFitRelease_;
    bool watchSubscribed_ = false;
    bool watchPresent_ = false;
    bool ranOnThisConnection_ = false;
    bool releasedForWorkout_ = false;
    // After an End from the app: hold off the next workout until the belt stops or the treadmill restarts.
    bool waitForBeltStop_ = false;
    std::optional<R2Status> endedAt_;
    std::optional<TimeMs> lastKnownPacket_;
};

class AdvertisingRetry {
public:
    bool due(TimeMs now) const { return retryable_ && now >= nextAttempt_; }
    void started() { nextAttempt_ = 0; }
    void failed(TimeMs now, bool retryable = true) {
        nextAttempt_ = now + 5000;
        retryable_ = retryable;
    }

private:
    TimeMs nextAttempt_ = 0;
    bool retryable_ = true;
};

}  // namespace treadpod
