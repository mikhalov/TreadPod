#include <unity.h>

#include <Bridge.h>
#include <HttpStream.h>
#include <Treadmill.h>
#include <WifiHealth.h>
#include <Workout.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>

using namespace treadpod;

void setUp() {}
void tearDown() {}

namespace {
constexpr std::array<uint8_t, kStatusSize> sample = {
    0xf8, 0xa2, 1, 80, 1, 0, 0, 100, 0, 0, 50, 0, 0, 150, 80, 0, 0, 0, 10, 0xfd};

void emit(Bridge& bridge, TimeMs now, uint8_t state, uint8_t speed, int steps, int time = 100, int distance = 50) {
    auto packet = sample;
    packet[2] = state;
    packet[3] = speed;
    const auto putCounter = [&packet](int offset, int value) {
        packet[offset] = static_cast<uint8_t>(value >> 16);
        packet[offset + 1] = static_cast<uint8_t>(value >> 8);
        packet[offset + 2] = static_cast<uint8_t>(value);
    };
    putCounter(5, time);
    putCounter(8, distance);
    putCounter(11, steps);
    bridge.onPacket(now, packet.data(), packet.size());
}

void connect(Bridge& bridge, bool subscribed = true) {
    TEST_ASSERT_TRUE(bridge.tick(0, subscribed) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(1000, subscribed, ScanResult::Connected) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(1000, true) == Action::None);
}

void parses_valid_r2_status() {
    const auto status = parseStatus(sample.data(), sample.size());
    TEST_ASSERT_TRUE(status.has_value());
    TEST_ASSERT_EQUAL_UINT8(1, status->beltState);
    TEST_ASSERT_TRUE(status->isRunning());
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 8.0, status->speedKmh);
    TEST_ASSERT_EQUAL_INT(100, status->timeSeconds);
    TEST_ASSERT_EQUAL_INT(50, status->distanceDecameters);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 0.50, status->distanceKm());
    TEST_ASSERT_EQUAL_INT(150, status->steps);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 8.0, status->targetSpeedKmh);
}

void rejects_invalid_r2_status() {
    auto packet = sample;
    TEST_ASSERT_FALSE(parseStatus(packet.data(), 4).has_value());
    packet[0] = 0xa8;
    TEST_ASSERT_FALSE(parseStatus(packet.data(), packet.size()).has_value());
    packet = sample;
    packet[19] = 0xff;
    TEST_ASSERT_FALSE(parseStatus(packet.data(), packet.size()).has_value());
    packet = sample;
    packet[1] = 0xa3;
    TEST_ASSERT_FALSE(parseStatus(packet.data(), packet.size()).has_value());
}

constexpr TreadmillAddress remoteAddress{{1, 2, 3, 4, 5, 6}, 0};
constexpr TreadmillAddress beltAddress{{7, 8, 9, 10, 11, 12}, 1};

void tries_the_ks_remote_but_rejects_it_without_fe00() {
    TreadmillCandidates candidates;
    candidates.add({remoteAddress, "KS-REMOTE-01", -40}, false);
    const auto remote = candidates.takeNext();
    TEST_ASSERT_TRUE(remote.has_value());
    TEST_ASSERT_TRUE(remote->address == remoteAddress);
    TEST_ASSERT_TRUE(checkTreadmillService({false, false, false}) == TreadmillServiceCheck::NoFe00);
}

void accepts_a_treadmill_with_a_different_name_and_verified_fe00() {
    TreadmillCandidates candidates;
    candidates.add({beltAddress, "WalkingPad", -50}, true);
    const auto belt = candidates.takeNext();
    TEST_ASSERT_TRUE(belt.has_value());
    TEST_ASSERT_TRUE(belt->address == beltAddress);
    TEST_ASSERT_TRUE(checkTreadmillService({true, true, true}) == TreadmillServiceCheck::Accepted);
    TEST_ASSERT_TRUE(checkTreadmillService({true, false, true}) == TreadmillServiceCheck::InvalidCharacteristics);
    TEST_ASSERT_TRUE(checkTreadmillService({true, true, false}) == TreadmillServiceCheck::InvalidCharacteristics);
}

void tries_candidates_once_in_descending_rssi_order() {
    TreadmillCandidates candidates;
    candidates.add({remoteAddress, "ks-remote-01", -80}, false);
    candidates.add({beltAddress, "KS", -60}, false);
    candidates.add({remoteAddress, "ks-remote-01", -40}, false);
    candidates.add({{}, "R2-KS", -20}, false);
    candidates.add({{}, "K", -20}, false);
    candidates.add({{}, "", -20}, false);
    const auto first = candidates.takeNext();
    TEST_ASSERT_TRUE(first.has_value());
    TEST_ASSERT_TRUE(first->address == remoteAddress);
    const auto second = candidates.takeNext();
    TEST_ASSERT_TRUE(second.has_value());
    TEST_ASSERT_TRUE(second->address == beltAddress);
    TEST_ASSERT_FALSE(candidates.takeNext().has_value());
}

void uses_the_saved_address_and_type_directly() {
    TEST_ASSERT_TRUE(std::holds_alternative<DiscoverTreadmill>(planTreadmillSearch(std::nullopt)));
    const auto plan = planTreadmillSearch(beltAddress);
    const auto* address = std::get_if<TreadmillAddress>(&plan);
    TEST_ASSERT_NOT_NULL(address);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(beltAddress.bytes.data(), address->bytes.data(), beltAddress.bytes.size());
    TEST_ASSERT_EQUAL_UINT8(1, address->type);
}

void matches_read_only_packets() {
    const uint8_t askStats[] = {0xf7, 0xa2, 0, 0, 0xa2, 0xfd};
    const uint8_t feature[] = {0, 0};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(askStats, kAskStats.data(), kAskStats.size());
    TEST_ASSERT_EQUAL_UINT8_ARRAY(feature, kRscFeature.data(), kRscFeature.size());
}

void matches_verified_rsc_bytes() {
    const uint8_t at8[] = {0x04, 0x39, 0x02, 0x55};
    const uint8_t at10[] = {0x04, 0xc7, 0x02, 0x55};
    const auto speed8 = encodeMeasurement(8.0, 170);
    const auto speed10 = encodeMeasurement(10.0, 170);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(at8, speed8.data(), speed8.size());
    TEST_ASSERT_EQUAL_UINT8_ARRAY(at10, speed10.data(), speed10.size());
    const auto slow = encodeMeasurement(2.0, 100);
    TEST_ASSERT_EQUAL_UINT8(142, slow[1]);
    TEST_ASSERT_EQUAL_UINT8(0, slow[2]);
}

void halves_rsc_cadence_rounding_to_even_and_caps_it() {
    TEST_ASSERT_EQUAL_UINT8(95, toRscCadence(190));
    TEST_ASSERT_EQUAL_UINT8(127, toRscCadence(300));
    TEST_ASSERT_EQUAL_UINT8(0, toRscCadence(0));
    TEST_ASSERT_EQUAL_UINT8(0, toRscCadence(-5));
    TEST_ASSERT_EQUAL_UINT8(50, toRscCadence(101));
    TEST_ASSERT_EQUAL_UINT8(52, toRscCadence(103));
}

void cadence_handles_window_gap_and_counter_reset() {
    CadenceCalculator cadence;
    TEST_ASSERT_EQUAL_INT(0, cadence.update(0, 0));
    TEST_ASSERT_EQUAL_INT(120, cadence.update(5000, 10));
    TEST_ASSERT_EQUAL_INT(120, cadence.update(10000, 20));
    TEST_ASSERT_EQUAL_INT(80, cadence.update(25000, 40));
    TEST_ASSERT_EQUAL_INT(0, cadence.update(26000, 30));
    cadence.reset();
    TEST_ASSERT_EQUAL_INT(0, cadence.update(27000, 0));
    TEST_ASSERT_EQUAL_INT(2, cadence.update(51000, 1));  // 2.5 rounds to even.
}

void subscription_starts_r2_and_running_updates_measurement() {
    Bridge bridge{true};
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::WaitingForWatch);
    TEST_ASSERT_TRUE(bridge.tick(0, false) == Action::None);
    connect(bridge);

    emit(bridge, 1100, 1, 75, 20);
    TEST_ASSERT_EQUAL_INT(100, bridge.snapshot().cadenceSpm);
    emit(bridge, 6100, 1, 75, 34);
    TEST_ASSERT_TRUE(bridge.tick(7000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(7000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::Running);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 7.5, bridge.snapshot().speedKmh);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().cadenceSpm);
    const uint8_t expected[] = {0x04, 0x15, 0x02, 84};
    const auto measurement = bridge.measurement();
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, measurement.data(), measurement.size());
}

void short_watch_gap_keeps_r2_polling_until_grace_expires() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 1500, 1, 80, 1600);
    TEST_ASSERT_TRUE(bridge.tick(2000, true) == Action::Poll);
    for (TimeMs now = 3000; now <= 17000; now += 1000) {
        TEST_ASSERT_TRUE(bridge.tick(now, false) == Action::Poll);
        emit(bridge, now, 1, 80, 1600);
        TEST_ASSERT_TRUE(bridge.onPollResult(now, true) == Action::None);
    }
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::Running);
    TEST_ASSERT_EQUAL_DOUBLE(8.0, bridge.snapshot().speedKmh);
    TEST_ASSERT_TRUE(bridge.tick(17001, true) == Action::Poll);

    for (TimeMs now = 18000; now <= 47000; now += 1000) {
        TEST_ASSERT_TRUE(bridge.tick(now, false) == Action::Poll);
        emit(bridge, now, 1, 80, 1600);
        TEST_ASSERT_TRUE(bridge.onPollResult(now, true) == Action::None);
    }
    TEST_ASSERT_TRUE(bridge.tick(47001, false) == Action::ReleaseForWatch);
    const auto run = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(run && run->reason == WorkoutEnd::WatchLeft);
    TEST_ASSERT_TRUE(bridge.tick(47002, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::WaitingForWatch);
    TEST_ASSERT_FALSE(bridge.snapshot().beltState.has_value());
    TEST_ASSERT_EQUAL_INT(1600, bridge.snapshot().steps);
    const uint8_t zero[] = {0x04, 0, 0, 0};
    const auto measurement = bridge.measurement();
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zero, measurement.data(), measurement.size());
    TEST_ASSERT_TRUE(bridge.tick(48000, true) == Action::StartScan);
}

void idle_release_requires_more_than_180_seconds_and_a_new_workout() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 1500, 1, 60, 300);
    TEST_ASSERT_TRUE(bridge.tick(2000, true) == Action::Poll);
    emit(bridge, 2500, 0, 0, 300);
    TEST_ASSERT_TRUE(bridge.tick(3000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, true) == Action::None);
    emit(bridge, 182999, 0, 0, 300);
    TEST_ASSERT_TRUE(bridge.tick(183000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(183000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(184000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(184000, true) == Action::ReleaseForIdle);
    const auto run = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(run && run->reason == WorkoutEnd::BeltIdle);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::ReleasedForKsFit);
    TEST_ASSERT_TRUE(bridge.tick(189000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(204000, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(205000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(234999, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(235000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(265000, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(266000, true) == Action::StartScan);
}

void running_packet_before_idle_decision_prevents_release() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 1500, 1, 60, 10);
    emit(bridge, 2500, 0, 0, 10);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(184000, true) == Action::Poll);
    emit(bridge, 184001, 1, 60, 20);
    TEST_ASSERT_TRUE(bridge.onPollResult(184002, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::Running);
}

void no_idle_release_before_running_and_a_resume_resets_idle() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 2000, 0, 0, 0);
    emit(bridge, 182999, 0, 0, 0);
    TEST_ASSERT_TRUE(bridge.onPollResult(183000, true) == Action::None);
    emit(bridge, 184000, 1, 60, 10);
    emit(bridge, 185000, 3, 40, 10);
    TEST_ASSERT_TRUE(bridge.onPollResult(185000, true) == Action::None);
    emit(bridge, 190000, 1, 60, 22);
    emit(bridge, 191000, 0, 0, 22);
    TEST_ASSERT_TRUE(bridge.onPollResult(191000, true) == Action::None);
    emit(bridge, 365999, 0, 0, 22);
    TEST_ASSERT_TRUE(bridge.onPollResult(366000, true) == Action::None);
}

void stall_and_unknown_state_keep_speed_and_last_cadence() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 1100, 1, 65, 100);
    emit(bridge, 6100, 1, 65, 114);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().cadenceSpm);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().measuredCadenceSpm);
    emit(bridge, 21100, 1, 65, 114);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().cadenceSpm);
    TEST_ASSERT_EQUAL_INT(0, bridge.snapshot().measuredCadenceSpm);
    emit(bridge, 22100, 15, 0, 120);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 6.5, bridge.snapshot().speedKmh);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().cadenceSpm);
    TEST_ASSERT_EQUAL_INT(114, bridge.snapshot().steps);
    TEST_ASSERT_EQUAL_UINT8(1, *bridge.snapshot().beltState);
}

void non_running_states_zero_speed_and_cadence_and_hold_last_on_resume() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 1100, 1, 65, 100);
    emit(bridge, 6100, 1, 65, 114);
    for (auto state : std::array<uint8_t, 6>{0, 3, 6, 7, 8, 9}) {
        emit(bridge, 7000, state, 65, 114);
        TEST_ASSERT_EQUAL_DOUBLE(0.0, bridge.snapshot().speedKmh);
        TEST_ASSERT_EQUAL_INT(0, bridge.snapshot().cadenceSpm);
        TEST_ASSERT_EQUAL_UINT8(state, *bridge.snapshot().beltState);
    }
    emit(bridge, 25000, 1, 65, 114);
    TEST_ASSERT_EQUAL_INT(168, bridge.snapshot().cadenceSpm);
}

void in_flight_scan_connects_during_watch_grace() {
    Bridge bridge{true};
    TEST_ASSERT_TRUE(bridge.tick(0, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(1000, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::Scanning);
    TEST_ASSERT_TRUE(bridge.tick(15000, false, ScanResult::Connected) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::ConnectedIdle);
    TEST_ASSERT_TRUE(bridge.tick(16000, true) == Action::Poll);
}

void in_flight_scan_is_cancelled_at_watch_grace_expiry() {
    Bridge bridge{true};
    TEST_ASSERT_TRUE(bridge.tick(0, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(29999, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(30000, false, ScanResult::Connected) == Action::CancelScan);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::WaitingForWatch);
    TEST_ASSERT_TRUE(bridge.tick(30001, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(31000, true) == Action::StartScan);
}

void ks_fit_retries_with_a_subscription_or_a_suspended_workout() {
    Bridge bridge{true};
    TEST_ASSERT_TRUE(bridge.tick(0, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(10000, false, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::NotFound);
    TEST_ASSERT_TRUE(bridge.tick(11000, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(12000, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(13000, true, ScanResult::Connected) == Action::Poll);
    emit(bridge, 13100, 1, 60, 10);
    TEST_ASSERT_TRUE(bridge.tick(14000, false) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(14000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_EQUAL_UINT32(0, bridge.statusTimeouts());
    TEST_ASSERT_EQUAL_INT(0, bridge.snapshot().cadenceSpm);
    TEST_ASSERT_TRUE(bridge.tick(15000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(16000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(17000, true, ScanResult::Connected) == Action::Poll);
    TEST_ASSERT_EQUAL_INT(0, bridge.snapshot().steps);
}

void no_first_status_times_out_ten_seconds_after_connection() {
    Bridge bridge{true};
    connect(bridge);
    TEST_ASSERT_TRUE(bridge.onPollResult(10999, true) == Action::None);
    TEST_ASSERT_EQUAL_UINT32(0, bridge.statusTimeouts());
    TEST_ASSERT_TRUE(bridge.onPollResult(11000, true) == Action::ReleaseForR2Drop);
    TEST_ASSERT_EQUAL_UINT32(1, bridge.statusTimeouts());
}

void valid_status_refreshes_timeout_and_silence_clears_speed() {
    Bridge bridge{true};
    connect(bridge);
    emit(bridge, 2000, 0, 0, 10);
    emit(bridge, 9000, 1, 60, 20);
    TEST_ASSERT_TRUE(bridge.onPollResult(12000, true) == Action::None);
    auto corrupt = sample;
    corrupt[19] = 0xff;
    bridge.onPacket(17000, corrupt.data(), corrupt.size());
    emit(bridge, 18000, 15, 0, 20);
    TEST_ASSERT_TRUE(bridge.onPollResult(18999, true) == Action::None);
    TEST_ASSERT_EQUAL_DOUBLE(6.0, bridge.snapshot().speedKmh);
    TEST_ASSERT_TRUE(bridge.tick(19000, false) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(19000, true) == Action::ReleaseForR2Drop);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, bridge.snapshot().speedKmh);
    TEST_ASSERT_EQUAL_INT(0, bridge.snapshot().cadenceSpm);
    TEST_ASSERT_FALSE(bridge.snapshot().beltState.has_value());
    TEST_ASSERT_TRUE(bridge.tick(20000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(21000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(22000, true, ScanResult::Connected) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(31999, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.onPollResult(32000, true) == Action::ReleaseForR2Drop);
    TEST_ASSERT_EQUAL_UINT32(2, bridge.statusTimeouts());
}

void records_a_walk_without_the_watch_at_the_minimum_running_time() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 100);
    emit(bridge, 122000, 1, 36, 215);
    const auto live = bridge.session(122000);
    TEST_ASSERT_TRUE(live.has_value());
    TEST_ASSERT_TRUE(live->kind == WorkoutKind::Walk);
    TEST_ASSERT_EQUAL_UINT64(kMinimumWalkRunningMs, live->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 120.0, live->distanceM);
    TEST_ASSERT_EQUAL_INT(115, live->steps);
    TEST_ASSERT_TRUE(bridge.onPollResult(122000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.session(122000).has_value());
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    TEST_ASSERT_TRUE(bridge.tick(123000, false) == Action::StartScan);
    bridge.tick(722000, false);
    TEST_ASSERT_FALSE(bridge.session(722000).has_value());
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_TRUE(walk->shouldSave());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::R2Drop);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
}

void undersized_walk_is_marked_for_discard_on_status_timeout() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 0);
    emit(bridge, 121999, 1, 36, 110);
    TEST_ASSERT_TRUE(bridge.onPollResult(131999, true) == Action::ReleaseForR2Drop);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    bridge.tick(731999, false);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_EQUAL_UINT64(kMinimumWalkRunningMs - 1, walk->runningMs);
    TEST_ASSERT_TRUE(walk->kind == WorkoutKind::Walk);
    TEST_ASSERT_FALSE(walk->shouldSave());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::StatusTimeout);
}

void reconnect(Bridge& bridge, TimeMs now, bool subscribed = true) {
    TEST_ASSERT_TRUE(bridge.tick(now - 1000, subscribed) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(now, subscribed, ScanResult::Connected) == Action::Poll);
}

void status_timeout_resumes_the_same_run_after_seven_minutes() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 72, 1800, 1120, 250);
    emit(bridge, 59000, 1, 72, 1900, 1177, 263);
    TEST_ASSERT_TRUE(bridge.onPollResult(69000, true) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.sessionSuspended());
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    const auto suspension = bridge.takeWorkoutLinkEvent();
    TEST_ASSERT_TRUE(suspension.has_value());
    TEST_ASSERT_TRUE(suspension->change == WorkoutLinkChange::Suspended);
    TEST_ASSERT_TRUE(suspension->reason == WorkoutEnd::StatusTimeout);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
    const auto suspended = bridge.session(400000);
    // Stops at the last status packet (59 s); the silence until the timeout is not counted.
    TEST_ASSERT_EQUAL_UINT64(57000, suspended->runningMs);
    TEST_ASSERT_EQUAL_UINT64(69000, suspended->endMs);

    reconnect(bridge, 474000);
    emit(bridge, 474000, 15, 0, 0, 0, 0);
    TEST_ASSERT_EQUAL_UINT64(69000, bridge.session(474000)->endMs);
    emit(bridge, 474000, 1, 72, 1902, 1179, 263);
    TEST_ASSERT_FALSE(bridge.sessionSuspended());
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    const auto run = bridge.session(474000);
    TEST_ASSERT_EQUAL_UINT64(2000, run->startMs);
    TEST_ASSERT_EQUAL_UINT64(59000, run->runningMs);  // 57 s + 2 s from the R2 counter
    TEST_ASSERT_EQUAL_UINT32(1, run->resumes);
    TEST_ASSERT_EQUAL_UINT64(405000, run->gapMs);
    const auto resumed = bridge.takeWorkoutLinkEvent();
    TEST_ASSERT_TRUE(resumed.has_value());
    TEST_ASSERT_TRUE(resumed->change == WorkoutLinkChange::Resumed);
    TEST_ASSERT_EQUAL_UINT64(405000, resumed->gap.elapsedMs);
    TEST_ASSERT_EQUAL_INT(2, resumed->gap.runningS);
    TEST_ASSERT_EQUAL_INT(0, resumed->gap.distanceM);
}

void resume_adds_counter_deltas_once_then_integrates_normally() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 72, 100, 500, 60);
    emit(bridge, 3000, 1, 72, 102, 501, 60);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, false) == Action::ReleaseForR2Drop);
    reconnect(bridge, 64000);
    emit(bridge, 64000, 1, 72, 192, 561, 75);
    emit(bridge, 65000, 1, 72, 194, 562, 75);
    const auto run = bridge.session(65000);
    TEST_ASSERT_EQUAL_UINT64(62000, run->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 154.0, run->distanceM);
    TEST_ASSERT_EQUAL_INT(94, run->steps);
    TEST_ASSERT_EQUAL_UINT32(1, run->resumes);
    TEST_ASSERT_EQUAL_UINT64(61000, run->gapMs);

    TEST_ASSERT_TRUE(bridge.onPollResult(65000, false) == Action::ReleaseForR2Drop);
    reconnect(bridge, 76000);
    emit(bridge, 76000, 1, 72, 90, 532, 72); // All counters moved backwards within tolerance.
    const auto secondResume = bridge.session(76000);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    TEST_ASSERT_EQUAL_UINT64(62000, secondResume->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 154.0, secondResume->distanceM);
    TEST_ASSERT_EQUAL_INT(94, secondResume->steps);
    TEST_ASSERT_EQUAL_UINT32(2, secondResume->resumes);
    TEST_ASSERT_EQUAL_UINT64(72000, secondResume->gapMs);
}

void restarted_counters_close_at_the_drop_and_running_starts_a_new_session() {
    for (const bool timeRestarted : {true, false}) {
        Bridge bridge;
        connect(bridge);
        emit(bridge, 2000, 1, 72, 1800, 1177, 250);
        TEST_ASSERT_TRUE(bridge.onPollResult(12000, true) == Action::ReleaseForR2Drop);
        reconnect(bridge, 421000);
        emit(bridge, 421000, 1, 72, 10, timeRestarted ? 5 : 1177, timeRestarted ? 250 : 5);
        const auto finished = bridge.takeFinishedWorkout();
        TEST_ASSERT_TRUE(finished.has_value());
        TEST_ASSERT_TRUE(finished->reason == WorkoutEnd::StatusTimeout);
        TEST_ASSERT_EQUAL_UINT64(12000, finished->endMs);
        TEST_ASSERT_EQUAL_UINT32(0, finished->resumes);
        const auto closed = bridge.takeWorkoutLinkEvent();
        TEST_ASSERT_TRUE(closed && closed->change == WorkoutLinkChange::CountersRestarted);
        TEST_ASSERT_EQUAL_UINT64(421000, bridge.session(421000)->startMs);
        TEST_ASSERT_EQUAL_INT(0, bridge.session(421000)->steps);
    }
}

void watch_join_during_suspension_splits_the_walk_on_resume() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 100, 20, 5);
    emit(bridge, 122000, 1, 36, 260, 140, 17);
    TEST_ASSERT_TRUE(bridge.onPollResult(122000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.tick(123000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(124000, true, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Walk);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    reconnect(bridge, 134000);
    emit(bridge, 134000, 1, 36, 262, 142, 17);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::WatchJoined);
    TEST_ASSERT_EQUAL_UINT64(134000, walk->endMs);
    TEST_ASSERT_EQUAL_UINT64(122000, walk->runningMs);
    TEST_ASSERT_EQUAL_UINT32(1, walk->resumes);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
}

void watch_leave_during_suspension_applies_on_resume_in_both_modes() {
    for (const bool ksFitRelease : {false, true}) {
        Bridge bridge{ksFitRelease};
        connect(bridge);
        emit(bridge, 2000, 1, 72, 1800, 1177, 250);
        TEST_ASSERT_TRUE(bridge.onPollResult(3000, false) == Action::ReleaseForR2Drop);
        reconnect(bridge, 40000, false);
        TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
        TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());

        emit(bridge, 40000, 1, 72, 1830, 1187, 252);
        const auto run = bridge.takeFinishedWorkout();
        TEST_ASSERT_TRUE(run.has_value());
        TEST_ASSERT_TRUE(run->reason == WorkoutEnd::WatchLeft);
        TEST_ASSERT_EQUAL_UINT64(40000, run->endMs);
        TEST_ASSERT_EQUAL_UINT32(1, run->resumes);
        if (ksFitRelease) {
            TEST_ASSERT_FALSE(bridge.sessionKind().has_value());
            TEST_ASSERT_TRUE(bridge.onPollResult(40000, true) == Action::ReleaseForWatch);
        } else {
            TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Walk);
        }
    }
}

void idle_walk_can_end_on_resume() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 100, 20, 5);
    emit(bridge, 122000, 0, 0, 260, 140, 17);
    TEST_ASSERT_TRUE(bridge.onPollResult(123000, false) == Action::ReleaseForR2Drop);
    reconnect(bridge, 303000, false);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    emit(bridge, 303000, 0, 0, 260, 140, 17);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::BeltIdle);
    TEST_ASSERT_EQUAL_UINT64(303000, walk->endMs);
    TEST_ASSERT_EQUAL_UINT32(1, walk->resumes);
    TEST_ASSERT_FALSE(bridge.sessionKind().has_value());
}

void failed_reconnect_does_not_reset_the_drop_time_or_reason() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 72, 1800, 1177, 250);
    TEST_ASSERT_TRUE(bridge.onPollResult(12000, true) == Action::ReleaseForR2Drop);
    reconnect(bridge, 610000);
    TEST_ASSERT_TRUE(bridge.onPollResult(610000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.sessionSuspended());
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    bridge.tick(612000, true);
    const auto run = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(run.has_value());
    TEST_ASSERT_TRUE(run->reason == WorkoutEnd::StatusTimeout);
    TEST_ASSERT_EQUAL_UINT64(12000, run->endMs);
    TEST_ASSERT_FALSE(bridge.sessionSuspended());
}

void suspended_workout_retries_every_ten_seconds_then_expires_and_backs_off() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 72, 1800, 1177, 250);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, false) == Action::ReleaseForR2Drop);
    for (TimeMs now = 3000; now < 603000; now += 10000) {
        const bool subscribed = now < 23000;
        TEST_ASSERT_TRUE(bridge.tick(now, subscribed) == Action::StartScan);
        TEST_ASSERT_TRUE(bridge.tick(now + 5000, subscribed, ScanResult::Failed) == Action::None);
        TEST_ASSERT_TRUE(bridge.tick(now + 9999, subscribed) == Action::None);
        TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
        TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    }
    TEST_ASSERT_TRUE(bridge.tick(603000, false) == Action::StartScan);
    const auto closed = bridge.takeWorkoutLinkEvent();
    TEST_ASSERT_TRUE(closed && closed->change == WorkoutLinkChange::WindowExpired);
    const auto finished = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(finished.has_value());
    TEST_ASSERT_TRUE(finished->reason == WorkoutEnd::R2Drop);
    TEST_ASSERT_EQUAL_UINT64(3000, finished->endMs);
    TEST_ASSERT_FALSE(bridge.session(603000).has_value());
    TEST_ASSERT_TRUE(bridge.tick(604000, false, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(614000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(615000, false, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(634999, false) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(635000, false) == Action::StartScan);
}

void ending_a_walk_waits_for_the_belt_to_stop_before_the_next_one() {
    Bridge bridge;
    connect(bridge, false);
    TEST_ASSERT_FALSE(bridge.endWorkout(1500));
    emit(bridge, 2000, 1, 36, 10);
    emit(bridge, 200000, 1, 36, 300);
    TEST_ASSERT_TRUE(bridge.endWorkout(200000));
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::User);
    TEST_ASSERT_EQUAL_UINT64(200000, walk->endMs);
    TEST_ASSERT_FALSE(bridge.resumeLeftMs(200000).has_value());

    emit(bridge, 201000, 1, 36, 310);
    emit(bridge, 260000, 1, 36, 400);
    TEST_ASSERT_FALSE(bridge.sessionKind().has_value());
    TEST_ASSERT_FALSE(bridge.endWorkout(260000));

    emit(bridge, 261000, 0, 0, 400);
    TEST_ASSERT_FALSE(bridge.sessionKind().has_value());
    emit(bridge, 262000, 1, 36, 405);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Walk);
    TEST_ASSERT_EQUAL_INT(0, bridge.session(262000)->steps);
}

void ending_a_suspended_workout_counts_down_then_closes_at_the_drop() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 72, 1800, 1177, 250);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.sessionSuspended());
    TEST_ASSERT_EQUAL_UINT64(600000, *bridge.resumeLeftMs(3000));
    TEST_ASSERT_EQUAL_UINT64(480000, *bridge.resumeLeftMs(123000));
    bridge.takeWorkoutLinkEvent();

    TEST_ASSERT_TRUE(bridge.endWorkout(123000));
    TEST_ASSERT_FALSE(bridge.sessionSuspended());
    TEST_ASSERT_FALSE(bridge.resumeLeftMs(123000).has_value());
    TEST_ASSERT_FALSE(bridge.takeWorkoutLinkEvent().has_value());
    const auto run = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(run.has_value());
    TEST_ASSERT_TRUE(run->reason == WorkoutEnd::User);
    TEST_ASSERT_EQUAL_UINT64(3000, run->endMs);

    // The treadmill comes back with the belt still moving: no resume and no new workout yet.
    TEST_ASSERT_TRUE(bridge.tick(130000, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(131000, true, ScanResult::Connected) == Action::Poll);
    emit(bridge, 131500, 1, 72, 1900, 1300, 270);
    TEST_ASSERT_FALSE(bridge.sessionKind().has_value());
    emit(bridge, 132000, 0, 0, 1900, 1300, 270);
    emit(bridge, 133000, 1, 72, 1905, 1301, 270);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
}

void ending_then_a_treadmill_restart_or_long_silence_starts_the_next_workout_while_running() {
    // Treadmill switched off and on: its counters restart, so the stop happened even if no stopped packet came.
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 10, 100, 50);
    emit(bridge, 200000, 1, 36, 300, 300, 80);
    TEST_ASSERT_TRUE(bridge.endWorkout(200000));
    TEST_ASSERT_TRUE(bridge.onPollResult(201000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(bridge.tick(240000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(241000, false, ScanResult::Connected) == Action::Poll);
    emit(bridge, 242000, 1, 36, 5, 2, 0);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Walk);

    // Same counters but over ten minutes without any packet: do not keep waiting for a stop.
    Bridge quiet;
    connect(quiet, false);
    emit(quiet, 2000, 1, 36, 10, 100, 50);
    emit(quiet, 200000, 1, 36, 300, 300, 80);
    TEST_ASSERT_TRUE(quiet.endWorkout(200000));
    TEST_ASSERT_TRUE(quiet.onPollResult(201000, false) == Action::ReleaseForR2Drop);
    TEST_ASSERT_TRUE(quiet.tick(800000, false) == Action::StartScan);
    TEST_ASSERT_TRUE(quiet.tick(801000, false, ScanResult::Connected) == Action::Poll);
    emit(quiet, 801500, 1, 36, 320, 320, 82);
    TEST_ASSERT_TRUE(quiet.sessionKind() == WorkoutKind::Walk);
}

void watch_splits_a_walk_into_a_run_then_a_new_walk_after_grace() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 10);
    emit(bridge, 122000, 1, 36, 130);
    TEST_ASSERT_TRUE(bridge.tick(122000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(122000, true) == Action::None);
    const auto firstWalk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(firstWalk.has_value());
    TEST_ASSERT_TRUE(firstWalk->kind == WorkoutKind::Walk);
    TEST_ASSERT_TRUE(firstWalk->shouldSave());
    TEST_ASSERT_TRUE(firstWalk->reason == WorkoutEnd::WatchJoined);
    TEST_ASSERT_EQUAL_INT(120, firstWalk->steps);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
    TEST_ASSERT_EQUAL_INT(0, bridge.session(122000)->steps);

    emit(bridge, 151999, 1, 72, 180);
    TEST_ASSERT_TRUE(bridge.tick(151999, false) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(151999, true) == Action::None);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
    TEST_ASSERT_TRUE(bridge.tick(152000, false) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(152000, true) == Action::None);
    const auto run = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(run.has_value());
    TEST_ASSERT_TRUE(run->kind == WorkoutKind::Run);
    TEST_ASSERT_TRUE(run->shouldSave());
    TEST_ASSERT_TRUE(run->reason == WorkoutEnd::WatchLeft);
    TEST_ASSERT_EQUAL_UINT64(30000, run->runningMs);
    TEST_ASSERT_EQUAL_INT(50, run->steps);

    emit(bridge, 153000, 1, 72, 182);
    const auto newWalk = bridge.session(154000);
    TEST_ASSERT_TRUE(newWalk.has_value());
    TEST_ASSERT_TRUE(newWalk->kind == WorkoutKind::Walk);
    TEST_ASSERT_EQUAL_UINT64(152000, newWalk->startMs);
    TEST_ASSERT_EQUAL_UINT64(2000, newWalk->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 4.0, newWalk->distanceM);
    TEST_ASSERT_EQUAL_INT(2, newWalk->steps);
}

void watch_starts_a_run_on_belt_motion_or_when_joining_a_paused_walk() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 0, 0, 0);
    TEST_ASSERT_FALSE(bridge.session(2000).has_value());
    emit(bridge, 3000, 1, 36, 15);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);

    Bridge paused;
    connect(paused, false);
    emit(paused, 2000, 1, 36, 0);
    emit(paused, 3000, 0, 0, 2);
    TEST_ASSERT_TRUE(paused.tick(4000, true) == Action::Poll);
    TEST_ASSERT_TRUE(paused.onPollResult(4000, true) == Action::None);
    const auto walk = paused.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_FALSE(walk->shouldSave());
    TEST_ASSERT_TRUE(paused.sessionKind() == WorkoutKind::Run);
    TEST_ASSERT_EQUAL_UINT64(0, paused.session(5000)->runningMs);
}

void brief_stop_keeps_the_walk_and_three_minutes_idle_ends_it_without_release() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 0);
    emit(bridge, 62000, 0, 0, 60);
    TEST_ASSERT_TRUE(bridge.onPollResult(62000, true) == Action::None);
    emit(bridge, 64000, 1, 36, 60);
    TEST_ASSERT_TRUE(bridge.onPollResult(64000, true) == Action::None);
    TEST_ASSERT_FALSE(bridge.takeFinishedWorkout().has_value());
    emit(bridge, 124000, 0, 0, 120);
    TEST_ASSERT_TRUE(bridge.onPollResult(124000, true) == Action::None);
    emit(bridge, 303999, 0, 0, 120);
    TEST_ASSERT_TRUE(bridge.onPollResult(303999, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Walk);
    TEST_ASSERT_TRUE(bridge.onPollResult(304000, true) == Action::None);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_EQUAL_UINT64(kMinimumWalkRunningMs, walk->runningMs);
    TEST_ASSERT_TRUE(walk->shouldSave());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::BeltIdle);
    TEST_ASSERT_FALSE(bridge.session(304000).has_value());
    TEST_ASSERT_TRUE(bridge.tick(305000, false) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.snapshot().r2 == R2State::ConnectedIdle);
}

void resuming_at_the_walk_idle_limit_starts_a_new_walk() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 0);
    emit(bridge, 122000, 0, 0, 120);
    emit(bridge, 301999, 0, 0, 120);
    TEST_ASSERT_TRUE(bridge.onPollResult(301999, true) == Action::None);
    // The next status can arrive before the poll loop checks the idle deadline.
    emit(bridge, 302000, 1, 36, 120);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_TRUE(walk.has_value());
    TEST_ASSERT_TRUE(walk->shouldSave());
    TEST_ASSERT_TRUE(walk->reason == WorkoutEnd::BeltIdle);
    const auto nextWalk = bridge.session(303000);
    TEST_ASSERT_TRUE(nextWalk.has_value());
    TEST_ASSERT_TRUE(nextWalk->kind == WorkoutKind::Walk);
    TEST_ASSERT_EQUAL_UINT64(302000, nextWalk->startMs);
}

void release_setting_can_be_changed_while_connected_or_blocked() {
    Bridge bridge;
    connect(bridge);
    emit(bridge, 2000, 1, 36, 0);
    emit(bridge, 3000, 0, 0, 1);
    TEST_ASSERT_TRUE(bridge.onPollResult(3000, true) == Action::None);
    emit(bridge, 184000, 0, 0, 1);
    TEST_ASSERT_TRUE(bridge.tick(184000, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(184000, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.sessionKind() == WorkoutKind::Run);
    bridge.setKsFitRelease(true);
    TEST_ASSERT_TRUE(bridge.onPollResult(184001, true) == Action::ReleaseForIdle);
    TEST_ASSERT_TRUE(bridge.tick(185000, true) == Action::None);
    bridge.setKsFitRelease(false);
    TEST_ASSERT_TRUE(bridge.tick(186000, true) == Action::StartScan);
}

void failed_autonomous_searches_back_off_and_subscription_retries_immediately() {
    Bridge bridge;
    TEST_ASSERT_TRUE(bridge.tick(0, false) == Action::StartScan);
    TimeMs now = 0;
    for (const TimeMs backoff : {10000, 20000, 40000, 60000, 60000}) {
        now += 1000;
        TEST_ASSERT_TRUE(bridge.tick(now, false, ScanResult::Failed) == Action::None);
        TEST_ASSERT_TRUE(bridge.tick(now + backoff - 1, false) == Action::None);
        now += backoff;
        TEST_ASSERT_TRUE(bridge.tick(now, false) == Action::StartScan);
    }
    TEST_ASSERT_TRUE(bridge.tick(now + 1000, false, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(now + 1001, true) == Action::StartScan);
    TEST_ASSERT_TRUE(bridge.tick(now + 2000, true, ScanResult::Failed) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(now + 11999, true) == Action::None);
    TEST_ASSERT_TRUE(bridge.tick(now + 12000, true) == Action::StartScan);
}

void advertising_retries_transient_failures_after_five_seconds() {
    AdvertisingRetry retry;
    TEST_ASSERT_TRUE(retry.due(0));
    retry.failed(0);
    TEST_ASSERT_FALSE(retry.due(4999));
    TEST_ASSERT_TRUE(retry.due(5000));
    retry.failed(5000);
    TEST_ASSERT_FALSE(retry.due(9999));
    TEST_ASSERT_TRUE(retry.due(10000));
    retry.started();
    TEST_ASSERT_TRUE(retry.due(10001));  // Ready to restart immediately after a disconnect.
}

void advertising_does_not_retry_permanent_failures() {
    AdvertisingRetry retry;
    retry.failed(0, false);
    TEST_ASSERT_FALSE(retry.due(20000));
}
}  // namespace

void workout_integrates_running_intervals_and_weighted_averages() {
    Workout workout;
    R2Status status{1, 3.6, 0, 0, 0, 0};
    TEST_ASSERT_TRUE(workout.sample(1000, status, 100));
    status.speedKmh = 7.2;
    TEST_ASSERT_FALSE(workout.sample(3000, status, 160));
    status.beltState = 0;
    workout.sample(4000, status, 0);
    status.beltState = 1;
    status.speedKmh = 3.6;
    workout.sample(9000, status, 120);
    const auto result = workout.finish(10000, WorkoutEnd::WatchLeft);
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_UINT64(4000, result->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 5.0, result->distanceM);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 4.5, result->avgKmh());
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 7.2, result->maxKmh);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 120.0, result->avgSpm());
}

void workout_starts_only_on_running_and_finishes_once() {
    Workout workout;
    R2Status status{0, 8.0, 0, 0, 0, 0};
    TEST_ASSERT_FALSE(workout.sample(100, status, 0));
    TEST_ASSERT_FALSE(workout.finish(200, WorkoutEnd::R2Drop).has_value());
    status.beltState = 1;
    status.speedKmh = 0;
    TEST_ASSERT_TRUE(workout.sample(500, status, 100));
    const auto result = workout.finish(500, WorkoutEnd::StatusTimeout);
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_UINT64(500, result->startMs);
    TEST_ASSERT_EQUAL_UINT64(500, result->endMs);
    TEST_ASSERT_TRUE(result->reason == WorkoutEnd::StatusTimeout);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 0.0, result->avgSpm());
    TEST_ASSERT_FALSE(workout.finish(600, WorkoutEnd::WatchLeft).has_value());
    TEST_ASSERT_TRUE(workout.sample(700, status, 100));
    const auto next = workout.finish(2200, WorkoutEnd::BeltIdle);
    TEST_ASSERT_TRUE(next.has_value());
    TEST_ASSERT_EQUAL_UINT64(700, next->startMs);
    TEST_ASSERT_EQUAL_UINT64(1500, next->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 0.0, next->distanceM);
}

void workout_keeps_last_raw_counters_after_reset() {
    Workout workout;
    R2Status status{1, 7.2, 120, 25, 900, 0};
    workout.sample(0, status, 100);
    status = R2Status{1, 7.2, 1, 0, 3, 0};
    workout.sample(1000, status, 100);
    status = R2Status{0, 0, 2, 1, 7, 0};
    workout.sample(2000, status, 0);
    const auto result = workout.finish(182001, WorkoutEnd::BeltIdle);
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_UINT64(2000, result->runningMs);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, 4.0, result->distanceM);
    TEST_ASSERT_EQUAL_INT(2, result->r2TimeS);
    TEST_ASSERT_EQUAL_INT(1, result->r2DistanceRaw);
    TEST_ASSERT_EQUAL_INT(7, result->steps);
}

void workout_link_metrics_follow_session_boundaries() {
    Bridge bridge;
    connect(bridge, false);
    emit(bridge, 2000, 1, 36, 10);
    TEST_ASSERT_EQUAL_UINT64(0, bridge.session(2000)->maxStatusGapMs);
    TEST_ASSERT_FALSE(bridge.session(2000)->r2RssiAvg().has_value());

    bridge.sampleR2Rssi(-80);
    emit(bridge, 4100, 1, 36, 20);
    bridge.sampleR2Rssi(-71);
    emit(bridge, 5100, 1, 36, 30);
    TEST_ASSERT_TRUE(bridge.tick(5100, true) == Action::Poll);
    TEST_ASSERT_TRUE(bridge.onPollResult(5100, true) == Action::None);
    const auto walk = bridge.takeFinishedWorkout();
    TEST_ASSERT_EQUAL_UINT64(2100, walk->maxStatusGapMs);
    TEST_ASSERT_EQUAL_INT(-80, walk->r2RssiMin);
    TEST_ASSERT_DOUBLE_WITHIN(0.001, -75.5, *walk->r2RssiAvg());

    const auto run = bridge.session(5300);
    TEST_ASSERT_EQUAL_UINT64(5300, run->endMs);
    TEST_ASSERT_EQUAL_UINT64(0, run->maxStatusGapMs);
    TEST_ASSERT_FALSE(run->r2RssiAvg().has_value());
    emit(bridge, 8400, 1, 72, 42);
    TEST_ASSERT_TRUE(bridge.onPollResult(18400, true) == Action::ReleaseForR2Drop);
    bridge.tick(618400, true);
    const auto finished = bridge.takeFinishedWorkout();
    TEST_ASSERT_EQUAL_UINT64(3300, finished->maxStatusGapMs);
    TEST_ASSERT_TRUE(finished->reason == WorkoutEnd::StatusTimeout);
}

static void chunked_writer_batches_and_handles_short_writes() {
    char scratch[64];
    ChunkedWriter writer(scratch, sizeof(scratch), 0, 2000, 8000);
    std::string out;
    uint64_t clock = 0;
    auto writeFn = [&out](const char* data, size_t len) -> WriteResult {
        const size_t take = std::min<size_t>(len, 7);
        out.append(data, take);
        return {WriteStatus::Ok, take};
    };
    auto nowFn = [&clock]() { return clock; };
    auto yieldFn = [&clock]() { clock += 5; };

    TEST_ASSERT_TRUE(writer.write("hello ", 6, writeFn, nowFn, yieldFn));
    TEST_ASSERT_TRUE(writer.write("world\n", 6, writeFn, nowFn, yieldFn));
    TEST_ASSERT_TRUE(writer.finish(writeFn, nowFn, yieldFn));
    TEST_ASSERT_EQUAL_STRING("c\r\nhello world\n\r\n0\r\n\r\n", out.c_str());
    TEST_ASSERT_EQUAL_UINT32(1, writer.metrics().chunksSent);
    TEST_ASSERT_TRUE(writer.metrics().shortWrites > 0);
    TEST_ASSERT_FALSE(writer.failed());
    // Double finish is refused.
    TEST_ASSERT_FALSE(writer.finish(writeFn, nowFn, yieldFn));
}

static void chunked_writer_splits_large_payload_and_aborts_on_failure_or_timeout() {
    char scratch[ChunkedWriter::kHeaderReserve + ChunkedWriter::kFooterReserve + 20];
    std::string decoded;
    std::string raw;
    uint64_t clock = 0;
    auto nowFn = [&clock]() { return clock; };
    auto yieldFn = [&clock]() { clock += 5; };

    {
        ChunkedWriter writer(scratch, sizeof(scratch), 0, 2000, 8000);
        const std::string payload = "0123456789abcdefghijKLMNO";
        auto writeFn = [&raw](const char* data, size_t len) -> WriteResult {
            raw.append(data, len);
            return {WriteStatus::Ok, len};
        };
        TEST_ASSERT_TRUE(writer.write(payload.data(), payload.size(), writeFn, nowFn, yieldFn));
        TEST_ASSERT_TRUE(writer.finish(writeFn, nowFn, yieldFn));
        TEST_ASSERT_EQUAL_STRING("14\r\n0123456789abcdefghij\r\n5\r\nKLMNO\r\n0\r\n\r\n", raw.c_str());
        TEST_ASSERT_EQUAL_UINT32(2, writer.metrics().chunksSent);
        (void)decoded;
    }

    {
        ChunkedWriter writer(scratch, sizeof(scratch), 0, 100, 500);
        int calls = 0;
        auto wouldBlock = [&calls](const char*, size_t) -> WriteResult {
            ++calls;
            return {WriteStatus::WouldBlock, 0};
        };
        const std::string big(30, 'x');
        TEST_ASSERT_FALSE(writer.write(big.data(), big.size(), wouldBlock, nowFn, yieldFn));
        TEST_ASSERT_TRUE(writer.failed());
        TEST_ASSERT_TRUE(writer.metrics().timedOut);
        TEST_ASSERT_TRUE(calls > 1);
        TEST_ASSERT_FALSE(writer.finish(wouldBlock, nowFn, yieldFn));
    }

    {
        ChunkedWriter writer(scratch, sizeof(scratch), 0, 1000, 5000);
        auto failWrite = [](const char*, size_t) -> WriteResult {
            return {WriteStatus::Failed, 0};
        };
        const std::string big(30, 'y');
        TEST_ASSERT_FALSE(writer.write(big.data(), big.size(), failWrite, nowFn, yieldFn));
        TEST_ASSERT_TRUE(writer.failed());
        TEST_ASSERT_FALSE(writer.metrics().timedOut);
    }
}

static void reverse_log_tail_handles_block_boundaries_and_partial_lines() {
    const std::string data = "line1\nline22\nline333\npartial";
    for (size_t blockSize = 1; blockSize <= data.size() + 2; ++blockSize) {
        std::string scratch(blockSize, '\0');
        auto readFn = [&data](size_t off, char* dst, size_t len) -> size_t {
            if (off >= data.size()) return 0;
            const size_t n = std::min(len, data.size() - off);
            std::memcpy(dst, data.data() + off, n);
            return n;
        };

        const auto p0 = findLogTailOffset(data.size(), 0, scratch.data(), scratch.size(), readFn);
        TEST_ASSERT_EQUAL_UINT32(data.size(), p0.offset);
        TEST_ASSERT_EQUAL_UINT32(0, p0.linesFound);

        const auto p1 = findLogTailOffset(data.size(), 1, scratch.data(), scratch.size(), readFn);
        TEST_ASSERT_EQUAL_UINT32(1, p1.linesFound);
        TEST_ASSERT_EQUAL_STRING("line333\npartial", data.c_str() + p1.offset);

        const auto p2 = findLogTailOffset(data.size(), 2, scratch.data(), scratch.size(), readFn);
        TEST_ASSERT_EQUAL_UINT32(2, p2.linesFound);
        TEST_ASSERT_EQUAL_STRING("line22\nline333\npartial", data.c_str() + p2.offset);

        const auto p5 = findLogTailOffset(data.size(), 5, scratch.data(), scratch.size(), readFn);
        TEST_ASSERT_EQUAL_UINT32(3, p5.linesFound);
        TEST_ASSERT_EQUAL_UINT32(0, p5.offset);
    }

    char scratch[8];
    const auto empty = findLogTailOffset(0, 10, scratch, sizeof(scratch), [](size_t, char*, size_t) { return size_t{0}; });
    TEST_ASSERT_EQUAL_UINT32(0, empty.offset);
    TEST_ASSERT_EQUAL_UINT32(0, empty.linesFound);
}

static void checkpoint_json_check_and_limit_parser() {
    TEST_ASSERT_TRUE(looksLikeJsonObjectLine("{\"kind\":\"run\"}\n", 15));
    TEST_ASSERT_TRUE(looksLikeJsonObjectLine("  {\"a\":1}\r\n", 11));
    TEST_ASSERT_FALSE(looksLikeJsonObjectLine("{\"kind\":\"run\"}", 14));
    TEST_ASSERT_FALSE(looksLikeJsonObjectLine("garbage\n", 8));
    TEST_ASSERT_FALSE(looksLikeJsonObjectLine("\n", 1));

    TEST_ASSERT_EQUAL_UINT32(50, parseByteLimit("", 50));
    TEST_ASSERT_EQUAL_UINT32(50, parseByteLimit("abc", 50));
    TEST_ASSERT_EQUAL_UINT32(0, parseByteLimit("0", 50));
    TEST_ASSERT_EQUAL_UINT32(40, parseByteLimit("40", 50));
    TEST_ASSERT_EQUAL_UINT32(50, parseByteLimit("999999999999", 50));
    TEST_ASSERT_EQUAL_UINT32(0, parseByteLimit("9", 0));
}

static void wifi_reconnect_backoff_doubles_and_resets() {
    WifiReconnectBackoff backoff;
    TEST_ASSERT_FALSE(backoff.shouldReconnect(0));
    backoff.onDown(1000);
    TEST_ASSERT_FALSE(backoff.shouldReconnect(10999));
    TEST_ASSERT_TRUE(backoff.shouldReconnect(11000));
    TEST_ASSERT_FALSE(backoff.shouldReconnect(30999));
    TEST_ASSERT_TRUE(backoff.shouldReconnect(31000));
    TEST_ASSERT_FALSE(backoff.shouldReconnect(70999));
    TEST_ASSERT_TRUE(backoff.shouldReconnect(71000));
    TEST_ASSERT_EQUAL_UINT64(60000, backoff.currentDelayMs());
    backoff.onUp();
    TEST_ASSERT_FALSE(backoff.isDown());
    TEST_ASSERT_FALSE(backoff.shouldReconnect(200000));
    backoff.onDown(200000);
    TEST_ASSERT_EQUAL_UINT64(10000, backoff.currentDelayMs());
}

static void connection_header_close_token_matching() {
    TEST_ASSERT_FALSE(connectionHeaderRequestsClose(nullptr));
    TEST_ASSERT_FALSE(connectionHeaderRequestsClose(""));
    TEST_ASSERT_FALSE(connectionHeaderRequestsClose("keep-alive"));
    TEST_ASSERT_FALSE(connectionHeaderRequestsClose("x-close, closed"));
    TEST_ASSERT_TRUE(connectionHeaderRequestsClose("close"));
    TEST_ASSERT_TRUE(connectionHeaderRequestsClose("Close"));
    TEST_ASSERT_TRUE(connectionHeaderRequestsClose("keep-alive, CLOSE"));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(parses_valid_r2_status);
    RUN_TEST(rejects_invalid_r2_status);
    RUN_TEST(tries_the_ks_remote_but_rejects_it_without_fe00);
    RUN_TEST(accepts_a_treadmill_with_a_different_name_and_verified_fe00);
    RUN_TEST(tries_candidates_once_in_descending_rssi_order);
    RUN_TEST(uses_the_saved_address_and_type_directly);
    RUN_TEST(matches_read_only_packets);
    RUN_TEST(matches_verified_rsc_bytes);
    RUN_TEST(halves_rsc_cadence_rounding_to_even_and_caps_it);
    RUN_TEST(cadence_handles_window_gap_and_counter_reset);
    RUN_TEST(subscription_starts_r2_and_running_updates_measurement);
    RUN_TEST(short_watch_gap_keeps_r2_polling_until_grace_expires);
    RUN_TEST(idle_release_requires_more_than_180_seconds_and_a_new_workout);
    RUN_TEST(running_packet_before_idle_decision_prevents_release);
    RUN_TEST(no_idle_release_before_running_and_a_resume_resets_idle);
    RUN_TEST(stall_and_unknown_state_keep_speed_and_last_cadence);
    RUN_TEST(non_running_states_zero_speed_and_cadence_and_hold_last_on_resume);
    RUN_TEST(in_flight_scan_connects_during_watch_grace);
    RUN_TEST(in_flight_scan_is_cancelled_at_watch_grace_expiry);
    RUN_TEST(ks_fit_retries_with_a_subscription_or_a_suspended_workout);
    RUN_TEST(ending_a_walk_waits_for_the_belt_to_stop_before_the_next_one);
    RUN_TEST(ending_a_suspended_workout_counts_down_then_closes_at_the_drop);
    RUN_TEST(ending_then_a_treadmill_restart_or_long_silence_starts_the_next_workout_while_running);
    RUN_TEST(no_first_status_times_out_ten_seconds_after_connection);
    RUN_TEST(valid_status_refreshes_timeout_and_silence_clears_speed);
    RUN_TEST(records_a_walk_without_the_watch_at_the_minimum_running_time);
    RUN_TEST(undersized_walk_is_marked_for_discard_on_status_timeout);
    RUN_TEST(status_timeout_resumes_the_same_run_after_seven_minutes);
    RUN_TEST(resume_adds_counter_deltas_once_then_integrates_normally);
    RUN_TEST(restarted_counters_close_at_the_drop_and_running_starts_a_new_session);
    RUN_TEST(watch_join_during_suspension_splits_the_walk_on_resume);
    RUN_TEST(watch_leave_during_suspension_applies_on_resume_in_both_modes);
    RUN_TEST(idle_walk_can_end_on_resume);
    RUN_TEST(failed_reconnect_does_not_reset_the_drop_time_or_reason);
    RUN_TEST(suspended_workout_retries_every_ten_seconds_then_expires_and_backs_off);
    RUN_TEST(watch_splits_a_walk_into_a_run_then_a_new_walk_after_grace);
    RUN_TEST(watch_starts_a_run_on_belt_motion_or_when_joining_a_paused_walk);
    RUN_TEST(brief_stop_keeps_the_walk_and_three_minutes_idle_ends_it_without_release);
    RUN_TEST(resuming_at_the_walk_idle_limit_starts_a_new_walk);
    RUN_TEST(release_setting_can_be_changed_while_connected_or_blocked);
    RUN_TEST(failed_autonomous_searches_back_off_and_subscription_retries_immediately);
    RUN_TEST(advertising_retries_transient_failures_after_five_seconds);
    RUN_TEST(advertising_does_not_retry_permanent_failures);
    RUN_TEST(workout_integrates_running_intervals_and_weighted_averages);
    RUN_TEST(workout_starts_only_on_running_and_finishes_once);
    RUN_TEST(workout_keeps_last_raw_counters_after_reset);
    RUN_TEST(workout_link_metrics_follow_session_boundaries);
    RUN_TEST(chunked_writer_batches_and_handles_short_writes);
    RUN_TEST(chunked_writer_splits_large_payload_and_aborts_on_failure_or_timeout);
    RUN_TEST(reverse_log_tail_handles_block_boundaries_and_partial_lines);
    RUN_TEST(checkpoint_json_check_and_limit_parser);
    RUN_TEST(wifi_reconnect_backoff_doubles_and_resets);
    RUN_TEST(connection_header_close_token_matching);
    return UNITY_END();
}
