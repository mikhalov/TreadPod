#include "Telemetry.h"

#include <HttpStream.h>
#include <LittleFS.h>
#include <NimBLEAddress.h>
#include <Preferences.h>
#include <WebServer.h>
#include <cJSON.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_littlefs.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <lwip/sockets.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

namespace treadpod {
namespace {

constexpr size_t kEventCount = 100;
constexpr size_t kEventTextSize = 240;
constexpr size_t kLogLineSize = kEventTextSize + 32;
constexpr size_t kWorkoutLineSize = 640;
constexpr size_t kWorkoutQueueSize = 8;
constexpr size_t kWorkoutLimit = 500;
constexpr TimeMs kFlushIntervalMs = 30000;
constexpr TimeMs kCheckpointIntervalMs = 60000;
constexpr TimeMs kRetryIntervalMs = 1000;
constexpr char kMountPoint[] = "/littlefs";
constexpr char kLittleFsLabel[] = "spiffs";
constexpr char kOpenWorkout[] = "/littlefs/open_workout.json";
constexpr char kOpenWorkoutTemp[] = "/littlefs/open_workout.tmp";
constexpr size_t kHttpScratchSize = 1024;
constexpr size_t kLogScanScratchSize = 256;
constexpr uint64_t kHttpIdleTimeoutMs = 2000;
constexpr uint64_t kHttpTotalTimeoutMs = 8000;

struct Archive {
    const char* current;
    const char* previous;
    size_t fileLimit;
};

constexpr Archive kLogs{"/littlefs/debug.log", "/littlefs/debug.old", 16 * 1024};
// 72 KiB of JSON lines plus 32 KiB of logs leaves room for LittleFS metadata and copy-on-write.
// At this size the JSON keys alone enforce the 500-record ceiling across both files.
constexpr Archive kWorkouts{"/littlefs/workouts.jsonl", "/littlefs/workouts.old", 36 * 1024};

struct LogEvent {
    Timestamp stamp;
    char text[kEventTextSize];
};

constexpr size_t kRetainedLines = 20;
constexpr uint32_t kLogMagic = 0x54504f44;
constexpr uint32_t kUnknownUptime = UINT32_MAX;

struct RetainedEvent {
    LogEvent event;
    uint32_t sequence;
    uint32_t length;
    volatile uint32_t marker;
    volatile uint32_t inverse;
};

RTC_NOINIT_ATTR RetainedEvent retainedEvents[kRetainedLines];
RTC_NOINIT_ATTR volatile uint32_t heartbeat;
RTC_NOINIT_ATTR volatile uint32_t heartbeatInverse;
uint32_t retainedSequence = 0;

struct BootEntry {
    uint32_t reason;
    uint32_t previousUptime;
    int64_t wallTime;
};

struct BootHistory {
    uint32_t count;
    BootEntry entries[10];
};

constexpr char kBootHistoryKey[] = "history_v1";
Preferences bootPreferences;
BootHistory boots{};
bool bootNvsReady = false;
bool bootNeedsSave = false;
TimeMs retryBootAt = 0;

std::atomic<bool> timeSynced{false};
std::atomic<bool> promptFlush{false};
LogEvent events[kEventCount];
portMUX_TYPE eventLock = portMUX_INITIALIZER_UNLOCKED;
uint64_t eventCount = 0;
uint64_t savedEvents = 0;
uint64_t eventOverwritten = 0;
uint32_t eventPendingHwm = 0;
std::atomic<uint32_t> allocFailCount{0};
std::atomic<uint32_t> allocFailLastSize{0};
std::atomic<uint32_t> allocFailLastCaps{0};
std::atomic<uint32_t> httpWriteFailures{0};
std::atomic<uint32_t> httpWriteTimeouts{0};
std::atomic<uint32_t> httpShortWrites{0};
std::atomic<uint64_t> httpStreamBytes{0};
std::atomic<uint32_t> httpLastDoneMs{0};
std::atomic<uint32_t> httpLastResponseMs{0};
std::atomic<uint32_t> httpMaxResponseMs{0};
std::atomic<int> httpLastStatusCode{0};
// Shared scratch buffer used exclusively on the Wi-Fi HTTP task.
alignas(4) char httpScratch[kHttpScratchSize];
StaticQueue_t workoutQueueControl;
alignas(WorkoutRecord) uint8_t workoutQueueData[kWorkoutQueueSize * sizeof(WorkoutRecord)];
QueueHandle_t workoutQueue = nullptr;
bool mounted = false;
TimeMs nextFlush = 0;
TimeMs retryLogAt = 0;
TimeMs retryWorkoutAt = 0;
TimeMs nextCheckpoint = 0;
TimeMs retryCheckpointAt = 0;
uint32_t checkpointSequence = 0;
uint32_t finishedSequence = 0;
bool recoveryPending = false;

constexpr char kTreadmillKey[] = "peer";
constexpr char kKsFitReleaseKey[] = "ksfit_release";
static_assert(sizeof(TreadmillAddress) == 7);
Preferences treadmillPreferences;
bool treadmillNvsReady = false;
std::mutex treadmillMutex;
TreadmillBinding treadmill;
std::atomic<bool> ksFitRelease{false};

const char* resetName(uint32_t reason) {
    switch (reason) {
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_POWERON: return "poweron";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "int_wdt";
        case ESP_RST_TASK_WDT: return "task_wdt";
        case ESP_RST_WDT: return "wdt";
        case ESP_RST_SW: return "sw";
        case ESP_RST_DEEPSLEEP: return "deepsleep";
        case ESP_RST_EXT: return "ext";
        case ESP_RST_SDIO: return "sdio";
        default: return "unknown";
    }
}

bool softReset(uint32_t reason) {
    return reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT ||
           reason == ESP_RST_WDT || reason == ESP_RST_SW;
}

BootEntry& currentBoot() { return boots.entries[(boots.count - 1) % std::size(boots.entries)]; }

bool saveBootHistory() {
    return bootNvsReady && bootPreferences.putBytes(kBootHistoryKey, &boots, sizeof(boots)) == sizeof(boots);
}

void IRAM_ATTR onAllocFailed(size_t size, uint32_t caps, const char*) {
    allocFailCount.fetch_add(1, std::memory_order_relaxed);
    allocFailLastSize.store(static_cast<uint32_t>(size), std::memory_order_relaxed);
    allocFailLastCaps.store(caps, std::memory_order_relaxed);
}

void addEvent(const LogEvent& event, bool urgent, bool retain = true) {
    portENTER_CRITICAL(&eventLock);
    if (eventCount - savedEvents >= kEventCount) {
        ++eventOverwritten;
    }
    events[eventCount++ % kEventCount] = event;
    const auto pending = static_cast<uint32_t>(std::min<uint64_t>(eventCount - savedEvents, kEventCount));
    if (pending > eventPendingHwm) {
        eventPendingHwm = pending;
    }
    if (retain) {
        auto& entry = retainedEvents[retainedSequence++ % kRetainedLines];
        // Invalidate only this slot until the payload and its metadata are complete.
        entry.inverse = entry.marker;
        __sync_synchronize();
        entry.event = event;
        entry.sequence = retainedSequence;
        entry.length = std::strlen(event.text);
        entry.marker = kLogMagic ^ entry.sequence ^ entry.length;
        __sync_synchronize();
        entry.inverse = ~entry.marker;
    }
    if (urgent) {
        promptFlush = true;
    }
    portEXIT_CRITICAL(&eventLock);
}

void initBootHistory() {
    const auto reason = esp_reset_reason();
    const uint32_t previous = heartbeat;
    const auto previousUptime = heartbeatInverse == ~previous ? previous : kUnknownUptime;
    updateUptimeHeartbeat(0);

    bootNvsReady = bootPreferences.begin("boots");
    if (bootNvsReady && bootPreferences.getBytesLength(kBootHistoryKey) == sizeof(boots)) {
        bootPreferences.getBytes(kBootHistoryKey, &boots, sizeof(boots));
    }
    ++boots.count;
    currentBoot() = {reason, previousUptime, 0};

    // The scan runs during setup, before any other task can log.
    if (softReset(reason)) {
        std::array<const RetainedEvent*, kRetainedLines> valid{};
        size_t count = 0;
        for (const auto& entry : retainedEvents) {
            if (entry.sequence && entry.length && entry.length < sizeof(entry.event.text) &&
                entry.event.text[entry.length] == '\0' && std::strlen(entry.event.text) == entry.length &&
                entry.marker == (kLogMagic ^ entry.sequence ^ entry.length) && entry.inverse == ~entry.marker) {
                valid[count++] = &entry;
            }
        }
        if (count) {
            LogEvent header{captureTimestamp(), {}};
            std::snprintf(header.text, sizeof(header.text), "--- last lines before reset (%s) ---", resetName(reason));
            addEvent(header, true, false);
            std::sort(valid.begin(), valid.begin() + count, [](auto* a, auto* b) { return a->sequence < b->sequence; });
            for (size_t i = 0; i < count; ++i) {
                addEvent(valid[i]->event, false, false);
            }
        }
    }
    for (auto& entry : retainedEvents) {
        entry.inverse = entry.marker;
    }
    bootNeedsSave = !saveBootHistory();
    if (bootNeedsSave) {
        retryBootAt = nowMs() + kFlushIntervalMs;
        logEvent("Could not save boot history to NVS");
    }
    logPromptly("Boot #%u, reset_reason=%s, build=%s", static_cast<unsigned>(boots.count),
                resetName(reason), kFirmwareBuildTime);
    Serial.printf("Boot #%u, reset_reason=%s, build=%s\n", static_cast<unsigned>(boots.count),
                  resetName(reason), kFirmwareBuildTime);
}

uint64_t eventHead() {
    portENTER_CRITICAL(&eventLock);
    const auto head = eventCount;
    portEXIT_CRITICAL(&eventLock);
    return head;
}

uint64_t pendingFrom(uint64_t head) {
    return head - std::min<uint64_t>(head - savedEvents, kEventCount);
}

bool copyEvent(uint64_t index, LogEvent& event) {
    portENTER_CRITICAL(&eventLock);
    const bool available = index < eventCount && eventCount - index <= kEventCount;
    if (available) {
        event = events[index % kEventCount];
    }
    portEXIT_CRITICAL(&eventLock);
    return available;
}

using File = std::unique_ptr<FILE, decltype(&std::fclose)>;
File openFile(const char* path, const char* mode) { return File(std::fopen(path, mode), std::fclose); }

File openAppend(const Archive& archive, size_t nextBytes, size_t& size) {
    struct stat info{};
    size = 0;
    if (::stat(archive.current, &info) == 0) {
        size = info.st_size;
    } else if (errno != ENOENT) {
        return File(nullptr, std::fclose);
    }
    if (size + nextBytes > archive.fileLimit) {
        // Rename replaces the previous segment atomically on LittleFS.
        if (std::rename(archive.current, archive.previous) != 0) {
            return File(nullptr, std::fclose);
        }
        size = 0;
    }
    return openFile(archive.current, "ab");
}

bool commitAppend(File file, const char* path, size_t originalSize, bool written) {
    if (std::fclose(file.release()) == 0 && written) {
        return true;
    }
    // Roll back any partial line before retrying the same queue item or log batch.
    ::truncate(path, originalSize);
    return false;
}

size_t formatEvent(const LogEvent& event, char (&line)[kLogLineSize]) {
    char iso[26];
    formatLocalTime(event.stamp, iso);
    if (*iso) {
        return std::snprintf(line, sizeof(line), "%s %s\n", iso, event.text);
    }
    return std::snprintf(line, sizeof(line), "uptime_ms=%llu %s\n",
                         static_cast<unsigned long long>(event.stamp.uptimeMs), event.text);
}

bool flushLog() {
    const auto head = eventHead();
    auto next = pendingFrom(head);
    while (next < head) {
        LogEvent event;
        if (!copyEvent(next, event)) {
            ++next;
            continue;
        }
        char line[kLogLineSize];
        auto length = formatEvent(event, line);
        size_t size;
        auto file = openAppend(kLogs, length, size);
        if (!file) {
            return false;
        }
        const auto originalSize = size;
        bool written = true;
        while (size + length <= kLogs.fileLimit) {
            if (std::fwrite(line, 1, length, file.get()) != length) {
                written = false;
                break;
            }
            size += length;
            do {
                ++next;
            } while (next < head && !copyEvent(next, event));
            if (next == head) {
                break;
            }
            length = formatEvent(event, line);
        }
        if (!commitAppend(std::move(file), kLogs.current, originalSize, written)) {
            return false;
        }
        savedEvents = next;
    }
    return true;
}

int formatWorkout(char (&line)[kWorkoutLineSize], const WorkoutRecord& workout, bool open) {
    const auto& summary = workout.summary;
    char start[26], end[26];
    formatLocalTime(workout.start, start);
    formatLocalTime(workout.end, end);
    char startJson[28] = "null", endJson[28] = "null";
    if (*start) {
        std::snprintf(startJson, sizeof(startJson), "\"%s\"", start);
    }
    if (*end) {
        std::snprintf(endJson, sizeof(endJson), "\"%s\"", end);
    }
    char rssiMin[16] = "null", rssiAvg[16] = "null";
    if (const auto average = summary.r2RssiAvg()) {
        std::snprintf(rssiMin, sizeof(rssiMin), "%d", summary.r2RssiMin);
        std::snprintf(rssiAvg, sizeof(rssiAvg), "%.2f", *average);
    }
    char endReason[32] = "null";
    if (!open) {
        std::snprintf(endReason, sizeof(endReason), "\"%s\"", workoutEndName(summary.reason));
    }
    return std::snprintf(line, sizeof(line),
        "{\"kind\":\"%s\",\"boot_count\":%u,\"start_uptime_ms\":%llu,\"start_time\":%s,\"end_time\":%s,\"end_uptime_ms\":%llu,"
        "\"running_s\":%.3f,\"distance_m_integrated\":%.2f,\"r2_distance_raw\":%d,\"r2_time_s\":%d,"
        "\"steps\":%d,\"avg_kmh\":%.2f,\"max_kmh\":%.1f,\"avg_spm\":%.2f,\"resumes\":%u,\"gap_s\":%.3f,"
        "\"max_status_gap_ms\":%llu,\"r2_rssi_min\":%s,\"r2_rssi_avg\":%s,\"http_requests\":%u,\"end_reason\":%s%s}\n",
        workoutKindName(summary.kind), static_cast<unsigned>(boots.count),
        static_cast<unsigned long long>(summary.startMs), startJson, endJson,
        static_cast<unsigned long long>(summary.endMs), summary.runningMs / 1000.0, summary.distanceM,
        summary.r2DistanceRaw, summary.r2TimeS, summary.steps, summary.avgKmh(), summary.maxKmh,
        summary.avgSpm(), static_cast<unsigned>(summary.resumes), summary.gapMs / 1000.0,
        static_cast<unsigned long long>(summary.maxStatusGapMs), rssiMin, rssiAvg,
        static_cast<unsigned>(summary.httpRequests), endReason, open ? ",\"open\":true" : "");
}

bool appendWorkoutLine(const char* line, size_t length) {
    size_t size;
    auto file = openAppend(kWorkouts, length, size);
    if (!file) {
        return false;
    }
    const bool written = std::fwrite(line, 1, length, file.get()) == length;
    return commitAppend(std::move(file), kWorkouts.current, size, written);
}

bool appendWorkout(const WorkoutRecord& workout) {
    char line[kWorkoutLineSize];
    const int length = formatWorkout(line, workout, false);
    return length > 0 && static_cast<size_t>(length) < sizeof(line) && appendWorkoutLine(line, length);
}

bool writeCheckpoint(const WorkoutRecord& workout) {
    char line[kWorkoutLineSize];
    const int length = formatWorkout(line, workout, true);
    auto file = openFile(kOpenWorkoutTemp, "wb");
    if (!file) {
        return false;
    }
    // Keep the previous complete snapshot if power fails during the write.
    const bool written = length > 0 && static_cast<size_t>(length) < sizeof(line) &&
                         std::fwrite(line, 1, length, file.get()) == static_cast<size_t>(length);
    return std::fclose(file.release()) == 0 && written && std::rename(kOpenWorkoutTemp, kOpenWorkout) == 0;
}

bool removeCheckpoint() { return std::remove(kOpenWorkout) == 0 || errno == ENOENT; }

size_t lineLength(const char* line) {
    const auto length = std::strlen(line);
    return length && line[length - 1] == '\n' ? length : 0;
}

bool isArchived(const WorkoutSummary& summary, unsigned bootCount) {
    char prefix[110];
    const int length = std::snprintf(prefix, sizeof(prefix), "{\"kind\":\"%s\",\"boot_count\":%u,\"start_uptime_ms\":%llu,",
                                     workoutKindName(summary.kind), bootCount, static_cast<unsigned long long>(summary.startMs));
    char line[kWorkoutLineSize];
    for (const char* path : {kWorkouts.current, kWorkouts.previous}) {
        auto file = openFile(path, "rb");
        while (file && std::fgets(line, sizeof(line), file.get())) {
            if (lineLength(line) && std::strncmp(line, prefix, length) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool recoverCheckpoint() {
    auto file = openFile(kOpenWorkout, "rb");
    if (!file) {
        return errno == ENOENT;
    }
    char line[kWorkoutLineSize];
    const bool readOk = std::fgets(line, sizeof(line), file.get()) != nullptr;
    const bool ioError = std::ferror(file.get()) != 0;
    // Always close the file handle before allocating cJSON objects.
    file.reset();
    if (ioError) {
        return false;
    }
    const size_t length = readOk ? lineLength(line) : 0;
    const uint32_t allocBefore = allocFailCount.load(std::memory_order_relaxed);
    using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
    Json json(length ? cJSON_ParseWithOpts(line, nullptr, true) : nullptr, cJSON_Delete);
    if (length && !json) {
        const bool allocFailed = allocFailCount.load(std::memory_order_relaxed) != allocBefore;
        const bool oomSuspected = allocFailed || esp_get_free_heap_size() < 4096 ||
                                  (looksLikeJsonObjectLine(line, length) && cJSON_GetErrorPtr() == nullptr);
        if (oomSuspected) {
            return false;
        }
    }
    const auto get = [&json](const char* name) { return cJSON_GetObjectItemCaseSensitive(json.get(), name); };
    const auto* kind = cJSON_GetStringValue(get("kind"));
    const double running = cJSON_GetNumberValue(get("running_s"));
    const double startMs = cJSON_GetNumberValue(get("start_uptime_ms"));
    const double bootCount = cJSON_GetNumberValue(get("boot_count"));
    const char* outcome = "discarded (invalid)";
    if (cJSON_IsTrue(get("open")) && kind && (std::strcmp(kind, "walk") == 0 || std::strcmp(kind, "run") == 0) &&
        running >= 0 && running < 1e12 && startMs >= 0 && startMs < 1e15 && bootCount >= 0 && bootCount <= UINT32_MAX) {
        WorkoutSummary summary;
        summary.kind = std::strcmp(kind, "walk") == 0 ? WorkoutKind::Walk : WorkoutKind::Run;
        summary.runningMs = std::llround(running * 1000);
        summary.startMs = static_cast<TimeMs>(startMs);
        if (!summary.shouldSave()) {
            outcome = "discarded (short walk)";
        } else if (isArchived(summary, static_cast<unsigned>(bootCount))) {
            outcome = "already archived";
        } else {
            cJSON_DeleteItemFromObjectCaseSensitive(json.get(), "open");
            cJSON_DeleteItemFromObjectCaseSensitive(json.get(), "end_reason");
            if ((!get("resumes") && !cJSON_AddNumberToObject(json.get(), "resumes", 0)) ||
                (!get("gap_s") && !cJSON_AddNumberToObject(json.get(), "gap_s", 0)) ||
                !cJSON_AddStringToObject(json.get(), "end_reason", workoutEndName(WorkoutEnd::Reboot))) {
                return false;
            }
            if (!cJSON_PrintPreallocated(json.get(), line, sizeof(line) - 1, false)) {
                return false;
            }
            const auto outLength = std::strlen(line);
            line[outLength] = '\n';
            if (!appendWorkoutLine(line, outLength + 1)) {
                return false;
            }
            outcome = "saved (reboot)";
        }
    }
    if (!removeCheckpoint()) {
        return false;
    }
    logPromptly("Open workout checkpoint %s", outcome);
    return true;
}

const char* httpReasonPhrase(int code) {
    switch (code) {
        case 200: return "OK";
        case 202: return "Accepted";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 409: return "Conflict";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "OK";
    }
}

WriteResult socketWrite(int fd, const char* data, size_t len) {
    if (fd < 0) {
        return {WriteStatus::Failed, 0};
    }
    const ssize_t sent = ::lwip_send(fd, data, len, MSG_DONTWAIT);
    if (sent > 0) {
        return {WriteStatus::Ok, static_cast<size_t>(sent)};
    }
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return {WriteStatus::WouldBlock, 0};
    }
    return {WriteStatus::Failed, 0};
}

void recordHttpCompletion(uint64_t startMs, int statusCode, const HttpStreamMetrics& metrics) {
    const uint64_t now = nowMs();
    const auto elapsed = static_cast<uint32_t>(now >= startMs ? now - startMs : 0);
    httpLastDoneMs.store(static_cast<uint32_t>(now), std::memory_order_relaxed);
    httpLastResponseMs.store(elapsed, std::memory_order_relaxed);
    uint32_t prevMax = httpMaxResponseMs.load(std::memory_order_relaxed);
    while (elapsed > prevMax && !httpMaxResponseMs.compare_exchange_weak(prevMax, elapsed, std::memory_order_relaxed)) {
    }
    httpLastStatusCode.store(statusCode, std::memory_order_relaxed);
    httpStreamBytes.fetch_add(metrics.bytesSent, std::memory_order_relaxed);
    httpShortWrites.fetch_add(metrics.shortWrites, std::memory_order_relaxed);
    if (metrics.failed) {
        httpWriteFailures.fetch_add(1, std::memory_order_relaxed);
    }
    if (metrics.timedOut) {
        httpWriteTimeouts.fetch_add(1, std::memory_order_relaxed);
    }
}

bool sendChunkedHeader(int fd, int code, const char* contentType, uint64_t startMs, HttpStreamMetrics& metrics,
                       bool keepAlive) {
    char header[224];
    const char* conn = keepAlive ? "keep-alive\r\nKeep-Alive: timeout=15" : "close";
    const int n = std::snprintf(header, sizeof(header),
                                "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nAccept-Ranges: none\r\n"
                                "Transfer-Encoding: chunked\r\nConnection: %s\r\n\r\n",
                                code, httpReasonPhrase(code), contentType, conn);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(header)) {
        metrics.failed = true;
        return false;
    }
    auto writeFn = [fd](const char* d, size_t l) { return socketWrite(fd, d, l); };
    auto nowFn = []() { return static_cast<uint64_t>(nowMs()); };
    auto yieldFn = []() { vTaskDelay(pdMS_TO_TICKS(5)); };
    return writeAllBounded(header, static_cast<size_t>(n), startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs,
                           writeFn, nowFn, yieldFn, metrics);
}

size_t readLimit(WebServer& server, const char* name, size_t available, bool* hasExplicitLimit = nullptr) {
    const String arg = server.arg(name);
    if (hasExplicitLimit) {
        *hasExplicitLimit = arg.length() > 0;
        if (arg.length() > 0) {
            for (unsigned i = 0; i < arg.length(); ++i) {
                if (arg[i] < '0' || arg[i] > '9') {
                    *hasExplicitLimit = false;
                    break;
                }
            }
        }
    }
    return parseByteLimit(arg.c_str(), available);
}

size_t fileSizeOf(const char* path) {
    struct stat info{};
    if (::stat(path, &info) != 0 || info.st_size < 0) {
        return 0;
    }
    return static_cast<size_t>(info.st_size);
}

template <typename WriteFn, typename NowFn, typename YieldFn>
bool streamLogFileFrom(const char* path, size_t offset, ChunkedWriter& writer,
                       WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn) {
    auto file = openFile(path, "rb");
    if (!file) {
        return true;
    }
    if (offset > 0 && std::fseek(file.get(), static_cast<long>(offset), SEEK_SET) != 0) {
        return true;
    }
    char line[kLogLineSize];
    while (std::fgets(line, sizeof(line), file.get())) {
        const auto length = lineLength(line);
        if (length > 1 && !writer.write(line, length, writeFn, nowFn, yieldFn)) {
            return false;
        }
    }
    return true;
}

template <typename WriteFn, typename NowFn, typename YieldFn>
bool sendWorkoutFile(const char* path, size_t& remaining, bool& comma, ChunkedWriter& writer,
                     WriteFn&& writeFn, NowFn&& nowFn, YieldFn&& yieldFn) {
    if (!remaining) {
        return true;
    }
    auto file = openFile(path, "rb");
    if (!file) {
        return true;
    }
    // Each segment fits in a 16-bit file offset. Reuse this index on the HTTP task.
    static uint16_t offsets[kWorkoutLimit];
    char line[kWorkoutLineSize];
    size_t count = 0;
    for (long offset = 0; count < kWorkoutLimit && std::fgets(line, sizeof(line), file.get());
         offset = std::ftell(file.get())) {
        const auto length = lineLength(line);
        if (length >= 3 && line[0] == '{' && line[length - 2] == '}') {
            offsets[count++] = static_cast<uint16_t>(offset);
        }
    }
    while (count && remaining) {
        if (std::fseek(file.get(), offsets[--count], SEEK_SET) != 0 || !std::fgets(line, sizeof(line), file.get())) {
            break;
        }
        const auto length = lineLength(line);
        if (!length) {
            break;
        }
        if (comma && !writer.write(",", 1, writeFn, nowFn, yieldFn)) {
            return false;
        }
        if (!writer.write(line, length - 1, writeFn, nowFn, yieldFn)) {
            return false;
        }
        comma = true;
        --remaining;
    }
    return true;
}

}  // namespace

TimeMs nowMs() { return static_cast<TimeMs>(esp_timer_get_time()) / 1000; }

const char kFirmwareBuildTime[] = __DATE__ " " __TIME__;

Timestamp captureTimestamp() {
    return {nowMs(), timeSynced.load() ? std::time(nullptr) : 0};
}

bool markTimeSynced() { return !timeSynced.exchange(true); }

void formatLocalTime(Timestamp stamp, char (&iso)[26]) {
    iso[0] = '\0';
    std::tm local{};
    char compact[25];
    if (stamp.wallTime > 0 && localtime_r(&stamp.wallTime, &local) &&
        std::strftime(compact, sizeof(compact), "%Y-%m-%dT%H:%M:%S%z", &local) == 24) {
        std::snprintf(iso, sizeof(iso), "%.22s:%s", compact, compact + 22);
    }
}

const char* workoutEndName(WorkoutEnd reason) {
    switch (reason) {
        case WorkoutEnd::WatchJoined: return "watch_joined";
        case WorkoutEnd::WatchLeft: return "watch_left";
        case WorkoutEnd::BeltIdle: return "belt_idle";
        case WorkoutEnd::R2Drop: return "r2_drop";
        case WorkoutEnd::StatusTimeout: return "status_timeout";
        case WorkoutEnd::Reboot: return "reboot";
        case WorkoutEnd::User: return "user";
    }
    return "unknown";
}

const char* workoutKindName(WorkoutKind kind) {
    return kind == WorkoutKind::Walk ? "walk" : "run";
}

void registerAllocFailedHook() {
    heap_caps_register_failed_alloc_callback(onAllocFailed);
}

AllocDiag allocDiag() {
    return {
        allocFailCount.load(std::memory_order_relaxed),
        allocFailLastSize.load(std::memory_order_relaxed),
        allocFailLastCaps.load(std::memory_order_relaxed),
    };
}

LogRingDiag logRingDiag() {
    portENTER_CRITICAL(&eventLock);
    const LogRingDiag diag{
        eventCount,
        std::min<uint64_t>(eventCount - savedEvents, kEventCount),
        eventOverwritten,
        eventPendingHwm,
    };
    portEXIT_CRITICAL(&eventLock);
    return diag;
}

HttpDiag httpDiag() {
    return {
        httpWriteFailures.load(std::memory_order_relaxed),
        httpWriteTimeouts.load(std::memory_order_relaxed),
        httpShortWrites.load(std::memory_order_relaxed),
        httpStreamBytes.load(std::memory_order_relaxed),
        httpLastDoneMs.load(std::memory_order_relaxed),
        httpLastResponseMs.load(std::memory_order_relaxed),
        httpMaxResponseMs.load(std::memory_order_relaxed),
        httpLastStatusCode.load(std::memory_order_relaxed),
    };
}

bool sendFixedHttpResponse(WebServer& server, int code, const char* contentType, const char* body, size_t len,
                           bool keepAlive) {
    const uint64_t startMs = nowMs();
    auto client = server.client();
    const int fd = client.fd();
    HttpStreamMetrics metrics{};
    char header[224];
    const char* conn = keepAlive ? "keep-alive\r\nKeep-Alive: timeout=15" : "close";
    const int n = std::snprintf(header, sizeof(header),
                                "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                                "Connection: %s\r\n\r\n",
                                code, httpReasonPhrase(code), contentType, len, conn);
    bool ok = n > 0 && static_cast<size_t>(n) < sizeof(header);
    auto writeFn = [fd](const char* d, size_t l) { return socketWrite(fd, d, l); };
    auto nowFn = []() { return static_cast<uint64_t>(nowMs()); };
    auto yieldFn = []() { vTaskDelay(pdMS_TO_TICKS(5)); };
    if (ok) {
        ok = writeAllBounded(header, static_cast<size_t>(n), startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs,
                             writeFn, nowFn, yieldFn, metrics);
    } else {
        metrics.failed = true;
    }
    if (ok && len > 0) {
        ok = writeAllBounded(body, len, startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs,
                             writeFn, nowFn, yieldFn, metrics);
    }
    if (!ok) {
        client.stop();
    }
    recordHttpCompletion(startMs, code, metrics);
    return ok;
}

void initTelemetry() {
    initBootHistory();
    workoutQueue = xQueueCreateStatic(kWorkoutQueueSize, sizeof(WorkoutRecord), workoutQueueData, &workoutQueueControl);
    treadmillNvsReady = treadmillPreferences.begin("treadmill");
    if (!treadmillNvsReady) {
        logEvent("R2 could not open treadmill NVS");
        return;
    }
    ksFitRelease = treadmillPreferences.getBool(kKsFitReleaseKey, false);
    if (treadmillPreferences.isKey(kTreadmillKey)) {
        const auto size = treadmillPreferences.getBytesLength(kTreadmillKey);
        std::string record(size, '\0');
        TreadmillAddress address{};
        if (size >= sizeof(address) && treadmillPreferences.getBytes(kTreadmillKey, record.data(), size) == size) {
            std::memcpy(&address, record.data(), sizeof(address));
            treadmill.saved = address;
            treadmill.name = record.substr(sizeof(address));
        } else {
            logEvent("R2 could not read saved treadmill from NVS");
        }
    }
}

bool ksFitReleaseEnabled() { return ksFitRelease.load(); }

void changeSettings(WebServer& server) {
    const auto value = server.arg(kKsFitReleaseKey);
    if (value != "0" && value != "1") {
        server.send(400, "text/plain", "ksfit_release must be 0 or 1");
        return;
    }
    const bool enabled = value == "1";
    bool saved;
    {
        const std::lock_guard<std::mutex> lock(treadmillMutex);
        saved = treadmillNvsReady &&
                (ksFitReleaseEnabled() == enabled || treadmillPreferences.putBool(kKsFitReleaseKey, enabled) == 1);
        if (saved) {
            ksFitRelease = enabled;
        }
    }
    logEvent("HTTP POST /settings, ksfit_release=%s%s", value.c_str(), saved ? "" : ", NVS error");
    server.send(saved ? 204 : 500);
}

TreadmillBinding treadmillBinding() {
    const std::lock_guard<std::mutex> lock(treadmillMutex);
    return treadmill;
}

void rememberTreadmill(const TreadmillCandidate& candidate, uint32_t searchRevision) {
    const std::lock_guard<std::mutex> lock(treadmillMutex);
    treadmill.name = candidate.name;
    // A discovery already underway when /forget arrived may connect, then the next search starts fresh.
    if (searchRevision != treadmill.revision) {
        return;
    }
    const auto& address = candidate.address;
    std::string record(reinterpret_cast<const char*>(&address), sizeof(address));
    record += candidate.name;
    if (treadmillNvsReady && treadmillPreferences.putBytes(kTreadmillKey, record.data(), record.size()) == record.size()) {
        treadmill.saved = address;
    } else {
        logEvent("R2 accepted but could not save treadmill to NVS");
    }
}

bool sendTreadmill(WebServer& server, bool keepAlive) {
    const auto binding = treadmillBinding();
    auto* json = cJSON_CreateObject();
    const auto* saved = binding.saved
        ? cJSON_AddStringToObject(json, "saved", NimBLEAddress(binding.saved->bytes.data(), binding.saved->type).toString().c_str())
        : cJSON_AddNullToObject(json, "saved");
    auto* body = saved && cJSON_AddStringToObject(json, "name", binding.name.c_str()) ? cJSON_PrintUnformatted(json) : nullptr;
    cJSON_Delete(json);
    if (body) {
        const bool ok = sendFixedHttpResponse(server, 200, "application/json", body, std::strlen(body), keepAlive);
        cJSON_free(body);
        return ok;
    } else {
        server.send(500);
        return false;
    }
}

void forgetTreadmill(WebServer& server) {
    bool cleared;
    {
        const std::lock_guard<std::mutex> lock(treadmillMutex);
        cleared = treadmillNvsReady &&
                  (!treadmillPreferences.isKey(kTreadmillKey) || treadmillPreferences.remove(kTreadmillKey));
        if (cleared) {
            treadmill.saved.reset();
            ++treadmill.revision;
        }
    }
    logEvent("HTTP POST /treadmill/forget, %s", cleared ? "cleared" : "NVS error");
    server.send(cleared ? 204 : 500);
}

static void logFormatted(bool urgent, const char* format, va_list args) {
    LogEvent event{captureTimestamp(), {}};
    std::vsnprintf(event.text, sizeof(event.text), format, args);
    for (char& ch : event.text) {
        if (ch && static_cast<unsigned char>(ch) < ' ') {
            ch = ' ';
        }
    }
    addEvent(event, urgent);
}

void logEvent(const char* format, ...) {
    va_list args;
    va_start(args, format);
    logFormatted(false, format, args);
    va_end(args);
}

void logPromptly(const char* format, ...) {
    va_list args;
    va_start(args, format);
    logFormatted(true, format, args);
    va_end(args);
}

void updateUptimeHeartbeat(TimeMs now) {
    static uint32_t last = kUnknownUptime;
    const auto seconds = static_cast<uint32_t>(now / 1000);
    if (seconds != last) {
        heartbeat = seconds;
        __sync_synchronize();
        heartbeatInverse = ~seconds;
        last = seconds;
    }
}

void queueWorkout(const WorkoutRecord& workout) {
    if (xQueueSend(workoutQueue, &workout, 0) != pdTRUE) {
        logEvent("Workout storage queue full");
        Serial.println("Workout storage queue full");
    }
}

void mountTelemetry() {
    mounted = LittleFS.begin(true, kMountPoint);
    if (!mounted) {
        logEvent("LittleFS mount failed");
        Serial.println("LittleFS mount failed");
        return;
    }
    std::remove(kOpenWorkoutTemp);
    recoveryPending = !recoverCheckpoint();
    serviceTelemetry(std::nullopt);
}

void serviceTelemetry(const std::optional<WorkoutRecord>& openWorkout) {
    const auto now = nowMs();
    if (timeSynced.load() && !currentBoot().wallTime) {
        currentBoot().wallTime = std::time(nullptr) - static_cast<std::time_t>(now / 1000);
        bootNeedsSave = true;
        retryBootAt = now;
    }
    if (bootNeedsSave && bootNvsReady && now >= retryBootAt) {
        bootNeedsSave = !saveBootHistory();
        retryBootAt = now + kFlushIntervalMs;
    }
    if (!mounted) {
        return;
    }
    if ((now >= nextFlush || promptFlush.load()) && now >= retryLogAt) {
        promptFlush.exchange(false);
        if (flushLog()) {
            nextFlush = now + kFlushIntervalMs;
        } else {
            Serial.println("Could not append debug log to LittleFS");
            promptFlush = true;
            retryLogAt = now + kRetryIntervalMs;
        }
    }
    if (recoveryPending && now >= retryCheckpointAt) {
        recoveryPending = !recoverCheckpoint();
        retryCheckpointAt = now + kRetryIntervalMs;
    }
    // Keep the prior boot's checkpoint intact until it has reached the archive.
    if (recoveryPending) {
        return;
    }
    WorkoutRecord workout;
    while (now >= retryWorkoutAt && xQueuePeek(workoutQueue, &workout, 0) == pdTRUE) {
        if (workout.summary.shouldSave() && !appendWorkout(workout)) {
            Serial.println("Could not append workout to LittleFS");
            retryWorkoutAt = now + kFlushIntervalMs;
            break;
        }
        finishedSequence = workout.sequence;
        xQueueReceive(workoutQueue, &workout, 0);
    }
    if (now < retryCheckpointAt) {
        return;
    }
    if (checkpointSequence && checkpointSequence <= finishedSequence) {
        if (!removeCheckpoint()) {
            retryCheckpointAt = now + kRetryIntervalMs;
            return;
        }
        checkpointSequence = 0;
    }
    if (openWorkout && openWorkout->sequence > finishedSequence &&
        (openWorkout->sequence != checkpointSequence || now >= nextCheckpoint)) {
        // Finish records are ordered before an open snapshot. Do not overwrite an
        // older session's recovery file while its finished record still needs writing.
        if (checkpointSequence && xQueuePeek(workoutQueue, &workout, 0) == pdTRUE &&
            checkpointSequence >= workout.sequence) {
            return;
        }
        if (writeCheckpoint(*openWorkout)) {
            checkpointSequence = openWorkout->sequence;
            nextCheckpoint = now + kCheckpointIntervalMs;
        } else {
            Serial.println("Could not write open workout checkpoint");
            retryCheckpointAt = now + kRetryIntervalMs;
        }
    }
}

static void formatPreviousUptime(const BootEntry& entry, char (&value)[16]) {
    std::strcpy(value, "null");
    if (entry.previousUptime != kUnknownUptime) {
        std::snprintf(value, sizeof(value), "%u", static_cast<unsigned>(entry.previousUptime));
    }
}

void formatBootStatus(char (&value)[128]) {
    const auto& boot = currentBoot();
    char uptime[16];
    formatPreviousUptime(boot, uptime);
    std::snprintf(value, sizeof(value), "{\"count\":%u,\"reset_reason\":\"%s\",\"previous_uptime_s\":%s}",
                  static_cast<unsigned>(boots.count), resetName(boot.reason), uptime);
}

bool sendBoots(WebServer& server, bool keepAlive) {
    const uint64_t startMs = nowMs();
    auto client = server.client();
    const int fd = client.fd();
    HttpStreamMetrics headerMetrics{};
    if (!sendChunkedHeader(fd, 200, "application/json", startMs, headerMetrics, keepAlive)) {
        client.stop();
        recordHttpCompletion(startMs, 200, headerMetrics);
        return false;
    }
    auto writeFn = [fd](const char* d, size_t l) { return socketWrite(fd, d, l); };
    auto nowFn = []() { return static_cast<uint64_t>(nowMs()); };
    auto yieldFn = []() { vTaskDelay(pdMS_TO_TICKS(5)); };
    ChunkedWriter writer(httpScratch, sizeof(httpScratch), startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs);
    bool ok = writer.write("[", 1, writeFn, nowFn, yieldFn);
    const auto count = std::min<size_t>(boots.count, std::size(boots.entries));
    for (size_t i = 0; ok && i < count; ++i) {
        const auto number = boots.count - i;
        const auto& boot = boots.entries[(number - 1) % std::size(boots.entries)];
        char iso[26], time[28] = "null", uptime[16], line[168];
        formatLocalTime({0, static_cast<std::time_t>(boot.wallTime)}, iso);
        if (*iso) {
            std::snprintf(time, sizeof(time), "\"%s\"", iso);
        }
        formatPreviousUptime(boot, uptime);
        const auto length = std::snprintf(line, sizeof(line),
            "%s{\"count\":%u,\"reset_reason\":\"%s\",\"previous_uptime_s\":%s,\"time\":%s}",
            i ? "," : "", static_cast<unsigned>(number), resetName(boot.reason), uptime, time);
        if (length > 0 && static_cast<size_t>(length) < sizeof(line)) {
            ok = writer.write(line, static_cast<size_t>(length), writeFn, nowFn, yieldFn);
        }
    }
    if (ok) {
        ok = writer.write("]", 1, writeFn, nowFn, yieldFn);
    }
    if (ok) {
        ok = writer.finish(writeFn, nowFn, yieldFn);
    }
    if (!ok) {
        client.stop();
    }
    HttpStreamMetrics total = writer.metrics();
    total.bytesSent += headerMetrics.bytesSent;
    total.shortWrites += headerMetrics.shortWrites;
    recordHttpCompletion(startMs, 200, total);
    return ok;
}

void formatLittleFsFree(char (&value)[16]) {
    std::strcpy(value, "null");
    if (mounted) {
        size_t total = 0;
        size_t used = 0;
        if (esp_littlefs_info(kLittleFsLabel, &total, &used) == ESP_OK && total && used <= total) {
            std::snprintf(value, sizeof(value), "%zu", total - used);
        }
    }
}

bool sendWorkouts(WebServer& server, bool keepAlive) {
    if (!mounted) {
        static constexpr char kMsg[] = "LittleFS unavailable";
        return sendFixedHttpResponse(server, 503, "text/plain", kMsg, sizeof(kMsg) - 1, keepAlive);
    }
    const uint64_t startMs = nowMs();
    auto remaining = readLimit(server, "limit", kWorkoutLimit);
    auto client = server.client();
    const int fd = client.fd();
    HttpStreamMetrics headerMetrics{};
    if (!sendChunkedHeader(fd, 200, "application/json", startMs, headerMetrics, keepAlive)) {
        client.stop();
        recordHttpCompletion(startMs, 200, headerMetrics);
        return false;
    }
    auto writeFn = [fd](const char* d, size_t l) { return socketWrite(fd, d, l); };
    auto nowFn = []() { return static_cast<uint64_t>(nowMs()); };
    auto yieldFn = []() { vTaskDelay(pdMS_TO_TICKS(5)); };
    ChunkedWriter writer(httpScratch, sizeof(httpScratch), startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs);
    bool comma = false;
    bool ok = writer.write("[", 1, writeFn, nowFn, yieldFn);
    if (ok && remaining) {
        ok = sendWorkoutFile(kWorkouts.current, remaining, comma, writer, writeFn, nowFn, yieldFn);
    }
    if (ok && remaining) {
        ok = sendWorkoutFile(kWorkouts.previous, remaining, comma, writer, writeFn, nowFn, yieldFn);
    }
    if (ok) {
        ok = writer.write("]", 1, writeFn, nowFn, yieldFn);
    }
    if (ok) {
        ok = writer.finish(writeFn, nowFn, yieldFn);
    }
    if (!ok) {
        client.stop();
    }
    HttpStreamMetrics total = writer.metrics();
    total.bytesSent += headerMetrics.bytesSent;
    total.shortWrites += headerMetrics.shortWrites;
    recordHttpCompletion(startMs, 200, total);
    return ok;
}

bool sendLog(WebServer& server, bool keepAlive) {
    const uint64_t startMs = nowMs();
    const auto head = eventHead();
    const auto pending = pendingFrom(head);
    const size_t pendingCount = static_cast<size_t>(head - pending);
    bool explicitLimit = false;
    const size_t limit = readLimit(server, "lines", SIZE_MAX, &explicitLimit);

    auto client = server.client();
    const int fd = client.fd();
    HttpStreamMetrics headerMetrics{};
    if (!sendChunkedHeader(fd, 200, "text/plain", startMs, headerMetrics, keepAlive)) {
        client.stop();
        recordHttpCompletion(startMs, 200, headerMetrics);
        return false;
    }
    auto writeFn = [fd](const char* d, size_t l) { return socketWrite(fd, d, l); };
    auto nowFn = []() { return static_cast<uint64_t>(nowMs()); };
    auto yieldFn = []() { vTaskDelay(pdMS_TO_TICKS(5)); };
    ChunkedWriter writer(httpScratch, sizeof(httpScratch), startMs, kHttpIdleTimeoutMs, kHttpTotalTimeoutMs);
    bool ok = true;

    if (!explicitLimit || limit > 0) {
        size_t needPrev = 0;
        size_t prevOffset = 0;
        size_t currOffset = 0;
        bool sendPrev = false;
        bool sendCurr = false;
        uint64_t pendingStart = pending;

        if (!explicitLimit) {
            sendPrev = mounted;
            sendCurr = mounted;
        } else if (limit <= pendingCount) {
            pendingStart = head - limit;
        } else if (mounted) {
            const size_t needFiles = limit - pendingCount;
            char scanBuf[kLogScanScratchSize];
            const size_t currSize = fileSizeOf(kLogs.current);
            if (currSize > 0) {
                auto currFile = openFile(kLogs.current, "rb");
                if (currFile) {
                    const auto plan = findLogTailOffset(currSize, needFiles, scanBuf, sizeof(scanBuf),
                        [&currFile](size_t off, char* dst, size_t len) {
                            if (std::fseek(currFile.get(), static_cast<long>(off), SEEK_SET) != 0) {
                                return size_t{0};
                            }
                            return std::fread(dst, 1, len, currFile.get());
                        });
                    currOffset = plan.offset;
                    sendCurr = plan.linesFound > 0;
                    needPrev = needFiles > plan.linesFound ? needFiles - plan.linesFound : 0;
                } else {
                    needPrev = needFiles;
                }
            } else {
                needPrev = needFiles;
            }
            if (needPrev > 0) {
                const size_t prevSize = fileSizeOf(kLogs.previous);
                if (prevSize > 0) {
                    auto prevFile = openFile(kLogs.previous, "rb");
                    if (prevFile) {
                        const auto plan = findLogTailOffset(prevSize, needPrev, scanBuf, sizeof(scanBuf),
                            [&prevFile](size_t off, char* dst, size_t len) {
                                if (std::fseek(prevFile.get(), static_cast<long>(off), SEEK_SET) != 0) {
                                    return size_t{0};
                                }
                                return std::fread(dst, 1, len, prevFile.get());
                            });
                        prevOffset = plan.offset;
                        sendPrev = plan.linesFound > 0;
                    }
                }
            }
        }

        // Open and close one segment at a time.
        if (ok && sendPrev) {
            ok = streamLogFileFrom(kLogs.previous, prevOffset, writer, writeFn, nowFn, yieldFn);
        }
        if (ok && sendCurr) {
            ok = streamLogFileFrom(kLogs.current, currOffset, writer, writeFn, nowFn, yieldFn);
        }
        for (auto index = pendingStart; ok && index < head; ++index) {
            LogEvent event;
            if (copyEvent(index, event)) {
                char line[kLogLineSize];
                const auto length = formatEvent(event, line);
                if (length > 0 && length < sizeof(line)) {
                    ok = writer.write(line, length, writeFn, nowFn, yieldFn);
                }
            }
        }
    }

    if (ok) {
        ok = writer.finish(writeFn, nowFn, yieldFn);
    }
    if (!ok) {
        client.stop();
    }
    HttpStreamMetrics total = writer.metrics();
    total.bytesSent += headerMetrics.bytesSent;
    total.shortWrites += headerMetrics.shortWrites;
    recordHttpCompletion(startMs, 200, total);
    return ok;
}

}  // namespace treadpod
