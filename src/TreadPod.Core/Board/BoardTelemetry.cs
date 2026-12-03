using System.Text.Json.Serialization;

namespace TreadPod.Core.Board;

public sealed record BoardWatch(bool? Subscribed, int? SubscribedHandles);

// ResumeLeftS counts down while Suspended; it is null otherwise and on firmware before 2026-12-03.
public sealed record BoardSession(string? Kind, double? RunningS, double? DistanceM, int? Steps, bool? Suspended = null,
    int? ResumeLeftS = null);

public sealed record BoardBoot(long? Count, string? ResetReason, long? PreviousUptimeS);

public sealed record BoardStatus(
    long? UptimeMs,
    DateTimeOffset? Time,
    int? WifiRssi,
    BoardWatch? Watch,
    string? R2State,
    int? BeltState,
    double? Kmh,
    int? Spm,
    int? Steps,
    long? WatchConnects,
    long? WatchDisconnects,
    long? R2Connects,
    long? R2Drops,
    long? R2StatusTimeouts,
    string? FirmwareBuildTime,
    long? LittlefsFreeBytes,
    // Steps over the last 10 s; Spm is what the watch gets and is held through step-counter stalls.
    // Missing on firmware before 2026-11-28 evening.
    int? SpmMeasured = null,
    BoardSession? Session = null,
    [property: JsonPropertyName("ksfit_release")] bool? KsFitRelease = null,
    BoardBoot? Boot = null,
    int? R2Rssi = null);

public sealed record BoardWorkout(
    DateTimeOffset? StartTime,
    DateTimeOffset? EndTime,
    long? StartUptimeMs,
    long? EndUptimeMs,
    double? RunningS,
    double? DistanceMIntegrated,
    int? R2DistanceRaw,
    int? R2TimeS,
    int? Steps,
    double? AvgKmh,
    double? MaxKmh,
    double? AvgSpm,
    string? EndReason,
    string? Kind = "run",
    int? Resumes = null,
    double? GapS = null,
    long? MaxStatusGapMs = null,
    int? R2RssiMin = null,
    double? R2RssiAvg = null,
    long? HttpRequests = null);

public sealed record BoardTreadmill(string? Saved, string? Name);
