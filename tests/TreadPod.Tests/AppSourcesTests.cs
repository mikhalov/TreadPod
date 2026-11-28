using Avalonia.Headless.XUnit;
using TreadPod.App.Platform;
using TreadPod.App.ViewModels;
using TreadPod.Core.Bridge;
using Xunit;

namespace TreadPod.Tests;

public sealed class AppSourcesTests
{
    [AvaloniaFact]
    public async Task BoardStartupAndModeSwitchKeepPcBridgeAndBoardPollingExclusive()
    {
        var rsc = new FakeRsc();
        var r2 = new FakeR2();
        var engineCreations = 0;
        var statusRequests = 0;
        var vm = new MainViewModel();
        using var http = new HttpClient(new FakeBoardHandler(request =>
        {
            if (request.RequestUri!.AbsolutePath == "/status")
            {
                if (++statusRequests > 1)
                {
                    Assert.True(rsc.Disposed);
                    Assert.True(r2.Disposed);
                }
                return FakeBoardHandler.Ok(BoardClientTests.StatusJson);
            }
            return FakeBoardHandler.Ok("""{"saved":null}""");
        }));
        var sessions = new EmptySessions();
        await using var sources = new AppSources(vm, () =>
        {
            engineCreations++;
            return new BridgeEngine(rsc, r2, sessions);
        }, sessions, http);
        var board = SourceSettings.Default with { Mode = SourceMode.Board };

        await sources.SwitchAsync(board);
        Assert.True(vm.IsBoard);
        Assert.Equal(1, statusRequests);
        Assert.Equal(0, engineCreations);
        Assert.Equal(0, rsc.StartCalls);
        Assert.Equal(0, r2.ScanCalls);
        sources.RequestResume();
        Assert.Equal(0, rsc.StartCalls);

        await sources.SwitchAsync(SourceSettings.Default);
        await r2.FirstPoll.Task.WaitAsync(TimeSpan.FromSeconds(5));
        Assert.False(vm.IsBoard);
        Assert.Equal(1, engineCreations);
        Assert.Equal(1, rsc.StartCalls);
        Assert.Equal(1, r2.ScanCalls);
        Assert.Equal(1, statusRequests);

        await sources.SwitchAsync(board);
        Assert.True(vm.IsBoard);
        Assert.True(rsc.Disposed);
        Assert.True(r2.Disposed);
        Assert.Equal(2, statusRequests);
        Assert.Equal(1, engineCreations);
        Assert.Equal(1, rsc.StartCalls);
        Assert.Equal(1, r2.ScanCalls);
    }

    [AvaloniaFact]
    public async Task StopsPendingBoardRequestBeforeStartingPcBridge()
    {
        var requests = new List<string>();
        var started = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var requestFinished = false;
        var vm = new MainViewModel();
        using var http = new HttpClient(new FakeBoardHandler(async (request, token) =>
        {
            requests.Add(request.RequestUri!.PathAndQuery);
            started.TrySetResult();
            try
            {
                await Task.Delay(Timeout.InfiniteTimeSpan, token);
                return FakeBoardHandler.Ok(BoardClientTests.StatusJson);
            }
            finally
            {
                requestFinished = true;
            }
        }));

        var sessions = new EmptySessions();
        var rsc = new FakeRsc();
        await using var sources = new AppSources(vm, () =>
        {
            Assert.True(requestFinished);
            return new BridgeEngine(rsc, new FakeR2(), sessions);
        }, sessions, http);

        await sources.SwitchAsync(SourceSettings.Default with { Mode = SourceMode.Board });
        await started.Task.WaitAsync(TimeSpan.FromSeconds(5));
        vm.SelectedTab = "log";
        sources.SetWindowVisible(true);
        await Task.Yield();
        Assert.Equal(new[] { "/status" }, requests);

        await sources.SwitchAsync(SourceSettings.Default);
        Assert.Equal(1, rsc.StartCalls);
        Assert.Equal(new[] { "/status" }, requests);
    }

    private sealed class FakeRsc : IRscPeripheralServer
    {
        public bool HasSubscribedClients => true;
        public int StartCalls { get; private set; }
        public bool Disposed { get; private set; }
        public event Action<string>? DiagnosticMessage { add { } remove { } }

        public Task<RscStartResult> StartAsync(CancellationToken cancellationToken)
        {
            StartCalls++;
            return Task.FromResult(new RscStartResult(RscStartStatus.Started));
        }

        public Task<RscStartResult> RestartAdvertisingAsync(CancellationToken cancellationToken) =>
            throw new InvalidOperationException("Unexpected Bluetooth restart");

        public Task NotifyMeasurementAsync(ReadOnlyMemory<byte> payload, CancellationToken cancellationToken) =>
            Task.CompletedTask;

        public ValueTask DisposeAsync()
        {
            Disposed = true;
            return ValueTask.CompletedTask;
        }
    }

    private sealed class FakeR2 : IR2ClientFactory, IR2Client
    {
        public int ScanCalls { get; private set; }
        public bool Disposed { get; private set; }
        public TaskCompletionSource FirstPoll { get; } = new(TaskCreationOptions.RunContinuationsAsynchronously);
        public string DeviceName => "R2";
        public bool IsConnected => !Disposed;
        public event Action<ReadOnlyMemory<byte>>? PacketReceived { add { } remove { } }
        public event Action? Disconnected { add { } remove { } }

        public Task<IR2Client?> ScanAndConnectAsync(CancellationToken cancellationToken)
        {
            ScanCalls++;
            return Task.FromResult<IR2Client?>(this);
        }

        public Task SendAskStatsAsync(CancellationToken cancellationToken)
        {
            FirstPoll.TrySetResult();
            return Task.CompletedTask;
        }

        public ValueTask DisposeAsync()
        {
            Disposed = true;
            return ValueTask.CompletedTask;
        }
    }

}

internal sealed class EmptySessions : ISessionStore
{
    public Task<IReadOnlyList<RunSessionRecord>> LoadAsync(CancellationToken cancellationToken) =>
        Task.FromResult<IReadOnlyList<RunSessionRecord>>([]);

    public Task AppendAsync(RunSessionRecord session, CancellationToken cancellationToken) => Task.CompletedTask;
}
