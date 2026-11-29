#pragma once

#include <Treadmill.h>
#include <Workout.h>
#include <ctime>

class WebServer;

namespace treadpod {

extern const char kFirmwareBuildTime[];

struct Timestamp {
    TimeMs uptimeMs;
    std::time_t wallTime;
};

TimeMs nowMs();
Timestamp captureTimestamp();
bool markTimeSynced();
void formatLocalTime(Timestamp stamp, char (&iso)[26]); // Empty before NTP sync.
const char* workoutEndName(WorkoutEnd reason);
const char* workoutKindName(WorkoutKind kind);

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
void sendTreadmill(WebServer& server);
void forgetTreadmill(WebServer& server);
bool ksFitReleaseEnabled();
void changeSettings(WebServer& server);

// Only the Wi-Fi task mounts, reads, or writes LittleFS.
void mountTelemetry();
void serviceTelemetry(const std::optional<WorkoutRecord>& openWorkout);
void formatBootStatus(char (&value)[128]);
void formatLittleFsFree(char (&value)[16]);
void sendBoots(WebServer& server);
void sendWorkouts(WebServer& server);
void sendLog(WebServer& server);

}  // namespace treadpod
