#include <Arduino.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <NimBLEDevice.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <lwip/priv/tcp_priv.h>
#include <lwip/tcpip.h>

#ifdef USING_NIMBLE_ARDUINO_HEADERS
#include <nimble/porting/nimble/include/nimble/nimble_port.h>
#else
#include <nimble/nimble_port.h>
#endif

#include <Bridge.h>
#include <WifiHealth.h>
#include "Telemetry.h"
#include "ota_secret.h"
#include "wifi_secrets.h"

#include <lwip/sockets.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <type_traits>
#include <utility>

namespace {
using namespace treadpod;

static_assert(CONFIG_BT_NIMBLE_ROLE_CENTRAL && CONFIG_BT_NIMBLE_ROLE_OBSERVER &&
              CONFIG_BT_NIMBLE_ROLE_PERIPHERAL && CONFIG_BT_NIMBLE_MAX_CONNECTIONS >= 2,
              "TreadPod needs BLE central and peripheral roles and two simultaneous links");

constexpr char kDeviceName[] = "TreadPod";
constexpr char kHostname[] = "treadpod";
constexpr char kKyivTimezone[] = "EET-2EEST,M3.5.0/3,M10.5.0/4";
constexpr uint32_t kScanTimeoutMs = 10000;
constexpr TimeMs kConnectDeadlineMs = 15000;
constexpr TimeMs kTickIntervalMs = 1000;
constexpr TimeMs kRssiIntervalMs = 30000;
constexpr TimeMs kSearchLogIntervalMs = 30 * 60 * 1000;
constexpr uint32_t kDropProbeMs = 2000;

enum class WatchState { Disconnected, Connected, Subscribed };
NimBLEAdvertising* advertising = nullptr;
AdvertisingRetry advertisingRetry;
TimeMs maxLoopGap = 0;
std::atomic<uint32_t> httpRequests{0};
// Set by POST /workout/end on the Wi-Fi task, taken by the BLE loop that owns the bridge.
std::atomic<bool> endWorkoutRequested{false};
std::atomic<uint32_t> lastHttpMs{0};
std::atomic<int> wifiRssi{0};
std::atomic<uint32_t> wifiDisconnects{0};
std::atomic<uint8_t> wifiLastDisconnectReason{0};
std::atomic<uint32_t> wifiGotIpCount{0};
std::atomic<uint32_t> wifiLostIpCount{0};
std::atomic<uint32_t> wifiLastIpMs{0};
std::atomic<uint32_t> wifiReconnectAttempts{0};
std::atomic<uint32_t> mdnsRestarts{0};
std::atomic<uint32_t> httpListenerRestarts{0};
std::atomic<uint32_t> httpKeepAliveReuses{0};
std::atomic<uint32_t> httpKeepAliveEvictions{0};
std::atomic<uint32_t> wifiHeartbeatMs{0};
std::atomic<uint32_t> wifiMaxGapMs{0};
std::atomic<uint32_t> wifiStackHwmBytes{0};
std::atomic<uint32_t> loopStackHwmBytes{0};
std::atomic<uint32_t> gattStackHwmBytes{0};
std::atomic<uint32_t> idleHeapSampleMs{0};
std::atomic<uint32_t> idleHeapFree{0};
std::atomic<uint32_t> idleHeapInternalLargest{0};
std::atomic<uint32_t> idleHeapMinFree{UINT32_MAX};
std::atomic<uint32_t> lastScanResults{0};
std::atomic<uint32_t> maxScanResults{0};
std::atomic<bool> tcpSamplePending{false};
std::atomic<int> tcpActiveCount{-1};
std::atomic<int> tcpTimeWaitCount{-1};
std::atomic<uint32_t> tcpSampleMs{0};

void countTcpPcbsCallback(void*) {
    int active = 0;
    for (struct tcp_pcb* pcb = tcp_active_pcbs; pcb != nullptr; pcb = pcb->next) {
        ++active;
    }
    int tw = 0;
    for (struct tcp_pcb* pcb = tcp_tw_pcbs; pcb != nullptr; pcb = pcb->next) {
        ++tw;
    }
    tcpActiveCount.store(active, std::memory_order_relaxed);
    tcpTimeWaitCount.store(tw, std::memory_order_relaxed);
    tcpSampleMs.store(static_cast<uint32_t>(nowMs()), std::memory_order_relaxed);
    tcpSamplePending.store(false, std::memory_order_release);
}

void sampleTcpPcbs(uint32_t waitMs) {
    if (!tcpSamplePending.exchange(true, std::memory_order_acq_rel)) {
        if (tcpip_try_callback(countTcpPcbsCallback, nullptr) != ERR_OK) {
            tcpSamplePending.store(false, std::memory_order_release);
            return;
        }
    }
    if (waitMs == 0) {
        return;
    }
    const auto start = nowMs();
    while (tcpSamplePending.load(std::memory_order_acquire) && (nowMs() - start) < waitMs) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

void updateStackHwm(std::atomic<uint32_t>& target) {
    const auto bytes = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
    target.store(bytes, std::memory_order_relaxed);
}

// A single producer per counter. Use 100 ms buckets for the rolling 10 s totals.
class RecentEvents {
public:
    void add(TimeMs now) {
        const auto tick = static_cast<uint32_t>(now / kBucketMs);
        auto& bucket = buckets_[tick % buckets_.size()];
        if (bucket.tick.load() == tick) {
            ++bucket.count;
        } else {
            bucket.tick = UINT32_MAX;
            bucket.count = 1;
            bucket.tick = tick;
        }
    }

    unsigned count(TimeMs now) const {
        const auto tick = static_cast<uint32_t>(now / kBucketMs);
        unsigned sum = 0;
        for (const auto& bucket : buckets_) {
            const auto before = bucket.tick.load();
            const auto count = bucket.count.load();
            if (before != UINT32_MAX && tick - before < buckets_.size() && bucket.tick.load() == before) {
                sum += count;
            }
        }
        return sum;
    }

    void clear() {
        for (auto& bucket : buckets_) {
            bucket.tick = UINT32_MAX;
        }
    }

private:
    static constexpr unsigned kBucketMs = 100;
    struct Bucket {
        std::atomic<uint32_t> tick{UINT32_MAX};
        std::atomic<unsigned> count{0};
    };
    std::array<Bucket, 10000 / kBucketMs> buckets_;
};

RecentEvents recentHttp;

class WatchPeers : public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks {
public:
    bool allocate() {
        measurements_ = xQueueCreate(1, sizeof(Measurement));
        return measurements_ != nullptr;
    }

    void configure(NimBLECharacteristic* measurement) {
        measurement_ = measurement;
        ble_npl_event_init(&notifyEvent_, sendMeasurement, this);
    }

    WatchState state() const { return state_.load(); }
    unsigned subscribedHandles() const { return subscribedHandles_.load(); }
    unsigned connects() const { return connects_.load(); }
    unsigned disconnects() const { return disconnects_.load(); }

    void notify(const Measurement& payload) {
        xQueueOverwrite(measurements_, &payload);
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &notifyEvent_);
    }

private:
    struct Peer {
        uint16_t handle = BLE_HS_CONN_HANDLE_NONE;
        bool subscribed = false;
        bool connectReported = false;
    };

    void onConnect(NimBLEServer*, NimBLEConnInfo& conn) override {
        ++connects_;
        if (auto* peer = registerPeer(conn.getConnHandle())) {
            peer->connectReported = true;
            updateState();
        }
        logEvent("Watch connected, handle=%u", static_cast<unsigned>(conn.getConnHandle()));
    }

    void onDisconnect(NimBLEServer*, NimBLEConnInfo& conn, int reason) override {
        ++disconnects_;
        if (auto* peer = find(conn.getConnHandle())) {
            *peer = Peer{};
            updateState();
        }
        logEvent("Watch disconnected, handle=%u, reason=%d", static_cast<unsigned>(conn.getConnHandle()), reason);
    }

    void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo& conn, uint16_t value) override {
        const bool subscribed = (value & 1) != 0;
        const auto handle = conn.getConnHandle();
        if (auto* peer = subscribed ? registerPeer(handle) : find(handle)) {
            peer->subscribed = subscribed;
            // GATT clears the CCCD on teardown even when GAP suppresses an early disconnect.
            if (!subscribed && !peer->connectReported) {
                *peer = Peer{};
            }
            updateState();
        }
        logEvent("Watch %s, handle=%u", subscribed ? "subscribed to 0x2A53" : "unsubscribed",
                 static_cast<unsigned>(handle));
    }

    Peer* registerPeer(uint16_t handle) {
        auto* peer = find(handle);
        if (!peer) {
            peer = find(BLE_HS_CONN_HANDLE_NONE);
            if (peer) {
                peer->handle = handle;
            }
        }
        return peer;
    }

    Peer* find(uint16_t handle) {
        const auto peer = std::find_if(peers_.begin(), peers_.end(), [handle](const Peer& entry) {
            return entry.handle == handle;
        });
        return peer == peers_.end() ? nullptr : &*peer;
    }

    void updateState() {
        bool connected = false;
        unsigned subscribed = 0;
        for (const auto& peer : peers_) {
            connected |= peer.handle != BLE_HS_CONN_HANDLE_NONE;
            subscribed += peer.subscribed;
        }
        subscribedHandles_ = subscribed;
        state_ = subscribed ? WatchState::Subscribed
                            : connected ? WatchState::Connected : WatchState::Disconnected;
    }

    static void sendMeasurement(ble_npl_event* event) {
        auto& watch = *static_cast<WatchPeers*>(ble_npl_event_get_arg(event));
        Measurement payload;
        if (xQueueReceive(watch.measurements_, &payload, 0) == pdTRUE) {
            // CCCD changes, handle reuse, and the targeted sends all run on the host task.
            for (const auto& peer : watch.peers_) {
                if (peer.subscribed && !watch.measurement_->notify(payload.data(), payload.size(), peer.handle)) {
                    Serial.println("RSC notify failed");
                }
            }
        }
    }

    std::array<Peer, CONFIG_BT_NIMBLE_MAX_CONNECTIONS> peers_{};
    std::atomic<WatchState> state_{WatchState::Disconnected};
    std::atomic<unsigned> subscribedHandles_{0};
    std::atomic<unsigned> connects_{0};
    std::atomic<unsigned> disconnects_{0};
    QueueHandle_t measurements_ = nullptr;
    NimBLECharacteristic* measurement_ = nullptr;
    ble_npl_event notifyEvent_{};
};

WatchPeers watchPeers;

std::optional<Timestamp> workoutStart;
struct WorkoutDrop {
    Timestamp stamp;
    uint32_t requests;
};
std::optional<WorkoutDrop> workoutDrop;
uint32_t httpAtWorkoutStart = 0;
uint32_t workoutSequence = 0;

void recordWorkoutEvents(Bridge& bridge, Timestamp stamp) {
    const auto requests = httpRequests.load();
    if (const auto event = bridge.takeWorkoutLinkEvent()) {
        switch (event->change) {
            case WorkoutLinkChange::Suspended:
                workoutDrop = WorkoutDrop{stamp, requests};
                logPromptly("Workout suspended, reason=%s", workoutEndName(event->reason));
                break;
            case WorkoutLinkChange::Resumed:
                workoutDrop.reset();
                logPromptly("Workout resumed after %.3f s, +%d s +%d m from R2 counters",
                            event->gap.elapsedMs / 1000.0, event->gap.runningS, event->gap.distanceM);
                break;
            case WorkoutLinkChange::WindowExpired:
                logPromptly("Workout closed after drop: window expired");
                break;
            case WorkoutLinkChange::CountersRestarted:
                logPromptly("Workout closed after drop: counters restarted");
                break;
        }
    }
    if (auto summary = bridge.takeFinishedWorkout()) {
        const auto end = workoutDrop.value_or(WorkoutDrop{stamp, requests});
        summary->httpRequests = end.requests - httpAtWorkoutStart;
        queueWorkout({*summary, workoutStart.value_or(Timestamp{summary->startMs, 0}), end.stamp, workoutSequence});
        if (summary->shouldSave()) {
            logPromptly("Workout ended, kind=%s, reason=%s", workoutKindName(summary->kind), workoutEndName(summary->reason));
        } else {
            logPromptly("walk dropped, %llu s", static_cast<unsigned long long>(summary->runningMs / 1000));
        }
        workoutStart.reset();
        workoutDrop.reset();
    }
    if (const auto kind = bridge.sessionKind(); kind && !workoutStart) {
        ++workoutSequence;
        workoutStart = stamp;
        httpAtWorkoutStart = requests;
        logPromptly("Workout started, kind=%s", workoutKindName(*kind));
    }
}

std::optional<WorkoutRecord> openWorkout(const Bridge& bridge, Timestamp stamp) {
    if (auto current = bridge.session(stamp.uptimeMs)) {
        const auto end = workoutDrop.value_or(WorkoutDrop{stamp, httpRequests.load()});
        current->httpRequests = end.requests - httpAtWorkoutStart;
        return WorkoutRecord{*current, workoutStart.value_or(Timestamp{current->startMs, 0}), end.stamp, workoutSequence};
    }
    return std::nullopt;
}

class R2Link : private NimBLEScanCallbacks, private NimBLEClientCallbacks {
public:
    bool allocate() {
        packetQueue_ = xQueueCreate(16, sizeof(Packet));
        packetMutex_ = xSemaphoreCreateMutex();
        connectionUpdates_ = xQueueCreate(1, sizeof(ConnectionUpdate));
        discoveryResults_ = xQueueCreate(1, sizeof(DiscoveryResult));
        return packetQueue_ && packetMutex_ && connectionUpdates_ && discoveryResults_ &&
               xTaskCreate(discoveryTask, "R2 GATT", 4096, this, 1, &discoveryTask_) == pdPASS;
    }

    bool configure() {
        if (!client_) {
            client_ = NimBLEDevice::createClient();
            if (!client_) {
                return false;
            }
            client_->setClientCallbacks(this, false);
            client_->setConnectTimeout(5000);
            // The bridge owns retries so a 0x3e disconnect always produces a terminal callback.
            client_->setConnectRetries(0);
            ble_npl_event_init(&endedEvent_, reportEnded, this);
            ble_npl_event_init(&closeEvent_, closeConnection, this);
        }
        scanner_ = NimBLEDevice::getScan();
        scanner_->setActiveScan(true);
        scanner_->setScanCallbacks(this);
        return true;
    }

    void startScan(bool resumeWorkout = false) {
        if (resumeWorkout && stage_ == Stage::Closing) {
            scanAfterClose_ = true;
            return;
        }
        if (stage_ != Stage::Idle) {
            // The previous link is still closing. Let the bridge retry.
            scanResult_ = ScanResult::Failed;
            return;
        }
        const auto binding = treadmillBinding();
        searchRevision_ = binding.revision;
        const auto plan = planTreadmillSearch(binding.saved);
        const auto* address = std::get_if<TreadmillAddress>(&plan);
        usingSavedAddress_ = address != nullptr;
        if (address) {
            candidate_ = {*address, {}, 0};
            connectCandidate();
            return;
        }

        scanEnded_ = false;
        if (!scanner_->start(kScanTimeoutMs, false, false)) {
            fail("could not start scan");
            return;
        }
        scanPending_ = true;
        stage_ = Stage::Scanning;
    }

    void service(const Snapshot& snapshot, bool subscribed) {
        auto event = ConnectionEvent::None;
        ConnectionUpdate update;
        if (xQueueReceive(connectionUpdates_, &update, 0) == pdTRUE && update.attempt == attempt_.load()) {
            event = update.event;
            if (event == ConnectionEvent::Ended) {
                attemptPending_ = false;
                writer_ = nullptr;
                reportDisconnected(snapshot, subscribed);
            }
        }
        if (scanEnded_.load()) {
            scanPending_ = false;
        }

        DiscoveryResult discovery;
        if (discoveryPending_ && xQueueReceive(discoveryResults_, &discovery, 0) == pdTRUE) {
            discoveryPending_ = false;
            if (stage_ == Stage::Discovering) {
                if (discovery.writer && client_->isConnected() && attemptPending_) {
                    writer_ = discovery.writer;
                    stage_ = Stage::Ready;
                    scanResult_ = ScanResult::Connected;
                    nextRssi_ = nowMs();
                    searchStreak_ = 0;
                    droppedAddress_.reset();
                    const auto address = candidateAddress().toString();
                    Serial.printf("R2 connected to %s (read-only FE00)\n", address.c_str());
                    logEvent("R2 found %s (read-only FE00)", address.c_str());
                    if (!usingSavedAddress_) {
                        rememberTreadmill(candidate_, searchRevision_);
                        candidates_ = {};
                    }
                } else {
                    rejectAttempt(discovery.failure ? discovery.failure : "connection dropped during discovery");
                }
            }
        }

        switch (stage_) {
            case Stage::Scanning:
                if (!scanPending_) {
                    // NimBLE has merged the advertisements and active-scan responses.
                    const NimBLEUUID fe00(uint16_t{0xfe00});
                    const auto results = scanner_->getResults();
                    const auto count = static_cast<uint32_t>(results.getCount());
                    lastScanResults.store(count, std::memory_order_relaxed);
                    uint32_t prevMax = maxScanResults.load(std::memory_order_relaxed);
                    while (count > prevMax && !maxScanResults.compare_exchange_weak(prevMax, count, std::memory_order_relaxed)) {
                    }
                    for (const auto* device : results) {
                        const auto address = device->getAddress();
                        TreadmillCandidate candidate{{{}, address.getType()}, device->getName(), device->getRSSI()};
                        const auto* bytes = address.getVal();
                        std::reverse_copy(bytes, bytes + candidate.address.bytes.size(), candidate.address.bytes.begin());
                        candidates_.add(std::move(candidate), device->isAdvertisingService(fe00));
                    }
                    scanner_->clearResults();
                    connectNextCandidate();
                }
                break;
            case Stage::DropProbe:
                if (!scanPending_) {
                    const NimBLEAddress target(probeAddress_->bytes.data(), probeAddress_->type);
                    const auto* device = scanner_->getResults().getDevice(target);
                    if (device) {
                        logEvent("R2 after drop: advertising, RSSI=%d", device->getRSSI());
                    } else {
                        logEvent("R2 after drop: not advertising (off or held by another central)");
                    }
                    scanner_->clearResults();
                    probeAddress_.reset();
                    stage_ = Stage::Idle;
                    scanResult_ = ScanResult::Failed;
                }
                break;
            case Stage::Connecting:
                if (event == ConnectionEvent::Ended) {
                    rejectAttempt("connection failed");
                } else if (nowMs() >= connectDeadline_) {
                    rejectAttempt("connection timed out");
                } else if (event == ConnectionEvent::Connected) {
                    stage_ = Stage::Discovering;
                    discoveryPending_ = true;
                    xTaskNotifyGive(discoveryTask_);
                }
                break;
            case Stage::Discovering:
                if (event == ConnectionEvent::Ended) {
                    rejectAttempt("connection dropped during discovery");
                }
                break;
            case Stage::Closing:
                finishClosing();
                break;
            case Stage::Idle:
            case Stage::Ready:
                break;
        }
    }

    ScanResult takeScanResult() { return std::exchange(scanResult_, ScanResult::Pending); }
    unsigned connects() const { return connects_.load(); }
    unsigned drops() const { return drops_.load(); }
    unsigned searchFailures() const { return searchFailures_; }
    std::optional<int> rssi() const {
        return stage_ == Stage::Ready && client_->isConnected() ? rssi_ : std::nullopt;
    }

    void reportDisconnected(const Snapshot& snapshot, bool subscribed) {
        if (stage_ == Stage::Ready && !client_->isConnected() && !dropLogged_) {
            xSemaphoreTake(packetMutex_, portMAX_DELAY);
            const auto lastStatus = lastStatusAt_;
            const auto now = nowMs();
            xSemaphoreGive(packetMutex_);
            logDrop(now, false, lastStatus, snapshot, subscribed);
        }
    }

    void drainPackets(Bridge& bridge) {
        const auto state = bridge.snapshot().r2;
        if (bridge.sessionSuspended() && state != R2State::ConnectedIdle && state != R2State::Running) {
            return; // Keep early notifications until the bridge accepts the connection.
        }
        xSemaphoreTake(packetMutex_, portMAX_DELAY);
        applyQueuedPackets(bridge);
        xSemaphoreGive(packetMutex_);
    }

    Action poll(Bridge& bridge, bool subscribed) {
        const auto now = nowMs();
        std::optional<int> rssiSample;
        if (stage_ == Stage::Ready && client_->isConnected() && now >= nextRssi_) {
            nextRssi_ = now + kRssiIntervalMs;
            if (const int sample = client_->getRssi()) {
                rssi_ = sample;
                rssiSample = sample;
            }
        }
        bool success = false;
        if (writer_ && client_->isConnected()) {
            recentPolls_.add(nowMs());
            success = writer_->writeValue(kAskStats.data(), kAskStats.size(), false);
            if (success) {
                recentWritesOk_.add(nowMs());
            }
        }
        // A status queued before this decision must take effect before timeout or idle release.
        xSemaphoreTake(packetMutex_, portMAX_DELAY);
        applyQueuedPackets(bridge);
        if (rssiSample) {
            bridge.sampleR2Rssi(*rssiSample);
        }
        const auto stamp = captureTimestamp();
        const auto lastStatus = lastStatusAt_;
        const auto before = bridge.snapshot();
        const auto action = bridge.onPollResult(stamp.uptimeMs, success);
        xSemaphoreGive(packetMutex_);
        if (action == Action::ReleaseForR2Drop && !dropLogged_) {
            logDrop(stamp.uptimeMs, success, lastStatus, before, subscribed);
        }
        recordWorkoutEvents(bridge, stamp);
        return action;
    }

    void close() {
        scanResult_ = ScanResult::Pending;
        scanAfterClose_ = false;
        tryNextCandidate_ = false;
        candidates_ = {};
        probeAddress_.reset();
        if (stage_ == Stage::Idle || stage_ == Stage::Closing) {
            return;
        }
        stage_ = Stage::Closing;
        writer_ = nullptr;
        finishClosing();
    }

private:
    enum class Stage { Idle, Scanning, Connecting, Discovering, Ready, DropProbe, Closing };
    enum class ConnectionEvent { None, Connected, Ended };
    struct ConnectionUpdate {
        uint32_t attempt;
        ConnectionEvent event;
    };
    struct DiscoveryResult {
        NimBLERemoteCharacteristic* writer;
        const char* failure;
    };
    struct Packet {
        Timestamp stamp;
        uint8_t bytes[kStatusSize];
    };

    void logDrop(TimeMs now, bool timeout, std::optional<TimeMs> lastStatus, const Snapshot& before, bool subscribed) {
        dropLogged_ = true;
        droppedAddress_ = candidate_.address;
        const int gapReason = disconnectReason_.load();
        const int64_t statusAge = lastStatus ? static_cast<int64_t>(now - *lastStatus) : -1;
        int64_t httpAge = -1;
        if (httpRequests.load()) {
            const auto lastRequest = lastHttpMs.load();
            httpAge = static_cast<uint32_t>(nowMs() - lastRequest);
        }
        logPromptly("R2 %s gap_reason=%d tx/ok/rx10=%u/%u/%u loop_ms=%llu adv=%d wifi=%d status_ms=%lld r2=%d "
                    "watch=%d belt=%d kmh=%.1f http_ms=%lld http10=%u heap=%u min=%u lg=%u tw=%d act=%d",
                    timeout ? "status_timeout" : "r2_drop", gapReason, recentPolls_.count(now),
                    recentWritesOk_.count(now), recentStatus_.count(now),
                    static_cast<unsigned long long>(std::exchange(maxLoopGap, 0)), advertising != nullptr, wifiRssi.load(),
                    static_cast<long long>(statusAge), rssi_.value_or(0),
                    subscribed, before.beltState ? static_cast<int>(*before.beltState) : -1, before.speedKmh,
                    static_cast<long long>(httpAge), recentHttp.count(nowMs()),
                    static_cast<unsigned>(esp_get_free_heap_size()), static_cast<unsigned>(esp_get_minimum_free_heap_size()),
                    static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                    tcpTimeWaitCount.load(std::memory_order_relaxed),
                    tcpActiveCount.load(std::memory_order_relaxed));
    }

    void applyQueuedPackets(Bridge& bridge) {
        Packet packet;
        while (xQueueReceive(packetQueue_, &packet, 0) == pdTRUE) {
            if (bridge.onPacket(packet.stamp.uptimeMs, packet.bytes, sizeof(packet.bytes))) {
                recordWorkoutEvents(bridge, packet.stamp);
            }
        }
    }

    void onScanEnd(const NimBLEScanResults&, int) override { scanEnded_ = true; }
    void onConnect(NimBLEClient*) override {
        ++connects_;
        const ConnectionUpdate update{attempt_.load(), ConnectionEvent::Connected};
        xQueueOverwrite(connectionUpdates_, &update);
    }
    void onConnectFail(NimBLEClient*, int) override { deferEnded(); }
    void onDisconnect(NimBLEClient*, int reason) override {
        const bool dropped = closingAttempt_.load() != attempt_.load();
        if (dropped) {
            disconnectReason_ = reason;
            ++drops_;
        }
        deferEnded();
    }

    void deferEnded() {
        // The library clears its connection state after onDisconnect returns.
        endedAttempt_ = attempt_.load();
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &endedEvent_);
    }

    static void reportEnded(ble_npl_event* event) {
        auto& link = *static_cast<R2Link*>(ble_npl_event_get_arg(event));
        const ConnectionUpdate update{link.endedAttempt_, ConnectionEvent::Ended};
        xQueueOverwrite(link.connectionUpdates_, &update);
    }

    static void closeConnection(ble_npl_event* event) {
        auto& link = *static_cast<R2Link*>(ble_npl_event_get_arg(event));
        const auto attempt = link.attempt_.load();
        if (attempt != link.closingAttempt_.load() || attempt == link.endedAttempt_) {
            return;
        }
        if (link.client_->isConnected()) {
            link.client_->disconnect();
        } else if (link.client_->getConnHandle() == BLE_HS_CONN_HANDLE_NONE) {
            // GAP owns the link before the client receives its handle.
            const auto peer = link.client_->getPeerAddress();
            ble_gap_conn_desc conn;
            if (ble_gap_conn_find_by_addr(peer.getBase(), &conn) == 0 && conn.role == BLE_GAP_ROLE_MASTER) {
                ble_gap_terminate(conn.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            } else if (attempt != link.cancelledAttempt_ && ble_gap_conn_active() && link.client_->cancelConnect()) {
                link.cancelledAttempt_ = attempt;
            }
        }
    }

    NimBLEAddress candidateAddress() const {
        return NimBLEAddress(candidate_.address.bytes.data(), candidate_.address.type);
    }

    void connectNextCandidate() {
        // The completed scan contributes each address once. Consuming it keeps rejections out of this search.
        if (auto next = candidates_.takeNext()) {
            candidate_ = std::move(*next);
            connectCandidate();
        } else {
            fail("no matching treadmill (KS Fit connected or treadmill off?)");
        }
    }

    void connectCandidate() {
        const auto address = candidateAddress();
        xSemaphoreTake(packetMutex_, portMAX_DELAY);
        xQueueReset(packetQueue_);
        lastStatusAt_.reset();
        recentStatus_.clear();
        xSemaphoreGive(packetMutex_);
        recentPolls_.clear();
        recentWritesOk_.clear();
        rssi_.reset();
        dropLogged_ = false;
        disconnectReason_ = 0;
        ++attempt_;
        connectDeadline_ = nowMs() + kConnectDeadlineMs;
        if (!client_->connect(address, true, true, false)) {
            rejectAttempt("could not start connection");
            return;
        }
        attemptPending_ = true;
        stage_ = Stage::Connecting;
    }

    static void discoveryTask(void* context) {
        auto& link = *static_cast<R2Link*>(context);
        for (;;) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            const auto result = link.discover();
            updateStackHwm(gattStackHwmBytes);
            xQueueSend(link.discoveryResults_, &result, 0);
        }
    }

    DiscoveryResult discover() {
        // NimBLE's discovery and CCCD APIs block. Keep the watch's 1 Hz loop independent.
        auto* service = client_->getService("FE00");
        auto* notify = service ? service->getCharacteristic("FE01") : nullptr;
        auto* writer = service ? service->getCharacteristic("FE02") : nullptr;
        const TreadmillService profile{service != nullptr, notify && notify->canNotify(),
                                       writer && writer->canWriteNoResponse()};
        switch (checkTreadmillService(profile)) {
            case TreadmillServiceCheck::NoFe00: return {nullptr, "no FE00"};
            case TreadmillServiceCheck::InvalidCharacteristics: return {nullptr, "invalid FE01 or FE02"};
            case TreadmillServiceCheck::Accepted: break;
        }
        if (!notify->getDescriptor(NimBLEUUID(uint16_t{0x2902}))) {
            return {nullptr, "missing FE01 CCCD"};
        }
        const bool subscribed = notify->subscribe(true, [this](NimBLERemoteCharacteristic*, uint8_t* data,
                                                               size_t size, bool) {
            if (size == kStatusSize) {
                xSemaphoreTake(packetMutex_, portMAX_DELAY);
                Packet packet{captureTimestamp(), {}};
                if (parseStatus(data, size)) {
                    lastStatusAt_ = packet.stamp.uptimeMs;
                    recentStatus_.add(packet.stamp.uptimeMs);
                }
                std::copy_n(data, size, packet.bytes);
                if (xQueueSend(packetQueue_, &packet, 0) != pdTRUE) {
                    Packet oldest;
                    xQueueReceive(packetQueue_, &oldest, 0);
                    xQueueSend(packetQueue_, &packet, 0);
                }
                xSemaphoreGive(packetMutex_);
            }
        });
        return subscribed ? DiscoveryResult{writer, nullptr} : DiscoveryResult{nullptr, "FE01 subscription failed"};
    }

    void rejectAttempt(const char* reason) {
        if (usingSavedAddress_) {
            fail(reason);
        } else {
            tryNextCandidate_ = true;
            stage_ = Stage::Closing;
        }
    }

    void fail(const char* message) {
        ++searchFailures_;
        const auto stamp = captureTimestamp();
        if (++searchStreak_ == 1) {
            searchStart_ = stamp;
            lastSearchLog_ = stamp.uptimeMs;
            logEvent("R2 not found: %s", message);
        } else if (stamp.uptimeMs - lastSearchLog_ >= kSearchLogIntervalMs) {
            lastSearchLog_ = stamp.uptimeMs;
            char iso[26], since[32];
            auto start = searchStart_;
            if (!start.wallTime && stamp.wallTime) {
                start.wallTime = stamp.wallTime - static_cast<std::time_t>((stamp.uptimeMs - start.uptimeMs) / 1000);
            }
            formatLocalTime(start, iso);
            if (*iso) {
                std::snprintf(since, sizeof(since), "%.5s", iso + 11);
            } else {
                std::snprintf(since, sizeof(since), "uptime %llu s",
                              static_cast<unsigned long long>(searchStart_.uptimeMs / 1000));
            }
            logEvent("R2 still not found, %u attempts since %s", searchStreak_, since);
        }
        close();
        if (droppedAddress_) {
            probeAddress_ = std::exchange(droppedAddress_, std::nullopt);
            if (stage_ == Stage::Idle) {
                startDropProbe();
            }
        } else {
            scanResult_ = ScanResult::Failed;
        }
    }

    void startDropProbe() {
        scanEnded_ = false;
        if (scanner_->start(kDropProbeMs, false, false)) {
            scanPending_ = true;
            stage_ = Stage::DropProbe;
        } else {
            probeAddress_.reset();
            scanResult_ = ScanResult::Failed;
            logEvent("R2 after drop: advertising scan could not start");
        }
    }

    void finishClosing() {
        if (attemptPending_) {
            closingAttempt_ = attempt_.load();
            ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &closeEvent_);
        } else if (!discoveryPending_ && !scanPending_) {
            stage_ = Stage::Idle;
            if (std::exchange(tryNextCandidate_, false)) {
                connectNextCandidate();
            } else if (probeAddress_) {
                startDropProbe();
            } else if (std::exchange(scanAfterClose_, false)) {
                startScan();
            }
        }
    }

    NimBLEScan* scanner_ = nullptr;
    NimBLEClient* client_ = nullptr;
    NimBLERemoteCharacteristic* writer_ = nullptr;
    QueueHandle_t packetQueue_ = nullptr;
    SemaphoreHandle_t packetMutex_ = nullptr;
    QueueHandle_t connectionUpdates_ = nullptr;
    QueueHandle_t discoveryResults_ = nullptr;
    TaskHandle_t discoveryTask_ = nullptr;
    TreadmillCandidates candidates_;
    TreadmillCandidate candidate_{};
    std::atomic<bool> scanEnded_{false};
    std::atomic<uint32_t> attempt_{0};
    std::atomic<uint32_t> closingAttempt_{0};
    std::atomic<unsigned> connects_{0};
    std::atomic<unsigned> drops_{0};
    std::atomic<int> disconnectReason_{0};
    uint32_t endedAttempt_ = 0;      // Host task only.
    uint32_t cancelledAttempt_ = 0;  // Host task only.
    ble_npl_event endedEvent_{};
    ble_npl_event closeEvent_{};
    Stage stage_ = Stage::Idle;
    bool scanAfterClose_ = false;
    ScanResult scanResult_ = ScanResult::Pending;
    TimeMs connectDeadline_ = 0;
    TimeMs nextRssi_ = 0;
    std::optional<int> rssi_;
    std::optional<TimeMs> lastStatusAt_;  // Under packetMutex_.
    RecentEvents recentPolls_;
    RecentEvents recentWritesOk_;
    RecentEvents recentStatus_;
    std::optional<TreadmillAddress> droppedAddress_;
    std::optional<TreadmillAddress> probeAddress_;
    unsigned searchFailures_ = 0;
    unsigned searchStreak_ = 0;
    Timestamp searchStart_{};
    TimeMs lastSearchLog_ = 0;
    uint32_t searchRevision_ = 0;
    bool scanPending_ = false;
    bool attemptPending_ = false;
    bool discoveryPending_ = false;
    bool usingSavedAddress_ = false;
    bool tryNextCandidate_ = false;
    bool dropLogged_ = false;
};

R2Link r2;
Bridge bridge;

struct StatusReport {
    Snapshot bridge;
    std::optional<WorkoutRecord> session;
    unsigned subscribedHandles = 0;
    unsigned watchConnects = 0;
    unsigned watchDisconnects = 0;
    unsigned r2Connects = 0;
    unsigned r2Drops = 0;
    unsigned r2StatusTimeouts = 0;
    unsigned r2SearchFailures = 0;
    std::optional<int> r2Rssi;
    bool sessionSuspended = false;
    std::optional<TimeMs> resumeLeftMs;
};
static_assert(std::is_trivially_copyable_v<StatusReport>);

QueueHandle_t statusReports = nullptr;
std::atomic<bool> wifiUp{false};

bool configureBle() {
    if (!NimBLEDevice::init(kDeviceName) || !NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC) || !r2.configure()) {
        return false;
    }

    auto* server = NimBLEDevice::createServer();
    server->setCallbacks(&watchPeers, false);
    auto* service = server->createService("1814");
    auto* measurement = service->createCharacteristic("2A53", NIMBLE_PROPERTY::NOTIFY);
    watchPeers.configure(measurement);
    measurement->setCallbacks(&watchPeers);
    service->createCharacteristic("2A54", NIMBLE_PROPERTY::READ)->setValue(kRscFeature.data(), kRscFeature.size());

    advertising = NimBLEDevice::getAdvertising();
    advertising->setConnectableMode(BLE_GAP_CONN_MODE_UND);
    advertising->addServiceUUID(service->getUUID());
    advertising->setName(kDeviceName);
    Serial.printf("BLE public MAC %s\n", NimBLEDevice::getAddress().toString().c_str());
    return true;
}

void ensureAdvertising(TimeMs now, WatchState watch) {
    if (watch != WatchState::Disconnected || !advertisingRetry.due(now) ||
        (advertising && advertising->isAdvertising())) {
        return;
    }
    if ((advertising || configureBle()) && advertising->start()) {
        advertisingRetry.started();
        Serial.println("RSC 0x1814 advertising");
    } else {
        advertisingRetry.failed(nowMs());
        Serial.println("RSC advertising failed, retrying in 5 s");
    }
}

void logWatchEvent(WatchState watch) {
    static auto previous = WatchState::Disconnected;
    if (watch != previous) {
        switch (watch) {
            case WatchState::Disconnected: Serial.println("Watch disconnected"); break;
            case WatchState::Connected:
                Serial.println(previous == WatchState::Subscribed ? "Watch unsubscribed" : "Watch connected");
                break;
            case WatchState::Subscribed: Serial.println("Watch subscribed to 0x2A53"); break;
        }
        previous = watch;
    }
}

void releaseR2(WorkoutEnd reason) {
    r2.close();
    logEvent("R2 released, reason=%s", workoutEndName(reason));
}

void runTick(bool subscribed) {
    const auto before = bridge.snapshot();
    const auto stamp = captureTimestamp();
    bridge.setKsFitRelease(ksFitReleaseEnabled());
    auto action = bridge.tick(stamp.uptimeMs, subscribed, r2.takeScanResult());
    if (endWorkoutRequested.exchange(false) && bridge.endWorkout(stamp.uptimeMs)) {
        logPromptly("Workout ended from the app");
    }
    recordWorkoutEvents(bridge, stamp);
    if (action == Action::Poll) {
        action = r2.poll(bridge, subscribed);
    }
    switch (action) {
        case Action::StartScan: r2.startScan(bridge.sessionSuspended()); break;
        case Action::CancelScan:
            Serial.println("R2 scan cancelled (watch absent)");
            r2.close();
            logEvent("R2 scan cancelled (watch absent)");
            break;
        case Action::ReleaseForWatch:
            Serial.println("R2 released (watch saved)");
            r2.reportDisconnected(before, subscribed);
            releaseR2(WorkoutEnd::WatchLeft);
            break;
        case Action::ReleaseForIdle:
            Serial.println("R2 released (3 min idle, KS Fit free)");
            releaseR2(WorkoutEnd::BeltIdle);
            break;
        case Action::ReleaseForR2Drop:
            Serial.println("R2 disconnected or status unavailable");
            r2.close();
            if (bridge.sessionSuspended() && bridge.tick(nowMs(), subscribed) == Action::StartScan) {
                r2.startScan(true);
            }
            break;
        case Action::None:
        case Action::Poll:
            break;
    }
    if (subscribed) {
        watchPeers.notify(bridge.measurement());
    }
}

const char* r2Label(R2State state) {
    switch (state) {
        case R2State::WaitingForWatch: return "idle";
        case R2State::Scanning: return "scanning/connecting";
        case R2State::NotFound: return "not found";
        case R2State::ConnectedIdle: return "connected, belt idle";
        case R2State::Running: return "streaming";
        case R2State::ReleasedForKsFit: return "released for KS Fit";
    }
    return "?";
}

class TreadPodServer : public WebServer {
public:
    static constexpr uint32_t kKeepAliveIdleMs = 15000;
    using WebServer::WebServer;

    bool allowKeepAlive() const {
        if (_currentMethod != HTTP_GET || _currentVersion < 1) {
            return false;
        }
        return !connectionHeaderRequestsClose(header("Connection").c_str());
    }

    void setKeepAliveResponse(bool keepAlive) {
        keepAliveResponse_ = keepAlive;
    }

    void markResponseFailed() {
        responseFailed_ = true;
    }

    bool isListening() {
        return static_cast<bool>(_server);
    }

    bool hasActiveClient() const {
        return _currentStatus != HC_NONE;
    }

    void dropIdleClient() {
        if (_currentStatus == HC_WAIT_READ) {
            _currentClient.stop();
            _currentClient = NetworkClient();
            _currentStatus = HC_NONE;
            _currentUpload.reset();
            _currentRaw.reset();
            keepAliveActive_ = false;
        }
    }

    void restartListener() {
        dropIdleClient();
        _server.end();
        _server.begin();
    }

    void handleClientLoop() {
        for (int pass = 0; pass < 2; ++pass) {
            if (_currentStatus == HC_NONE) {
                _currentClient = _server.accept();
                if (!_currentClient) {
                    return;
                }
                _currentStatus = HC_WAIT_READ;
                _statusChange = millis();
                keepAliveActive_ = false;
            }

            bool keepCurrentClient = false;
            bool retryAccept = false;

            if (_currentClient.connected()) {
                switch (_currentStatus) {
                    case HC_NONE:
                        break;
                    case HC_WAIT_READ:
                        if (_currentClient.available()) {
                            keepAliveResponse_ = false;
                            responseFailed_ = false;
                            _currentClient.setTimeout(HTTP_MAX_SEND_WAIT);
                            if (_parseRequest(_currentClient)) {
                                _contentLength = CONTENT_LENGTH_NOT_SET;
                                _responseCode = 0;
                                _clearResponseHeaders();
                                if (_chain) {
                                    _chain->runChain(*this, [this]() { return _handleRequest(); });
                                } else {
                                    _handleRequest();
                                }
                                if (keepAliveResponse_ && !responseFailed_ && peerAlive()) {
                                    if (keepAliveActive_) {
                                        httpKeepAliveReuses.fetch_add(1, std::memory_order_relaxed);
                                    }
                                    _currentStatus = HC_WAIT_READ;
                                    _statusChange = millis();
                                    _chunked = false;
                                    keepAliveActive_ = true;
                                    keepCurrentClient = true;
                                }
                            }
                        } else if (!peerAlive()) {
                            keepCurrentClient = false;
                        } else if (keepAliveActive_ && _server.hasClient()) {
                            // Never let an idle keep-alive socket starve a new request (e.g. OTA or curl).
                            httpKeepAliveEvictions.fetch_add(1, std::memory_order_relaxed);
                            keepCurrentClient = false;
                            retryAccept = true;
                        } else {
                            const uint32_t idleLimit = keepAliveActive_ ? kKeepAliveIdleMs : HTTP_MAX_DATA_WAIT;
                            if (millis() - _statusChange <= idleLimit) {
                                keepCurrentClient = true;
                            }
                        }
                        break;
                    case HC_WAIT_CLOSE:
                        if (millis() - _statusChange <= HTTP_MAX_CLOSE_WAIT) {
                            keepCurrentClient = true;
                        }
                        break;
                }
            }

            if (!keepCurrentClient) {
                _currentClient.stop();
                _currentClient = NetworkClient();
                _currentStatus = HC_NONE;
                _currentUpload.reset();
                _currentRaw.reset();
                keepAliveActive_ = false;
            } else {
                _currentUpload.reset();
                _currentRaw.reset();
                break;
            }

            if (!retryAccept) {
                break;
            }
        }
    }

private:
    bool peerAlive() {
        const int fd = _currentClient.fd();
        if (fd < 0) {
            return false;
        }
        char peek = 0;
        const ssize_t n = ::lwip_recv(fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT);
        if (n == 0) {
            return false;
        }
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            return false;
        }
        return true;
    }

    bool keepAliveActive_ = false;
    bool keepAliveResponse_ = false;
    bool responseFailed_ = false;
};

void sendStatus(TreadPodServer& server) {
    StatusReport report{};
    xQueuePeek(statusReports, &report, 0);

    char iso[26], localTime[28] = "null";
    formatLocalTime(captureTimestamp(), iso);
    if (*iso) {
        std::snprintf(localTime, sizeof(localTime), "\"%s\"", iso);
    }
    char littleFsFree[16];
    formatLittleFsFree(littleFsFree);
    char boot[128], r2Rssi[16] = "null";
    formatBootStatus(boot);
    if (report.r2Rssi) {
        std::snprintf(r2Rssi, sizeof(r2Rssi), "%d", *report.r2Rssi);
    }

    char belt[5] = "null";
    if (report.bridge.beltState) {
        std::snprintf(belt, sizeof(belt), "%u", static_cast<unsigned>(*report.bridge.beltState));
    }
    char session[176] = "null";
    if (report.session) {
        const auto& current = report.session->summary;
        char resumeLeft[16] = "null";
        if (report.resumeLeftMs) {
            std::snprintf(resumeLeft, sizeof(resumeLeft), "%u", static_cast<unsigned>((*report.resumeLeftMs + 999) / 1000));
        }
        std::snprintf(session, sizeof(session),
                      "{\"kind\":\"%s\",\"running_s\":%.3f,\"distance_m\":%.2f,\"steps\":%d,\"suspended\":%s,"
                      "\"resume_left_s\":%s}",
                      workoutKindName(current.kind), current.runningMs / 1000.0, current.distanceM, current.steps,
                      report.sessionSuspended ? "true" : "false", resumeLeft);
    }
    const auto alloc = allocDiag();
    char json[1024];
    const int n = std::snprintf(json, sizeof(json),
                  "{\"uptime_ms\":%llu,\"time\":%s,\"wifi_rssi\":%ld,"
                  "\"watch\":{\"subscribed\":%s,\"subscribed_handles\":%u},"
                  "\"r2_state\":\"%s\",\"belt_state\":%s,\"kmh\":%.1f,\"spm\":%d,\"spm_measured\":%d,\"steps\":%d,"
                  "\"watch_connects\":%u,\"watch_disconnects\":%u,\"r2_connects\":%u,"
                  "\"r2_drops\":%u,\"r2_status_timeouts\":%u,"
                  "\"r2_search_failures\":%u,\"r2_rssi\":%s,\"heap_free\":%u,\"heap_min\":%u,"
                  "\"heap_largest\":%u,\"heap_internal_free\":%u,\"heap_internal_largest\":%u,"
                  "\"alloc_fails\":%u,\"boot\":%s,"
                  "\"firmware_build_time\":\"%s\",\"littlefs_free_bytes\":%s,"
                  "\"ksfit_release\":%s,\"session\":%s}",
                  static_cast<unsigned long long>(nowMs()), localTime, static_cast<long>(WiFi.RSSI()),
                  report.subscribedHandles ? "true" : "false", report.subscribedHandles,
                  r2Label(report.bridge.r2), belt, report.bridge.speedKmh, report.bridge.cadenceSpm, report.bridge.measuredCadenceSpm,
                  report.bridge.steps, report.watchConnects, report.watchDisconnects, report.r2Connects,
                  report.r2Drops, report.r2StatusTimeouts, report.r2SearchFailures, r2Rssi,
                  static_cast<unsigned>(esp_get_free_heap_size()), static_cast<unsigned>(esp_get_minimum_free_heap_size()),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)),
                  static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                  static_cast<unsigned>(alloc.failCount),
                  boot, kFirmwareBuildTime, littleFsFree,
                  ksFitReleaseEnabled() ? "true" : "false", session);
    const bool keepAlive = server.allowKeepAlive();
    server.setKeepAliveResponse(keepAlive);
    if (n > 0 && static_cast<size_t>(n) < sizeof(json)) {
        if (!sendFixedHttpResponse(server, 200, "application/json", json, static_cast<size_t>(n), keepAlive)) {
            server.markResponseFailed();
        }
    } else {
        static constexpr char kErr[] = "Status buffer overflow";
        if (!sendFixedHttpResponse(server, 500, "text/plain", kErr, sizeof(kErr) - 1, keepAlive)) {
            server.markResponseFailed();
        }
    }
}

void sendDiagnostics(TreadPodServer& server) {
    sampleTcpPcbs(50);
    const auto now = nowMs();
    const auto alloc = allocDiag();
    const auto ring = logRingDiag();
    const auto http = httpDiag();
    const auto hb = wifiHeartbeatMs.load(std::memory_order_relaxed);
    const auto tcpAt = tcpSampleMs.load(std::memory_order_relaxed);
    const auto ipAt = wifiLastIpMs.load(std::memory_order_relaxed);
    const auto idleAt = idleHeapSampleMs.load(std::memory_order_relaxed);
    const auto idleMin = idleHeapMinFree.load(std::memory_order_relaxed);
    const auto lastParse = lastHttpMs.load(std::memory_order_relaxed);
    char json[1536];
    const int n = std::snprintf(json, sizeof(json),
        "{\"uptime_ms\":%llu,"
        "\"heap\":{\"free\":%u,\"min\":%u,\"largest\":%u,"
        "\"internal_free\":%u,\"internal_min\":%u,\"internal_largest\":%u,"
        "\"dma_free\":%u,\"dma_largest\":%u,"
        "\"alloc_fails\":%u,\"alloc_fail_last_size\":%u,\"alloc_fail_last_caps\":%u,"
        "\"idle_sample_age_ms\":%u,\"idle_free\":%u,\"idle_internal_largest\":%u,\"idle_min_free\":%u},"
        "\"stacks\":{\"wifi_hwm_b\":%u,\"loop_hwm_b\":%u,\"gatt_hwm_b\":%u},"
        "\"wifi\":{\"up\":%s,\"rssi\":%d,\"disconnects\":%u,\"last_reason\":%u,"
        "\"got_ip\":%u,\"lost_ip\":%u,\"last_ip_age_ms\":%u,"
        "\"reconnects\":%u,\"mdns_restarts\":%u,\"listener_restarts\":%u},"
        "\"task\":{\"heartbeat_age_ms\":%u,\"max_gap_ms\":%u},"
        "\"http\":{\"requests\":%u,\"last_parse_age_ms\":%u,\"last_done_age_ms\":%u,"
        "\"write_failures\":%u,\"write_timeouts\":%u,\"short_writes\":%u,"
        "\"keep_alive_reuses\":%u,\"keep_alive_evictions\":%u,"
        "\"stream_bytes\":%llu,\"last_response_ms\":%u,\"max_response_ms\":%u,\"last_status\":%d},"
        "\"tcp\":{\"active\":%d,\"time_wait\":%d,\"sample_age_ms\":%u},"
        "\"log_ring\":{\"total\":%llu,\"pending\":%llu,\"overwritten\":%llu,\"pending_hwm\":%u},"
        "\"ble_scan\":{\"last_results\":%u,\"max_results\":%u}}",
        static_cast<unsigned long long>(now),
        static_cast<unsigned>(esp_get_free_heap_size()),
        static_cast<unsigned>(esp_get_minimum_free_heap_size()),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_DMA)),
        static_cast<unsigned>(alloc.failCount),
        static_cast<unsigned>(alloc.lastFailSize),
        static_cast<unsigned>(alloc.lastFailCaps),
        static_cast<unsigned>(idleAt ? static_cast<uint32_t>(now) - idleAt : 0),
        static_cast<unsigned>(idleHeapFree.load(std::memory_order_relaxed)),
        static_cast<unsigned>(idleHeapInternalLargest.load(std::memory_order_relaxed)),
        static_cast<unsigned>(idleMin == UINT32_MAX ? 0 : idleMin),
        static_cast<unsigned>(wifiStackHwmBytes.load(std::memory_order_relaxed)),
        static_cast<unsigned>(loopStackHwmBytes.load(std::memory_order_relaxed)),
        static_cast<unsigned>(gattStackHwmBytes.load(std::memory_order_relaxed)),
        wifiUp.load() ? "true" : "false",
        wifiRssi.load(),
        static_cast<unsigned>(wifiDisconnects.load(std::memory_order_relaxed)),
        static_cast<unsigned>(wifiLastDisconnectReason.load(std::memory_order_relaxed)),
        static_cast<unsigned>(wifiGotIpCount.load(std::memory_order_relaxed)),
        static_cast<unsigned>(wifiLostIpCount.load(std::memory_order_relaxed)),
        static_cast<unsigned>(ipAt ? static_cast<uint32_t>(now) - ipAt : 0),
        static_cast<unsigned>(wifiReconnectAttempts.load(std::memory_order_relaxed)),
        static_cast<unsigned>(mdnsRestarts.load(std::memory_order_relaxed)),
        static_cast<unsigned>(httpListenerRestarts.load(std::memory_order_relaxed)),
        static_cast<unsigned>(hb ? static_cast<uint32_t>(now) - hb : 0),
        static_cast<unsigned>(wifiMaxGapMs.load(std::memory_order_relaxed)),
        static_cast<unsigned>(httpRequests.load()),
        static_cast<unsigned>(lastParse ? static_cast<uint32_t>(now) - lastParse : 0),
        static_cast<unsigned>(http.lastDoneMs ? static_cast<uint32_t>(now) - http.lastDoneMs : 0),
        static_cast<unsigned>(http.writeFailures),
        static_cast<unsigned>(http.writeTimeouts),
        static_cast<unsigned>(http.shortWrites),
        static_cast<unsigned>(httpKeepAliveReuses.load(std::memory_order_relaxed)),
        static_cast<unsigned>(httpKeepAliveEvictions.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(http.streamBytes),
        static_cast<unsigned>(http.lastResponseMs),
        static_cast<unsigned>(http.maxResponseMs),
        http.lastStatusCode,
        tcpActiveCount.load(std::memory_order_relaxed),
        tcpTimeWaitCount.load(std::memory_order_relaxed),
        static_cast<unsigned>(tcpAt ? static_cast<uint32_t>(now) - tcpAt : 0),
        static_cast<unsigned long long>(ring.total),
        static_cast<unsigned long long>(ring.pending),
        static_cast<unsigned long long>(ring.overwritten),
        static_cast<unsigned>(ring.pendingHwm),
        static_cast<unsigned>(lastScanResults.load(std::memory_order_relaxed)),
        static_cast<unsigned>(maxScanResults.load(std::memory_order_relaxed)));
    const bool keepAlive = server.allowKeepAlive();
    server.setKeepAliveResponse(keepAlive);
    if (n > 0 && static_cast<size_t>(n) < sizeof(json)) {
        if (!sendFixedHttpResponse(server, 200, "application/json", json, static_cast<size_t>(n), keepAlive)) {
            server.markResponseFailed();
        }
    } else {
        static constexpr char kErr[] = "Diagnostics buffer overflow";
        if (!sendFixedHttpResponse(server, 500, "text/plain", kErr, sizeof(kErr) - 1, keepAlive)) {
            server.markResponseFailed();
        }
    }
}

void requestWorkoutEnd(WebServer& server) {
    StatusReport report{};
    xQueuePeek(statusReports, &report, 0);
    if (!report.session) {
        server.send(409, "text/plain", "No open workout\n");
        return;
    }
    endWorkoutRequested = true;
    server.send(202, "text/plain", "Ending workout\n");
}

void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    static IPAddress lastIp;
    if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
        lastIp = IPAddress(info.got_ip.ip_info.ip.addr);
        wifiUp = true;
        wifiGotIpCount.fetch_add(1, std::memory_order_relaxed);
        wifiLastIpMs.store(static_cast<uint32_t>(nowMs()), std::memory_order_relaxed);
        Serial.printf("Wi-Fi connected, IP %s\n", lastIp.toString().c_str());
        logEvent("Wi-Fi up, reason=0, IP %s", lastIp.toString().c_str());
    } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
        // Reason codes: 201 no AP found (wrong SSID or 5 GHz), 15/204 handshake failed (wrong password).
        static uint8_t lastReason = 0;
        const uint8_t reason = info.wifi_sta_disconnected.reason;
        wifiDisconnects.fetch_add(1, std::memory_order_relaxed);
        wifiLastDisconnectReason.store(reason, std::memory_order_relaxed);
        const bool wasUp = wifiUp.exchange(false);
        if (wasUp || reason != lastReason) {
            wifiRssi = 0;
            Serial.printf("Wi-Fi disconnected, reason %u, last IP %s\n", reason, lastIp.toString().c_str());
            logPromptly("Wi-Fi down, reason=%u, last IP %s", static_cast<unsigned>(reason), lastIp.toString().c_str());
        }
        lastReason = reason;
    } else if (event == ARDUINO_EVENT_WIFI_STA_LOST_IP && wifiUp.exchange(false)) {
        wifiRssi = 0;
        wifiLostIpCount.fetch_add(1, std::memory_order_relaxed);
        Serial.printf("Wi-Fi lost IP %s\n", lastIp.toString().c_str());
        logPromptly("Wi-Fi lost IP %s", lastIp.toString().c_str());
    }
}

// Wi-Fi firmware update state; touched only by the Wi-Fi task.
bool firmwareUploadAuthorized = false;
String firmwareUploadError;

void receiveFirmware(WebServer& server) {
    if (!server.hasRaw()) {
        return;
    }
    HTTPRaw& raw = server.raw();
    if (raw.status == RAW_START) {
        firmwareUploadAuthorized = server.authenticate("treadpod", OTA_PASSWORD);
        firmwareUploadError = firmwareUploadAuthorized ? "" : "unauthorized";
        const int length = server.clientContentLength();
        logEvent("Firmware upload start, authorized=%d, bytes=%d", firmwareUploadAuthorized ? 1 : 0, length);
        if (firmwareUploadAuthorized && (length <= 0 || !Update.begin(static_cast<size_t>(length), U_FLASH))) {
            firmwareUploadError = length <= 0 ? "no Content-Length" : Update.errorString();
        }
    } else if (!firmwareUploadError.isEmpty()) {
        return;
    } else if (raw.status == RAW_WRITE) {
        if (Update.write(raw.buf, raw.currentSize) != raw.currentSize) {
            firmwareUploadError = Update.errorString();
        }
    } else if (raw.status == RAW_END) {
        if (!Update.end(true)) {
            firmwareUploadError = Update.errorString();
        }
    } else if (raw.status == RAW_ABORTED) {
        Update.abort();
        firmwareUploadError = "upload aborted";
    }
}

void finishFirmwareUpdate(WebServer& server) {
    if (!firmwareUploadAuthorized) {
        logEvent("Firmware upload rejected: unauthorized");
        server.requestAuthentication();
        return;
    }
    if (!firmwareUploadError.isEmpty()) {
        if (Update.isRunning()) {
            Update.abort();
        }
        logEvent("Firmware upload failed: %s", firmwareUploadError.c_str());
        server.send(500, "text/plain", "Update failed: " + firmwareUploadError + "\n");
        firmwareUploadAuthorized = false;
        return;
    }
    logEvent("Firmware upload written, rebooting");
    server.send(200, "text/plain", "Update OK, rebooting\n");
    delay(300);
    ESP.restart();
}

void serviceBoardStorage() {
    StatusReport report;
    xQueuePeek(statusReports, &report, 0);
    serviceTelemetry(report.session);
}

void wifiTask(void*) {
    mountTelemetry();
    WiFi.onEvent(onWifiEvent);
    WiFi.mode(WIFI_STA);
    const int found = WiFi.scanNetworks();
    Serial.printf("Wi-Fi scan: %d networks (2.4 GHz only)\n", found);
    for (int i = 0; i < found; ++i) {
        Serial.printf("  %s%s rssi %d ch %d\n", WiFi.SSID(i).c_str(), WiFi.SSID(i) == WIFI_SSID ? " <- configured" : "",
                      static_cast<int>(WiFi.RSSI(i)), static_cast<int>(WiFi.channel(i)));
    }
    WiFi.scanDelete();
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    while (!wifiUp.load()) {
        serviceBoardStorage();
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    sntp_set_time_sync_notification_cb([](timeval*) {
        if (markTimeSynced()) {
            Serial.println("NTP synced");
        }
        logEvent("NTP synced");
    });
    configTzTime(kKyivTimezone, "pool.ntp.org");
    if (MDNS.begin(kHostname)) {
        MDNS.addService("http", "tcp", 80);
    } else {
        Serial.println("mDNS failed to start");
    }

    TreadPodServer server(80);
    static const char* kCollectedHeaders[] = {"Connection"};
    server.collectHeaders(kCollectedHeaders, 1);
    server.addMiddleware([](WebServer&, Middleware::Callback next) {
        const auto now = nowMs();
        recentHttp.add(now);
        lastHttpMs = static_cast<uint32_t>(now);
        ++httpRequests;
        return next();
    });
    server.on("/status", HTTP_GET, [&server] { sendStatus(server); });
    server.on("/diagnostics", HTTP_GET, [&server] { sendDiagnostics(server); });
    server.on("/boots", HTTP_GET, [&server] {
        const bool keepAlive = server.allowKeepAlive();
        server.setKeepAliveResponse(keepAlive);
        if (!sendBoots(server, keepAlive)) {
            server.markResponseFailed();
        }
    });
    server.on("/settings", HTTP_POST, [&server] { changeSettings(server); });
    server.on("/workouts", HTTP_GET, [&server] {
        const bool keepAlive = server.allowKeepAlive();
        server.setKeepAliveResponse(keepAlive);
        if (!sendWorkouts(server, keepAlive)) {
            server.markResponseFailed();
        }
    });
    server.on("/log", HTTP_GET, [&server] {
        const bool keepAlive = server.allowKeepAlive();
        server.setKeepAliveResponse(keepAlive);
        if (!sendLog(server, keepAlive)) {
            server.markResponseFailed();
        }
    });
    server.on("/treadmill", HTTP_GET, [&server] {
        const bool keepAlive = server.allowKeepAlive();
        server.setKeepAliveResponse(keepAlive);
        if (!sendTreadmill(server, keepAlive)) {
            server.markResponseFailed();
        }
    });
    server.on("/treadmill/forget", HTTP_POST, [&server] { forgetTreadmill(server); });
    server.on("/workout/end", HTTP_POST, [&server] { requestWorkoutEnd(server); });
    // Wi-Fi firmware update: POST firmware.bin as the raw body (application/octet-stream) to /update,
    // HTTP basic auth user "treadpod", password from ota_secret.h. The PC connects to the board, so no PC
    // firewall rule is needed. The upload blocks this task only; the BLE bridge keeps running in loop().
    server.on("/update", HTTP_POST, [&server] { finishFirmwareUpdate(server); }, [&server] { receiveFirmware(server); });
    server.begin();
    TimeMs nextWifiRssi = 0;
    TimeMs nextIdleSample = 0;
    TimeMs nextListenerCheck = 0;
    WifiReconnectBackoff wifiBackoff;
    uint32_t seenGotIp = wifiGotIpCount.load(std::memory_order_relaxed);
    uint32_t prevWifiLoop = static_cast<uint32_t>(nowMs());
    for (;;) {
        const auto loopNow = nowMs();
        const uint32_t gap = static_cast<uint32_t>(loopNow) - prevWifiLoop;
        prevWifiLoop = static_cast<uint32_t>(loopNow);
        wifiHeartbeatMs.store(prevWifiLoop, std::memory_order_relaxed);
        uint32_t prevMaxGap = wifiMaxGapMs.load(std::memory_order_relaxed);
        while (gap > prevMaxGap && !wifiMaxGapMs.compare_exchange_weak(prevMaxGap, gap, std::memory_order_relaxed)) {
        }
        serviceBoardStorage();
        if (loopNow >= nextIdleSample) {
            nextIdleSample = loopNow + 10000;
            const auto freeNow = static_cast<uint32_t>(esp_get_free_heap_size());
            idleHeapFree.store(freeNow, std::memory_order_relaxed);
            idleHeapInternalLargest.store(
                static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                std::memory_order_relaxed);
            uint32_t prevMin = idleHeapMinFree.load(std::memory_order_relaxed);
            while (freeNow < prevMin && !idleHeapMinFree.compare_exchange_weak(prevMin, freeNow, std::memory_order_relaxed)) {
            }
            idleHeapSampleMs.store(static_cast<uint32_t>(loopNow), std::memory_order_relaxed);
            updateStackHwm(wifiStackHwmBytes);
            sampleTcpPcbs(0);
        }
        if (wifiUp.load()) {
            wifiBackoff.onUp();
            const uint32_t gotIp = wifiGotIpCount.load(std::memory_order_relaxed);
            if (gotIp != seenGotIp) {
                seenGotIp = gotIp;
                MDNS.end();
                if (MDNS.begin(kHostname)) {
                    MDNS.addService("http", "tcp", 80);
                }
                mdnsRestarts.fetch_add(1, std::memory_order_relaxed);
                if (!server.isListening()) {
                    server.restartListener();
                    httpListenerRestarts.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (loopNow >= nextListenerCheck) {
                nextListenerCheck = loopNow + 5000;
                if (!server.isListening() && !server.hasActiveClient()) {
                    server.restartListener();
                    httpListenerRestarts.fetch_add(1, std::memory_order_relaxed);
                }
            }
            const auto now = nowMs();
            if (now >= nextWifiRssi) {
                wifiRssi = WiFi.RSSI();
                nextWifiRssi = now + kTickIntervalMs;
            }
            server.handleClientLoop();
        } else {
            server.dropIdleClient();
            wifiBackoff.onDown(loopNow);
            if (wifiBackoff.shouldReconnect(loopNow)) {
                wifiReconnectAttempts.fetch_add(1, std::memory_order_relaxed);
                WiFi.reconnect();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
}  // namespace

void setup() {
    registerAllocFailedHook();
    Serial.begin(115200);
    // Local time for log lines kept across a reset; NTP sets the same zone later.
    setenv("TZ", kKyivTimezone, 1);
    tzset();
    initTelemetry();
    if (!r2.allocate() || !watchPeers.allocate()) {
        advertisingRetry.failed(nowMs(), false);
        Serial.println("Could not allocate BLE queues or discovery task");
    }
    // WebServer can wait on a slow client. Keep that work off the BLE bridge loop.
    statusReports = xQueueCreate(1, sizeof(StatusReport));
    if (!statusReports || xTaskCreate(wifiTask, "Wi-Fi HTTP", 8192, nullptr, 1, nullptr) != pdPASS) {
        Serial.println("Could not allocate Wi-Fi status queue or task");
    }
}

void loop() {
    const auto loopStart = nowMs();
    static TimeMs previousLoop = loopStart;
    maxLoopGap = std::max(maxLoopGap, loopStart - previousLoop);
    previousLoop = loopStart;
    updateUptimeHeartbeat(loopStart);
    static TimeMs nextTick = loopStart;
    static bool previousSubscribed = false;
    const auto watch = watchPeers.state();
    const bool subscribed = watch == WatchState::Subscribed;
    logWatchEvent(watch);
    ensureAdvertising(nowMs(), watch);

    if (advertising && (!bridge.sessionSuspended() || subscribed == previousSubscribed)) {
        r2.drainPackets(bridge);
    }
    const auto now = nowMs();
    if (now >= nextTick || subscribed != previousSubscribed) {
        nextTick = now + kTickIntervalMs;
        previousSubscribed = subscribed;
        if (advertising) {
            runTick(subscribed);
        }
        static TimeMs nextLoopHwm = 0;
        if (now >= nextLoopHwm) {
            nextLoopHwm = now + 10000;
            updateStackHwm(loopStackHwmBytes);
        }
        const auto& status = bridge.snapshot();
        if (statusReports) {
            const StatusReport report{status, openWorkout(bridge, captureTimestamp()), watchPeers.subscribedHandles(),
                                      watchPeers.connects(), watchPeers.disconnects(), r2.connects(), r2.drops(),
                                      bridge.statusTimeouts(), r2.searchFailures(), r2.rssi(), bridge.sessionSuspended(),
                                      bridge.resumeLeftMs(nowMs())};
            xQueueOverwrite(statusReports, &report);
        }
        char belt[4] = "-";
        if (status.beltState) {
            std::snprintf(belt, sizeof(belt), "%u", static_cast<unsigned>(*status.beltState));
        }
        Serial.printf("Watch %s | R2 %s | belt %s | %.1f km/h | %d spm | %d steps | Wi-Fi %s\n",
                      subscribed ? "on" : "off", r2Label(status.r2), belt,
                      status.speedKmh, status.cadenceSpm, status.steps, wifiUp.load() ? "up" : "down");
    }
    if (advertising) {
        r2.service(bridge.snapshot(), subscribed);
    }
    delay(5);
}
