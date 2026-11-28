namespace TreadPod.Core.Board;

public sealed record BoardWatch(bool? Subscribed, int? SubscribedHandles);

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
    long? LittlefsFreeBytes);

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
    string? EndReason);

public sealed record BoardTreadmill(string? Saved, string? Name);
