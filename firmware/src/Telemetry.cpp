#include "Telemetry.h"

#include <LittleFS.h>
#include <NimBLEAddress.h>
#include <Preferences.h>
#include <WebServer.h>
#include <cJSON.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

namespace treadpod {
namespace {

constexpr size_t kEventCount = 200;
constexpr size_t kWorkoutQueueSize = 8;
constexpr size_t kWorkoutLimit = 500;
constexpr TimeMs kFlushIntervalMs = 30000;
constexpr char kMountPoint[] = "/littlefs";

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
    char text[80];
};

struct PendingWorkout {
    WorkoutSummary summary;
    Timestamp start;
    Timestamp end;
};

std::atomic<bool> timeSynced{false};
LogEvent events[kEventCount];
portMUX_TYPE eventLock = portMUX_INITIALIZER_UNLOCKED;
uint64_t eventCount = 0;
uint64_t savedEvents = 0;
StaticQueue_t workoutQueueControl;
alignas(PendingWorkout) uint8_t workoutQueueData[kWorkoutQueueSize * sizeof(PendingWorkout)];
QueueHandle_t workoutQueue = nullptr;
bool mounted = false;
TimeMs nextFlush = 0;
TimeMs retryWorkoutAt = 0;

constexpr char kTreadmillKey[] = "peer";
constexpr char kKsFitReleaseKey[] = "ksfit_release";
static_assert(sizeof(TreadmillAddress) == 7);
Preferences treadmillPreferences;
bool treadmillNvsReady = false;
std::mutex treadmillMutex;
TreadmillBinding treadmill;
std::atomic<bool> ksFitRelease{false};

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

size_t formatEvent(const LogEvent& event, char (&line)[128]) {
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
        char line[128];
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

bool appendWorkout(const PendingWorkout& workout) {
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
    char line[448];
    const int length = std::snprintf(line, sizeof(line),
        "{\"kind\":\"%s\",\"start_time\":%s,\"end_time\":%s,\"start_uptime_ms\":%llu,\"end_uptime_ms\":%llu,"
        "\"running_s\":%.3f,\"distance_m_integrated\":%.2f,\"r2_distance_raw\":%d,\"r2_time_s\":%d,"
        "\"steps\":%d,\"avg_kmh\":%.2f,\"max_kmh\":%.1f,\"avg_spm\":%.2f,\"end_reason\":\"%s\"}\n",
        workoutKindName(summary.kind), startJson, endJson, static_cast<unsigned long long>(summary.startMs),
        static_cast<unsigned long long>(summary.endMs), summary.runningMs / 1000.0, summary.distanceM,
        summary.r2DistanceRaw, summary.r2TimeS, summary.steps, summary.avgKmh(), summary.maxKmh,
        summary.avgSpm(), workoutEndName(summary.reason));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(line)) {
        return false;
    }
    size_t size;
    auto file = openAppend(kWorkouts, length, size);
    if (!file) {
        return false;
    }
    const bool written = std::fwrite(line, 1, length, file.get()) == static_cast<size_t>(length);
    return commitAppend(std::move(file), kWorkouts.current, size, written);
}

size_t readLimit(WebServer& server, const char* name, size_t available) {
    const String arg = server.arg(name);
    if (arg.length() == 0) {
        return available;
    }
    size_t value = 0;
    for (unsigned i = 0; i < arg.length(); ++i) {
        if (arg[i] < '0' || arg[i] > '9') {
            return available;
        }
        value = std::min(available, value * 10 + (arg[i] - '0'));
    }
    return value;
}

size_t lineLength(const char* line) {
    const auto length = std::strlen(line);
    return length && line[length - 1] == '\n' ? length : 0;
}

size_t countLogLines(FILE* file) {
    char line[128];
    size_t count = 0;
    while (file && std::fgets(line, sizeof(line), file)) {
        count += lineLength(line) != 0;
    }
    return count;
}

void sendLogTail(WebServer& server, FILE* file, size_t skip) {
    if (!file) {
        return;
    }
    std::rewind(file);
    char line[128];
    while (server.client().connected() && std::fgets(line, sizeof(line), file)) {
        const auto length = lineLength(line);
        if (length && skip) {
            --skip;
        } else if (length) {
            server.sendContent(line, length);
        }
    }
}

void sendWorkoutFile(WebServer& server, const char* path, size_t& remaining, bool& comma) {
    auto file = openFile(path, "rb");
    if (!file || !remaining) {
        return;
    }
    // Each segment fits in a 16-bit file offset. Reuse this index on the HTTP task.
    static uint16_t offsets[kWorkoutLimit];
    char line[448];
    size_t count = 0;
    for (long offset = 0; count < kWorkoutLimit && std::fgets(line, sizeof(line), file.get());
         offset = std::ftell(file.get())) {
        const auto length = lineLength(line);
        if (length >= 3 && line[0] == '{' && line[length - 2] == '}') {
            offsets[count++] = offset;
        }
    }
    while (count && remaining && server.client().connected()) {
        if (std::fseek(file.get(), offsets[--count], SEEK_SET) != 0 || !std::fgets(line, sizeof(line), file.get())) {
            break;
        }
        const auto length = lineLength(line);
        if (!length) {
            break;
        }
        if (comma) {
            server.sendContent(",", 1);
        }
        server.sendContent(line, length - 1);
        comma = true;
        --remaining;
    }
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
    }
    return "unknown";
}

const char* workoutKindName(WorkoutKind kind) {
    return kind == WorkoutKind::Walk ? "walk" : "run";
}

void initTelemetry() {
    workoutQueue = xQueueCreateStatic(kWorkoutQueueSize, sizeof(PendingWorkout), workoutQueueData, &workoutQueueControl);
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
        logEvent("R2 accepted and saved %s", NimBLEAddress(address.bytes.data(), address.type).toString().c_str());
    } else {
        logEvent("R2 accepted but could not save treadmill to NVS");
    }
}

void sendTreadmill(WebServer& server) {
    logEvent("HTTP GET /treadmill");
    const auto binding = treadmillBinding();
    auto* json = cJSON_CreateObject();
    const auto* saved = binding.saved
        ? cJSON_AddStringToObject(json, "saved", NimBLEAddress(binding.saved->bytes.data(), binding.saved->type).toString().c_str())
        : cJSON_AddNullToObject(json, "saved");
    auto* body = saved && cJSON_AddStringToObject(json, "name", binding.name.c_str()) ? cJSON_PrintUnformatted(json) : nullptr;
    cJSON_Delete(json);
    if (body) {
        server.send(200, "application/json", body);
        cJSON_free(body);
    } else {
        server.send(500);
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

void logEvent(const char* format, ...) {
    LogEvent event{captureTimestamp(), {}};
    va_list args;
    va_start(args, format);
    std::vsnprintf(event.text, sizeof(event.text), format, args);
    va_end(args);
    for (char& ch : event.text) {
        if (ch && static_cast<unsigned char>(ch) < ' ') {
            ch = ' ';
        }
    }
    portENTER_CRITICAL(&eventLock);
    events[eventCount % kEventCount] = event;
    ++eventCount;
    portEXIT_CRITICAL(&eventLock);
}

void queueWorkout(const WorkoutSummary& summary, Timestamp start, Timestamp end) {
    const PendingWorkout workout{summary, start, end};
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
    serviceTelemetry();
}

void serviceTelemetry() {
    if (!mounted) {
        return;
    }
    const auto now = nowMs();
    bool workoutEnded = false;
    PendingWorkout workout;
    while (now >= retryWorkoutAt && xQueuePeek(workoutQueue, &workout, 0) == pdTRUE) {
        workoutEnded = true;
        if (!appendWorkout(workout)) {
            Serial.println("Could not append workout to LittleFS");
            retryWorkoutAt = now + kFlushIntervalMs;
            break;
        }
        xQueueReceive(workoutQueue, &workout, 0);
    }
    if (workoutEnded || now >= nextFlush) {
        if (!flushLog()) {
            Serial.println("Could not append debug log to LittleFS");
        }
        nextFlush = now + kFlushIntervalMs;
    }
}

void formatLittleFsFree(char (&value)[16]) {
    std::strcpy(value, "null");
    if (mounted) {
        const auto total = LittleFS.totalBytes();
        const auto used = LittleFS.usedBytes();
        if (total && used <= total) {
            std::snprintf(value, sizeof(value), "%zu", total - used);
        }
    }
}

void sendWorkouts(WebServer& server) {
    if (!mounted) {
        server.send(503, "text/plain", "LittleFS unavailable");
        return;
    }
    auto remaining = readLimit(server, "limit", kWorkoutLimit);
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "application/json", "");
    server.sendContent("[", 1);
    bool comma = false;
    sendWorkoutFile(server, kWorkouts.current, remaining, comma);
    sendWorkoutFile(server, kWorkouts.previous, remaining, comma);
    server.sendContent("]", 1);
}

void sendLog(WebServer& server) {
    const auto head = eventHead();
    const auto pending = pendingFrom(head);
    auto prev = openFile(kLogs.previous, "rb");
    auto curr = openFile(kLogs.current, "rb");
    const auto prevCount = countLogLines(prev.get());
    const auto currCount = countLogLines(curr.get());
    const size_t total = prevCount + currCount + head - pending;
    const auto skip = total - readLimit(server, "lines", total);
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.send(200, "text/plain", "");
    if (skip < prevCount) {
        sendLogTail(server, prev.get(), skip);
    }
    if (skip < prevCount + currCount) {
        sendLogTail(server, curr.get(), skip > prevCount ? skip - prevCount : 0);
    }
    const auto skipPending = skip > prevCount + currCount ? skip - prevCount - currCount : 0;
    for (auto index = pending + skipPending; index < head && server.client().connected(); ++index) {
        LogEvent event;
        if (copyEvent(index, event)) {
            char line[128];
            const auto length = formatEvent(event, line);
            server.sendContent(line, length);
        }
    }
}

}  // namespace treadpod
