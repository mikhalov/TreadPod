#include "Bridge.h"

#include <algorithm>
#include <utility>

namespace treadpod {
namespace {
constexpr TimeMs kWatchGracePeriod = 30000;
constexpr TimeMs kIdleRelease = 180000;
constexpr TimeMs kStatusTimeout = 10000;
constexpr TimeMs kFirstSearchBackoff = 10000;
constexpr TimeMs kMaxSearchBackoff = 60000;
constexpr int kFallbackSpm = 100;
}  // namespace

void Bridge::setKsFitRelease(bool enabled) {
    if (ksFitRelease_ != enabled) {
        ksFitRelease_ = enabled;
        releasedForWorkout_ = false;
        resetBackoff();
    }
}

Action Bridge::tick(TimeMs now, bool watchSubscribed, ScanResult scan) {
    const bool watchJoined = watchSubscribed && !watchSubscribed_;
    watchSubscribed_ = watchSubscribed;
    if (watchJoined) {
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
    if (ksFitRelease_ && !watchPresent_) {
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
            resetBackoff();
            return Action::Poll;
        }
        if (scan != ScanResult::Failed) {
            return Action::None;
        }
        snapshot_.r2 = R2State::NotFound;
        if (ksFitRelease_) {
            return Action::None;
        }
        if (!watchJoined) {
            searchBackoff_ = searchBackoff_ ? std::min(searchBackoff_ * 2, kMaxSearchBackoff) : kFirstSearchBackoff;
            nextSearch_ = now + searchBackoff_;
        }
    } else if (r2Connected()) {
        return Action::Poll;
    }
    if (ksFitRelease_ ? watchSubscribed && !releasedForWorkout_ : now >= nextSearch_) {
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
    if (workout_.kind() == WorkoutKind::Walk && watchPresent_) {
        finishWorkout(now, WorkoutEnd::WatchJoined);
        workout_.start(now, *lastPacket_, snapshot_.cadenceSpm, WorkoutKind::Run);
    } else if (workout_.kind() == WorkoutKind::Run && !watchPresent_) {
        finishWorkout(now, WorkoutEnd::WatchLeft);
        if (lastPacket_->isRunning()) {
            workout_.start(now, *lastPacket_, snapshot_.cadenceSpm, WorkoutKind::Walk);
        }
    }
    return Action::None;
}

std::optional<R2Status> Bridge::onPacket(TimeMs now, const uint8_t* packet, std::size_t size) {
    if (!r2Connected()) {
        return std::nullopt;
    }
    const auto status = parseStatus(packet, size);
    if (!status) {
        return std::nullopt;
    }
    if (lastStatusPacket_) {
        workout_.sampleStatusGap(now - *lastStatusPacket_);
    }
    lastStatusPacket_ = now;
    if (!isKnownBeltState(status->beltState)) {
        return std::nullopt;
    }

    // A resume packet can arrive before the poll loop checks the idle deadline.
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
        return status;
    }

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
    workout_.sample(now, *status, spm, watchPresent_ ? WorkoutKind::Run : WorkoutKind::Walk);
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
    finishWorkout(now, reason);
    snapshot_.r2 = blockWorkout ? R2State::ReleasedForKsFit : R2State::WaitingForWatch;
    snapshot_.speedKmh = 0;
    snapshot_.cadenceSpm = 0;
    snapshot_.measuredCadenceSpm = 0;
    snapshot_.beltState.reset();
    idleSince_.reset();
    beltStoppedSince_.reset();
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
