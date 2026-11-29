using System.Text.Json.Serialization;

namespace TreadPod.Core.Board;

public sealed record BoardWatch(bool? Subscribed, int? SubscribedHandles);

public sealed record BoardSession(string? Kind, double? RunningS, double? DistanceM, int? Steps);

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
    [property: JsonPropertyName("ksfit_release")] bool? KsFitRelease = null);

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
    string? Kind = "run");

public sealed record BoardTreadmill(string? Saved, string? Name);
