using System.ComponentModel;
using Avalonia.Threading;
using TreadPod.App.ViewModels;
using TreadPod.Core.Board;
using TreadPod.Core.Bridge;

namespace TreadPod.App.Platform;

// Source changes and board polling are coordinated on the UI thread.
public sealed class AppSources : IAsyncDisposable
{
    private const int WorkoutRefreshMs = 60_000;

    private readonly MainViewModel _viewModel;
    private readonly Func<BridgeEngine> _createBridge;
    private readonly ISessionStore _sessions;
    private readonly HttpClient _http;
    private readonly Action<string>? _writeLog;
    private readonly SemaphoreSlim _switchGate = new(1, 1);
    private readonly SemaphoreSlim _boardWake = new(0, 1);

    private SourceSettings? _runningSource;
    private CancellationTokenSource? _loopCancellation;
    private Task? _loop;
    private BridgeEngine? _bridge;
    private int _resumeRequested;
    private bool _stopping;
    private bool _windowVisible;
    private string? _boardFeed;
    private long _nextWorkoutsAt;
    private long _nextLogAt;
    private bool _forgetRequested;
    private bool _endWorkoutRequested;
    private bool? _ksFitReleaseRequested;

    public AppSources(
        MainViewModel viewModel,
        Func<BridgeEngine> createBridge,
        ISessionStore sessions,
        HttpClient http,
        Action<string>? writeLog = null)
    {
        _viewModel = viewModel;
        _createBridge = createBridge;
        _sessions = sessions;
        _http = http;
        _writeLog = writeLog;
        _viewModel.PropertyChanged += OnViewChanged;
        _viewModel.ForgetTreadmillRequested += RequestForget;
        _viewModel.EndWorkoutRequested += RequestEndWorkout;
        _viewModel.KsFitReleaseRequested += RequestKsFitRelease;
    }

    public async Task SwitchAsync(SourceSettings source)
    {
        await _switchGate.WaitAsync();
        try
        {
            if (_stopping || source == _runningSource)
            {
                return;
            }

            var address = source.Mode == SourceMode.Board
                ? source.BoardAddress ?? throw new ArgumentException("Invalid board host.", nameof(source))
                : null;
            if (source.Mode == SourceMode.PcBridge && _runningSource?.Mode == SourceMode.PcBridge)
            {
                _runningSource = source;
                _viewModel.ApplySourceSettings(source);
                return;
            }

            await StopAsync();
            if (_stopping)
            {
                return;
            }

            _runningSource = source;
            _viewModel.ApplySourceSettings(source);
            _loopCancellation = new CancellationTokenSource();
            var token = _loopCancellation.Token;
            if (address is not null)
            {
                _nextWorkoutsAt = Environment.TickCount64 + WorkoutRefreshMs;
                UpdateBoardFeed();
                var board = new BoardClient(_http, address);
                _loop = RunSourceLoopAsync(() => RunBoardLoopAsync(board, token), token);
            }
            else
            {
                var bridge = _bridge = _createBridge();
                bridge.SnapshotChanged += snapshot => PostPcUpdate(() => _viewModel.ApplySnapshot(snapshot), token);
                bridge.LogAdded += line =>
                {
                    _writeLog?.Invoke(line);
                    PostPcUpdate(() => _viewModel.AddLog(line), token);
                };
                bridge.SessionsChanged += () => _ = LoadPcSessionsAsync(token);
                _ = LoadPcSessionsAsync(token);
                _loop = RunSourceLoopAsync(() => RunBridgeLoopAsync(bridge, token), token);
            }
        }
        finally
        {
            _switchGate.Release();
        }
    }

    public void RequestResume()
    {
        if (_bridge is not null)
        {
            Interlocked.Exchange(ref _resumeRequested, 1);
        }
    }

    public void SetWindowVisible(bool visible)
    {
        _windowVisible = visible;
        UpdateBoardFeed();
    }

    private void OnViewChanged(object? sender, PropertyChangedEventArgs args)
    {
        if (args.PropertyName is nameof(MainViewModel.SelectedTab) or nameof(MainViewModel.IsMenuOpen))
        {
            UpdateBoardFeed();
        }
    }

    private void UpdateBoardFeed()
    {
        var next = _runningSource?.Mode == SourceMode.Board && _windowVisible && !_viewModel.IsMenuOpen &&
            _viewModel.SelectedTab is "history" or "log"
            ? _viewModel.SelectedTab
            : null;
        if (_boardFeed != next)
        {
            _boardFeed = next;
            if (next == "history")
            {
                _nextWorkoutsAt = 0;
            }
            else if (next == "log")
            {
                _nextLogAt = 0;
            }
            WakeBoard();
        }
    }

    private void RequestForget()
    {
        if (_runningSource?.Mode == SourceMode.Board)
        {
            _forgetRequested = true;
            WakeBoard();
        }
    }

    private void RequestEndWorkout()
    {
        if (_runningSource?.Mode == SourceMode.Board)
        {
            _endWorkoutRequested = true;
            WakeBoard();
        }
    }

    private void RequestKsFitRelease(bool enabled)
    {
        if (_runningSource?.Mode == SourceMode.Board)
        {
            _ksFitReleaseRequested = enabled;
            WakeBoard();
        }
    }

    private void WakeBoard()
    {
        if (_boardWake.CurrentCount == 0)
        {
            _boardWake.Release();
        }
    }

    private async Task RunBoardLoopAsync(BoardClient board, CancellationToken token)
    {
        // Polls and commands share one loop so HTTP requests never overlap.
        long nextStatusAt = 0;
        long nextTreadmillAt = 0;
        while (!token.IsCancellationRequested)
        {
            bool? releaseSaved = null;
            if (_ksFitReleaseRequested is { } enabled)
            {
                _ksFitReleaseRequested = null;
                releaseSaved = await board.SetKsFitReleaseAsync(enabled, token);
                token.ThrowIfCancellationRequested();
                nextStatusAt = 0;
            }

            if (Environment.TickCount64 >= nextStatusAt)
            {
                var previous = board.LastStatus;
                var ok = await board.PollStatusAsync(token);
                token.ThrowIfCancellationRequested();
                // Schedule after the response arrives so slow polls never trigger catch-up bursts.
                var backoffMs = ok || board.ConsecutiveStatusFailures < 2
                    ? 1_000
                    : Math.Min(5_000, 1_000 * (1 << Math.Min(board.ConsecutiveStatusFailures - 1, 3)));
                nextStatusAt = Environment.TickCount64 + backoffMs;
                if (!ok && board.LastError is { } error)
                {
                    _writeLog?.Invoke($"Board poll failed: {error}");
                }
                _viewModel.ApplyBoardStatus(board.LastStatus, board.IsUnreachable);
                if (releaseSaved is { } saved)
                {
                    _viewModel.CompleteKsFitRelease(saved);
                }
                if (ok && (board.LastStatus?.R2Connects != previous?.R2Connects ||
                    board.LastStatus?.UptimeMs < previous?.UptimeMs))
                {
                    nextTreadmillAt = 0;
                }
            }

            if (_forgetRequested)
            {
                _forgetRequested = false;
                var forgotten = await board.ForgetTreadmillAsync(token);
                token.ThrowIfCancellationRequested();
                _viewModel.CompleteForgetTreadmill(forgotten);
                if (forgotten)
                {
                    nextTreadmillAt = 0;
                }
            }

            if (_endWorkoutRequested)
            {
                _endWorkoutRequested = false;
                var ended = await board.EndWorkoutAsync(token);
                token.ThrowIfCancellationRequested();
                _viewModel.CompleteEndWorkout(ended);
                if (ended)
                {
                    _nextWorkoutsAt = 0;
                    WakeBoard();
                }
            }

            // Defer nonessential GET requests while status probes are failing.
            var healthy = board.ConsecutiveStatusFailures == 0;
            if (healthy && Environment.TickCount64 >= _nextWorkoutsAt)
            {
                var workouts = await board.GetWorkoutsAsync(token);
                token.ThrowIfCancellationRequested();
                _nextWorkoutsAt = Environment.TickCount64 + WorkoutRefreshMs;
                if (workouts is not null)
                {
                    _viewModel.SetBoardWorkouts(workouts);
                }
                else if (board.LastError is { } error)
                {
                    _writeLog?.Invoke($"Board workouts failed: {error}");
                }
            }

            if (healthy && _boardFeed == "log" && Environment.TickCount64 >= _nextLogAt)
            {
                var log = await board.GetLogAsync(token);
                token.ThrowIfCancellationRequested();
                _nextLogAt = Environment.TickCount64 + 5_000;
                if (log is not null && !_viewModel.LogEntries.SequenceEqual(log))
                {
                    _viewModel.SetLogs(log);
                }
                else if (log is null && board.LastError is { } error)
                {
                    _writeLog?.Invoke($"Board log failed: {error}");
                }
            }

            if (healthy && Environment.TickCount64 >= nextTreadmillAt)
            {
                var treadmill = await board.GetTreadmillAsync(token);
                token.ThrowIfCancellationRequested();
                nextTreadmillAt = Environment.TickCount64 + 60_000;
                if (treadmill is not null)
                {
                    _viewModel.ApplyBoardTreadmill(treadmill);
                }
                else if (board.LastError is { } error)
                {
                    _writeLog?.Invoke($"Board treadmill failed: {error}");
                }
            }

            var nextPollAt = nextStatusAt;
            if (healthy)
            {
                nextPollAt = Math.Min(Math.Min(nextPollAt, nextTreadmillAt), _nextWorkoutsAt);
                if (_boardFeed == "log")
                {
                    nextPollAt = Math.Min(nextPollAt, _nextLogAt);
                }
            }
            var delay = TimeSpan.FromMilliseconds(Math.Max(0, nextPollAt - Environment.TickCount64));
            await _boardWake.WaitAsync(delay, token);
        }
    }

    private async Task RunSourceLoopAsync(Func<Task> run, CancellationToken token)
    {
        try
        {
            await run();
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested)
        {
        }
        catch (Exception ex)
        {
            _writeLog?.Invoke($"Loop error: {ex.Message}");
            if (!token.IsCancellationRequested && _runningSource?.Mode == SourceMode.PcBridge)
            {
                _viewModel.AddLog($"Loop error: {ex.Message}");
            }
        }
    }

    private async Task RunBridgeLoopAsync(BridgeEngine bridge, CancellationToken token)
    {
        await bridge.StartAsync(token).ConfigureAwait(false);
        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(1));
        while (await timer.WaitForNextTickAsync(token).ConfigureAwait(false))
        {
            if (Interlocked.Exchange(ref _resumeRequested, 0) != 0)
            {
                await bridge.NotifySystemResumeAsync(token).ConfigureAwait(false);
            }
            await bridge.TickAsync(token).ConfigureAwait(false);
        }
    }

    private async Task LoadPcSessionsAsync(CancellationToken token)
    {
        try
        {
            var records = await _sessions.LoadAsync(token).ConfigureAwait(false);
            PostPcUpdate(() => _viewModel.SetSessions(records), token);
        }
        catch
        {
            // Ignore transient read issues and reads canceled on source changes.
        }
    }

    private static void PostPcUpdate(Action update, CancellationToken token) =>
        Dispatcher.UIThread.Post(() =>
        {
            if (!token.IsCancellationRequested)
            {
                update();
            }
        });

    private async Task StopAsync()
    {
        var cancellation = _loopCancellation;
        _loopCancellation = null;
        _runningSource = null;
        cancellation?.Cancel();
        if (_loop is not null)
        {
            await _loop;
            _loop = null;
        }

        cancellation?.Dispose();
        if (_bridge is not null)
        {
            await _bridge.DisposeAsync();
            _bridge = null;
        }

        Interlocked.Exchange(ref _resumeRequested, 0);
        _boardFeed = null;
        _forgetRequested = false;
        _endWorkoutRequested = false;
        _ksFitReleaseRequested = null;
    }

    public async ValueTask DisposeAsync()
    {
        if (_stopping)
        {
            return;
        }

        _stopping = true;
        await _switchGate.WaitAsync();
        try
        {
            _viewModel.PropertyChanged -= OnViewChanged;
            _viewModel.ForgetTreadmillRequested -= RequestForget;
            _viewModel.EndWorkoutRequested -= RequestEndWorkout;
            _viewModel.KsFitReleaseRequested -= RequestKsFitRelease;
            await StopAsync();
            _boardWake.Dispose();
        }
        finally
        {
            _switchGate.Release();
        }
    }
}
