using System.Net;
using TreadPod.Core.Board;
using Xunit;

namespace TreadPod.Tests;

public sealed class BoardClientTests
{
    internal const string StatusJson = """
        {"uptime_ms":169706,"time":"2026-11-28T20:13:42+02:00","wifi_rssi":-49,"watch":{"subscribed":true,"subscribed_handles":1},"r2_state":"streaming","belt_state":1,"kmh":0.5,"spm":67,"steps":45,"watch_connects":1,"watch_disconnects":0,"r2_connects":3,"r2_drops":0,"r2_status_timeouts":0,"firmware_build_time":"Nov 28 2026 19:58:58","littlefs_free_bytes":114688}
        """;

    internal const string WorkoutJson = """
        {"start_time":"2026-11-28T20:14:56+02:00","end_time":"2026-11-28T20:16:40+02:00","start_uptime_ms":244343,"end_uptime_ms":347827,"running_s":68.153,"distance_m_integrated":55.32,"r2_distance_raw":5,"r2_time_s":68,"steps":94,"avg_kmh":2.92,"max_kmh":3.0,"avg_spm":82.91,"end_reason":"watch_left"}
        """;

    internal static string StatusWithSession => StatusJson.TrimEnd()[..^1] +
        ""","ksfit_release":false,"session":{"kind":"walk","running_s":125.75,"distance_m":149.8,"steps":258}}""";

    internal static string WalkJson => WorkoutJson.TrimEnd()[..^1] + ""","kind":"walk"}""";

    [Fact]
    public async Task ParsesFirmwarePayloadsAndKeepsWorkoutOrder()
    {
        using var http = new HttpClient(new FakeBoardHandler(request => request.RequestUri!.PathAndQuery switch
        {
            "/status" => FakeBoardHandler.Ok(StatusJson),
            "/workouts" => FakeBoardHandler.Ok($"[{WorkoutJson},null,{WalkJson},{{\"steps\":10,\"start_time\":null,\"future_field\":true}}]"),
            "/treadmill" => FakeBoardHandler.Ok("""{"saved":"82:20:00:28:45:ab","name":"KS-SC-BLR2C"}"""),
            "/log?lines=200" => FakeBoardHandler.Ok("uptime_ms=52 Boot\n2026-11-28T20:14:50+02:00 R2 connected\n"),
            _ => throw new InvalidOperationException()
        }));
        var board = new BoardClient(http, new Uri("http://treadpod.local"));

        Assert.True(await board.PollStatusAsync());
        var status = Assert.IsType<BoardStatus>(board.LastStatus);
        Assert.Equal(169706L, status.UptimeMs);
        Assert.Equal(TimeSpan.FromHours(2), status.Time!.Value.Offset);
        Assert.Equal(-49, status.WifiRssi);
        Assert.True(status.Watch!.Subscribed);
        Assert.Equal(1, status.Watch.SubscribedHandles);
        Assert.Equal("streaming", status.R2State);
        Assert.Equal(1, status.BeltState);
        Assert.Equal(0.5, status.Kmh);
        Assert.Equal(67, status.Spm);
        Assert.Null(status.SpmMeasured);
        Assert.Equal(45, status.Steps);
        Assert.Equal(0L, status.WatchDisconnects);
        Assert.Equal(3L, status.R2Connects);
        Assert.Equal(0L, status.R2Drops);
        Assert.Equal(0L, status.R2StatusTimeouts);
        Assert.Null(status.Session);
        Assert.Null(status.KsFitRelease);

        var workouts = Assert.IsAssignableFrom<IReadOnlyList<BoardWorkout>>(await board.GetWorkoutsAsync());
        Assert.Equal(3, workouts.Count);
        Assert.Equal(TimeSpan.FromHours(2), workouts[0].StartTime!.Value.Offset);
        Assert.Equal(68.153, workouts[0].RunningS);
        Assert.Equal(55.32, workouts[0].DistanceMIntegrated);
        Assert.Equal(94, workouts[0].Steps);
        Assert.Equal(2.92, workouts[0].AvgKmh);
        Assert.Equal("watch_left", workouts[0].EndReason);
        Assert.Equal("run", workouts[0].Kind);
        Assert.Equal("walk", workouts[1].Kind);
        Assert.Null(workouts[2].StartTime);
        Assert.Null(workouts[2].AvgKmh);

        Assert.Equal(new BoardTreadmill("82:20:00:28:45:ab", "KS-SC-BLR2C"), await board.GetTreadmillAsync());
        Assert.Equal(
            new[] { "uptime_ms=52 Boot", "2026-11-28T20:14:50+02:00 R2 connected" },
            await board.GetLogAsync());
    }

    [Fact]
    public async Task ParsesOpenSessionAndSupportsBothKsFitReleaseValues()
    {
        var enabled = false;
        using var http = new HttpClient(new FakeBoardHandler(request =>
        {
            if (request.Method == HttpMethod.Get)
            {
                Assert.Equal("/status", request.RequestUri!.PathAndQuery);
                return FakeBoardHandler.Ok(enabled
                    ? """{"ksfit_release":true,"session":null}"""
                    : StatusWithSession);
            }

            Assert.Equal(HttpMethod.Post, request.Method);
            Assert.Equal(enabled ? "/settings?ksfit_release=0" : "/settings?ksfit_release=1",
                request.RequestUri!.PathAndQuery);
            enabled = !enabled;
            return new HttpResponseMessage(HttpStatusCode.NoContent);
        }));
        var board = new BoardClient(http, new Uri("http://treadpod.local"));

        Assert.True(await board.PollStatusAsync());
        Assert.False(board.LastStatus!.KsFitRelease);
        Assert.Equal(new BoardSession("walk", 125.75, 149.8, 258), board.LastStatus.Session);
        Assert.True(await board.SetKsFitReleaseAsync(true));
        Assert.True(await board.PollStatusAsync());
        Assert.True(board.LastStatus!.KsFitRelease);
        Assert.Null(board.LastStatus.Session);
        Assert.True(await board.SetKsFitReleaseAsync(false));
        Assert.True(await board.PollStatusAsync());
        Assert.False(board.LastStatus!.KsFitRelease);
    }

    [Fact]
    public async Task RetainsStatusDuringFailuresAndRecoversOnSuccess()
    {
        var body = StatusJson;
        using var http = new HttpClient(new FakeBoardHandler(_ => FakeBoardHandler.Ok(body)));
        var board = new BoardClient(http, new Uri("http://192.168.0.64"));

        Assert.True(await board.PollStatusAsync());
        var previous = board.LastStatus;
        body = "invalid JSON";
        for (var i = 0; i < 4; i++)
        {
            Assert.False(await board.PollStatusAsync());
            Assert.False(board.IsUnreachable);
            Assert.Same(previous, board.LastStatus);
        }

        Assert.False(await board.PollStatusAsync());
        Assert.True(board.IsUnreachable);
        Assert.Same(previous, board.LastStatus);

        body = """{"time":null,"belt_state":null,"watch":null,"unknown":true}""";
        Assert.True(await board.PollStatusAsync());
        Assert.False(board.IsUnreachable);
        Assert.Null(board.LastStatus!.Time);
        Assert.Null(board.LastStatus.BeltState);
        Assert.Null(board.LastStatus.Watch);

        body = """{"spm":67,"spm_measured":0}""";
        Assert.True(await board.PollStatusAsync());
        Assert.Equal(67, board.LastStatus!.Spm);
        Assert.Equal(0, board.LastStatus.SpmMeasured);
        Assert.Null(board.LastStatus.Steps);

        body = "invalid JSON";
        Assert.False(await board.PollStatusAsync());
        Assert.False(board.IsUnreachable);
    }

    [Fact]
    public async Task ForgetUsesPostAndAnEmptySavedTreadmillIsValid()
    {
        using var http = new HttpClient(new FakeBoardHandler(request =>
        {
            Assert.Equal("192.168.0.64", request.RequestUri!.Host);
            if (request.Method == HttpMethod.Get)
            {
                Assert.Equal("/treadmill", request.RequestUri.PathAndQuery);
                return FakeBoardHandler.Ok("""{"saved":null,"name":null}""");
            }

            Assert.Equal(HttpMethod.Post, request.Method);
            Assert.Equal("/treadmill/forget", request.RequestUri.PathAndQuery);
            return new HttpResponseMessage(HttpStatusCode.NoContent);
        }));
        var board = new BoardClient(http, new Uri("http://192.168.0.64"));

        Assert.Equal(new BoardTreadmill(null, null), await board.GetTreadmillAsync());
        Assert.True(await board.ForgetTreadmillAsync());
    }
}

internal sealed class FakeBoardHandler(
    Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> respond) : HttpMessageHandler
{
    public FakeBoardHandler(Func<HttpRequestMessage, HttpResponseMessage> respond)
        : this((request, _) => Task.FromResult(respond(request)))
    {
    }

    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        return respond(request, cancellationToken);
    }

    public static HttpResponseMessage Ok(string text) => new(HttpStatusCode.OK) { Content = new StringContent(text) };
}
