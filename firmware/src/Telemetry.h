#pragma once

#include <Treadmill.h>
#include <Workout.h>
#include <cstdint>
#include <ctime>

class WebServer;

namespace treadpod {

extern const char kFirmwareBuildTime[];

struct Timestamp {
    TimeMs uptimeMs;
    std::time_t wallTime;
};

struct AllocDiag {
    uint32_t failCount = 0;
    uint32_t lastFailSize = 0;
    uint32_t lastFailCaps = 0;
};

struct LogRingDiag {
    uint64_t total = 0;
    uint64_t pending = 0;
    uint64_t overwritten = 0;
    uint32_t pendingHwm = 0;
};

struct HttpDiag {
    uint32_t writeFailures = 0;
    uint32_t writeTimeouts = 0;
    uint32_t shortWrites = 0;
    uint64_t streamBytes = 0;
    uint32_t lastDoneMs = 0;
    uint32_t lastResponseMs = 0;
    uint32_t maxResponseMs = 0;
    int lastStatusCode = 0;
};

TimeMs nowMs();
Timestamp captureTimestamp();
bool markTimeSynced();
void formatLocalTime(Timestamp stamp, char (&iso)[26]); // Empty before NTP sync.
const char* workoutEndName(WorkoutEnd reason);
const char* workoutKindName(WorkoutKind kind);

void registerAllocFailedHook();
AllocDiag allocDiag();
LogRingDiag logRingDiag();
HttpDiag httpDiag();

void initTelemetry();
void logEvent(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logPromptly(const char* format, ...) __attribute__((format(printf, 1, 2)));
void updateUptimeHeartbeat(TimeMs now);

struct WorkoutRecord {
    WorkoutSummary summary;
    Timestamp start;
    Timestamp end;
    uint32_t sequence;
};

void queueWorkout(const WorkoutRecord& workout);

struct TreadmillBinding {
    std::optional<TreadmillAddress> saved;
    std::string name;
    uint32_t revision = 0;
};

TreadmillBinding treadmillBinding();
void rememberTreadmill(const TreadmillCandidate& candidate, uint32_t searchRevision);
void forgetTreadmill(WebServer& server);
bool ksFitReleaseEnabled();
void changeSettings(WebServer& server);

bool sendFixedHttpResponse(WebServer& server, int code, const char* contentType, const char* body, size_t len,
                           bool keepAlive = false);

// Only the Wi-Fi task mounts, reads, or writes LittleFS.
void mountTelemetry();
void serviceTelemetry(const std::optional<WorkoutRecord>& openWorkout);
void formatBootStatus(char (&value)[128]);
void formatLittleFsFree(char (&value)[16]);
bool sendBoots(WebServer& server, bool keepAlive = false);
bool sendWorkouts(WebServer& server, bool keepAlive = false);
bool sendLog(WebServer& server, bool keepAlive = false);
bool sendTreadmill(WebServer& server, bool keepAlive = false);

}  // namespace treadpod
