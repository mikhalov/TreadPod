#include "Bridge.h"

#include <algorithm>
#include <utility>

namespace treadpod {
namespace {
constexpr TimeMs kWatchGracePeriod = 30000;
constexpr TimeMs kIdleRelease = 180000;
constexpr TimeMs kStatusTimeout = 10000;
constexpr TimeMs kResumeWindow = 600000;
constexpr TimeMs kFirstSearchBackoff = 10000;
constexpr TimeMs kMaxSearchBackoff = 60000;
constexpr int kFallbackSpm = 100;
}  // namespace

void Bridge::setKsFitRelease(bool enabled) {
    if (ksFitRelease_ != enabled) {
        ksFitRelease_ = enabled;
        releasedForWorkout_ = false;
        if (!suspended_) {
            resetBackoff();
        }
    }
}

Action Bridge::tick(TimeMs now, bool watchSubscribed, ScanResult scan) {
    expireSuspension(now);
    const bool watchJoined = watchSubscribed && !watchSubscribed_;
    watchSubscribed_ = watchSubscribed;
    if (watchJoined && !suspended_) {
        resetBackoff();
    }
    if (watchSubscribed) {
        lastWatchSeen_ = now;
    }
    // The COROS can briefly unsubscribe before starting a workout.
    watchPresent_ = lastWatchSeen_ && now - *lastWatchSeen_ < kWatchGracePeriod;
    if (!watchPresent_) {
        releasedForWorkout_ = false;
    }
    if (ksFitRelease_ && !watchPresent_ && !suspended_) {
        if (r2Connected()) {
            release(now, WorkoutEnd::WatchLeft, false);
            return Action::ReleaseForWatch;
        }
        if (snapshot_.r2 == R2State::Scanning) {
            snapshot_.r2 = R2State::WaitingForWatch;
            return Action::CancelScan;
        }
        if (snapshot_.r2 != R2State::ReleasedForKsFit) {
            snapshot_.r2 = R2State::WaitingForWatch;
        }
        return Action::None;
    }
    if (snapshot_.r2 == R2State::Scanning) {
        if (scan == ScanResult::Connected) {
            snapshot_ = Snapshot{};
            snapshot_.r2 = R2State::ConnectedIdle;
            cadence_.reset();
            lastStatus_ = now;
            if (!suspended_) {
                resetBackoff();
            }
            return Action::Poll;
        }
        if (scan != ScanResult::Failed) {
            return Action::None;
        }
        snapshot_.r2 = R2State::NotFound;
        if (!suspended_) {
            if (ksFitRelease_) {
                return Action::None;
            }
            if (!watchJoined) {
                searchBackoff_ = searchBackoff_ ? std::min(searchBackoff_ * 2, kMaxSearchBackoff) : kFirstSearchBackoff;
                nextSearch_ = now + searchBackoff_;
            }
        }
    } else if (r2Connected()) {
        return Action::Poll;
    }
    const bool searchDue = (suspended_ || !ksFitRelease_)
        ? now >= nextSearch_
        : watchSubscribed && !releasedForWorkout_;
    if (searchDue) {
        if (suspended_) {
            nextSearch_ = now + kFirstSearchBackoff;
        }
        snapshot_.r2 = R2State::Scanning;
        return Action::StartScan;
    }
    return Action::None;
}

Action Bridge::onPollResult(TimeMs now, bool success) {
    if (!r2Connected()) {
        return Action::None;
    }
    if (!success || now - lastStatus_ >= kStatusTimeout) {
        if (success) {
            ++statusTimeouts_;
        }
        release(now, success ? WorkoutEnd::StatusTimeout : WorkoutEnd::R2Drop, false);
        return Action::ReleaseForR2Drop;
    }
    if (suspended_) {
        return Action::None;
    }
    if (ksFitRelease_ && !watchPresent_) {
        release(now, WorkoutEnd::WatchLeft, false);
        return Action::ReleaseForWatch;
    }
    if (snapshot_.speedKmh > 0) {
        idleSince_.reset();
        snapshot_.r2 = R2State::Running;
    } else if (ranOnThisConnection_) {
        if (!idleSince_) {
            idleSince_ = now;
        }
        snapshot_.r2 = R2State::ConnectedIdle;
        if (ksFitRelease_ && now - *idleSince_ > kIdleRelease) {
            release(now, WorkoutEnd::BeltIdle, true);
            return Action::ReleaseForIdle;
        }
    }

    finishIdleWalk(now);
    updateWorkoutKind(now);
    return Action::None;
}

void Bridge::updateWorkoutKind(TimeMs now) {
    if (workout_.kind() == WorkoutKind::Walk && watchPresent_) {
        finishWorkout(now, WorkoutEnd::WatchJoined);
        workout_.start(now, *lastPacket_, snapshot_.cadenceSpm, WorkoutKind::Run);
    } else if (workout_.kind() == WorkoutKind::Run && !watchPresent_) {
        finishWorkout(now, WorkoutEnd::WatchLeft);
        if (!ksFitRelease_ && lastPacket_->isRunning()) {
            workout_.start(now, *lastPacket_, snapshot_.cadenceSpm, WorkoutKind::Walk);
        }
    }
}

std::optional<R2Status> Bridge::onPacket(TimeMs now, const uint8_t* packet, std::size_t size) {
    if (!r2Connected()) {
        return std::nullopt;
    }
    const auto status = parseStatus(packet, size);
    if (!status) {
        return std::nullopt;
    }
    if (lastStatusPacket_ && !suspended_) {
        workout_.sampleStatusGap(now - *lastStatusPacket_);
    }
    lastStatusPacket_ = now;
    if (!isKnownBeltState(status->beltState)) {
        return std::nullopt;
    }

    expireSuspension(now);
    releaseBeltStopWait(now, *status);
    lastKnownPacket_ = now;
    bool resumed = false;
    if (suspended_) {
        const auto& last = suspended_->last;
        if (status->timeSeconds + 30 < last.timeSeconds || status->distanceDecameters + 3 < last.distanceDecameters) {
            closeSuspendedWorkout(WorkoutLinkChange::CountersRestarted);
        } else {
            const auto gap = workout_.resume(now, *status, now - suspended_->at);
            workoutLinkEvent_ = WorkoutLinkEvent{WorkoutLinkChange::Resumed, suspended_->reason, gap};
            suspended_.reset();
            resetBackoff();
            resumed = true;
            if (gap.runningS > 0) {
                beltStoppedSince_.reset();
            }
        }
    }

    // Check the idle deadline before a running packet clears it.
    finishIdleWalk(now);
    lastStatus_ = now;
    lastPacket_ = status;
    snapshot_.beltState = status->beltState;
    snapshot_.steps = status->steps;
    if (!status->isRunning()) {
        snapshot_.speedKmh = 0;
        snapshot_.cadenceSpm = 0;
        snapshot_.measuredCadenceSpm = 0;
        snapshot_.r2 = R2State::ConnectedIdle;
        if (!beltStoppedSince_) {
            beltStoppedSince_ = now;
        }
        workout_.sample(now, *status, 0);
    } else {
        int spm = cadence_.update(now, status->steps);
        snapshot_.measuredCadenceSpm = spm;
        if (spm == 0) {
            spm = lastNonZeroCadenceSpm_ > 0 ? lastNonZeroCadenceSpm_ : kFallbackSpm;
        }
        lastNonZeroCadenceSpm_ = spm;
        snapshot_.speedKmh = status->speedKmh;
        snapshot_.cadenceSpm = spm;
        snapshot_.r2 = R2State::Running;
        ranOnThisConnection_ = true;
        idleSince_.reset();
        beltStoppedSince_.reset();
        if (!waitForBeltStop_) {
            workout_.sample(now, *status, spm, watchPresent_ ? WorkoutKind::Run : WorkoutKind::Walk);
        }
    }
    if (resumed) {
        updateWorkoutKind(now);
    }
    return status;
}

Measurement Bridge::measurement() const {
    return encodeMeasurement(snapshot_.speedKmh, snapshot_.cadenceSpm);
}

bool Bridge::r2Connected() const {
    return snapshot_.r2 == R2State::Running || snapshot_.r2 == R2State::ConnectedIdle;
}

std::optional<WorkoutSummary> Bridge::takeFinishedWorkout() {
    return std::exchange(finishedWorkout_, std::nullopt);
}

std::optional<WorkoutLinkEvent> Bridge::takeWorkoutLinkEvent() {
    return std::exchange(workoutLinkEvent_, std::nullopt);
}

void Bridge::expireSuspension(TimeMs now) {
    if (suspended_ && now - suspended_->at >= kResumeWindow) {
        closeSuspendedWorkout(WorkoutLinkChange::WindowExpired);
    }
}

void Bridge::closeSuspendedWorkout(WorkoutLinkChange change) {
    finishWorkout(suspended_->at, suspended_->reason);
    workoutLinkEvent_ = WorkoutLinkEvent{change, suspended_->reason};
    clearSuspension();
}

void Bridge::clearSuspension() {
    suspended_.reset();
    beltStoppedSince_.reset();
    if (r2Connected()) {
        resetBackoff();
    }
}

std::optional<TimeMs> Bridge::resumeLeftMs(TimeMs now) const {
    if (!suspended_) {
        return std::nullopt;
    }
    const TimeMs elapsed = now - suspended_->at;
    return elapsed >= kResumeWindow ? 0 : kResumeWindow - elapsed;
}

bool Bridge::endWorkout(TimeMs now) {
    if (!workout_.kind()) {
        return false;
    }
    if (suspended_) {
        // No belt data after the drop: the workout ends where the link was lost.
        endedAt_ = suspended_->last;
        finishWorkout(suspended_->at, WorkoutEnd::User);
        clearSuspension();
    } else {
        endedAt_ = lastPacket_;
        finishWorkout(now, WorkoutEnd::User);
    }
    waitForBeltStop_ = true;
    return true;
}

void Bridge::releaseBeltStopWait(TimeMs now, const R2Status& status) {
    if (!waitForBeltStop_) {
        return;
    }
    // A stop can go unseen: the treadmill may be switched off and on, or out of reach, and then started again.
    const bool countersRestarted = endedAt_ && (status.timeSeconds + 30 < endedAt_->timeSeconds ||
                                                status.distanceDecameters + 3 < endedAt_->distanceDecameters);
    const bool longSilence = lastKnownPacket_ && now - *lastKnownPacket_ >= kResumeWindow;
    if (!status.isRunning() || countersRestarted || longSilence) {
        waitForBeltStop_ = false;
        endedAt_.reset();
    }
}

void Bridge::finishIdleWalk(TimeMs now) {
    if (workout_.kind() == WorkoutKind::Walk && beltStoppedSince_ && now - *beltStoppedSince_ >= kIdleRelease) {
        finishWorkout(now, WorkoutEnd::BeltIdle);
    }
}

void Bridge::finishWorkout(TimeMs now, WorkoutEnd reason) {
    if (auto summary = workout_.finish(now, reason)) {
        finishedWorkout_ = summary;
    }
}

void Bridge::release(TimeMs now, WorkoutEnd reason, bool blockWorkout) {
    if (reason == WorkoutEnd::R2Drop || reason == WorkoutEnd::StatusTimeout) {
        if (!suspended_ && workout_.kind() && lastPacket_) {
            suspended_ = Suspension{now, reason, *lastPacket_};
            workout_.suspend(now);
            workoutLinkEvent_ = WorkoutLinkEvent{WorkoutLinkChange::Suspended, reason};
            resetBackoff();
        }
    } else {
        finishWorkout(now, reason);
    }
    snapshot_.r2 = blockWorkout ? R2State::ReleasedForKsFit : R2State::WaitingForWatch;
    snapshot_.speedKmh = 0;
    snapshot_.cadenceSpm = 0;
    snapshot_.measuredCadenceSpm = 0;
    snapshot_.beltState.reset();
    idleSince_.reset();
    if (!suspended_) {
        beltStoppedSince_.reset();
    }
    lastPacket_.reset();
    lastStatusPacket_.reset();
    ranOnThisConnection_ = false;
    lastNonZeroCadenceSpm_ = 0;
    releasedForWorkout_ = blockWorkout;
}

void Bridge::resetBackoff() {
    nextSearch_ = 0;
    searchBackoff_ = 0;
}

}  // namespace treadpod
