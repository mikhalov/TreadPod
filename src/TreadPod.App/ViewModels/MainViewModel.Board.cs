using System.Globalization;
using System.Windows.Input;
using Avalonia;
using Avalonia.Media;
using TreadPod.App.Platform;
using TreadPod.Core.Board;
using TreadPod.Core.Bridge;
using TreadPod.Core.Protocol;

namespace TreadPod.App.ViewModels;

public sealed partial class MainViewModel
{
    private const string Unknown = "—";

    private SourceSettings _sourceSettings = SourceSettings.Default;
    private string? _boardHostDraft = SourceSettings.Default.BoardHost;
    private bool _isSourceChangePending;
    private bool _invalidBoardHost;
    private bool _sourceSwitchFailed;
    private BoardStatus? _lastBoardStatus;
    private BoardTreadmill? _boardTreadmill;
    private IReadOnlyList<BoardWorkout> _boardWorkouts = [];
    private bool _boardUnreachable;
    private bool _isForgetConfirmOpen;
    private bool _forgetPending;
    private bool _forgetFailed;
    private bool _isEndWorkoutConfirmOpen;
    private bool _endWorkoutPending;
    private bool _endWorkoutFailed;
    private bool _ksFitReleasePending;
    private bool _ksFitReleaseFailed;

    public event Func<SourceSettings, Task>? SourceChangeRequested;
    public event Action? ForgetTreadmillRequested;
    public event Action? EndWorkoutRequested;
    public event Action<bool>? KsFitReleaseRequested;

    public ICommand SetPcBridgeCommand { get; }
    public ICommand SetBoardCommand { get; }
    public ICommand SaveBoardHostCommand { get; }
    public ICommand RequestForgetTreadmillCommand { get; }
    public ICommand CancelForgetTreadmillCommand { get; }
    public ICommand ConfirmForgetTreadmillCommand { get; }
    public ICommand RequestEndWorkoutCommand { get; }
    public ICommand CancelEndWorkoutCommand { get; }
    public ICommand ConfirmEndWorkoutCommand { get; }
    public ICommand ToggleKsFitReleaseCommand { get; }

    public SourceSettings Source => _sourceSettings;
    public bool IsBoard => Source.Mode == SourceMode.Board;
    public bool IsPcBridge => !IsBoard;
    public bool CanChangeSource => !_isSourceChangePending;
    public string SourceIndicator => IsBoard ? Format(Text.BoardSourceFormat, Source.BoardHost) : Text.PcBridgeSource;
    public string TrayTooltip => IsBoard
        ? $"{SourceIndicator} · {(_boardUnreachable ? Text.BoardUnreachable : $"{PipeLabel} · R2 {R2ShortStatus} · COROS {WatchShortStatus}")}"
        : Text.TrayTooltip;
    public string TrayExitLabel => IsBoard ? Text.ExitMenuLabel : Text.TrayExitLabel;
    public string ExitConfirmMessage => IsBoard ? Text.BoardExitConfirmMessage : Text.ExitConfirmMessage;
    public string HistoryEmptyText => IsBoard ? Text.BoardHistoryEmpty : Text.HistoryEmpty;
    public string LogEmptyText => IsBoard ? Text.BoardLogEmpty : Text.LogEmpty;

    public string? BoardHostDraft
    {
        get => _boardHostDraft;
        set
        {
            if (SetField(ref _boardHostDraft, value))
            {
                _invalidBoardHost = false;
                _sourceSwitchFailed = false;
                NotifySourceError();
            }
        }
    }

    public bool ShowSourceError => _invalidBoardHost || _sourceSwitchFailed;
    public string SourceErrorText => _invalidBoardHost ? Text.BoardInvalidHost : Text.SourceSwitchFailed;

    public string BoardBeltText => Format(Text.BoardBeltFormat, LiveBoardStatus?.BeltState switch
    {
        1 => Text.BoardBeltRunning,
        0 => Text.BoardBeltStopped,
        int state => state.ToString(CultureInfo.InvariantCulture),
        _ => Unknown
    });

    public string BoardWifiText => Format(Text.BoardWifiFormat, NumberWithUnit(LiveBoardStatus?.WifiRssi, "0", Text.SignalUnit));
    public string BoardTimeText => Format(Text.BoardTimeFormat,
        LiveBoardStatus?.Time is { } time ? time.ToString("d MMM yyyy · HH:mm:ss zzz", Culture) : Unknown);
    public string BoardWatchDisconnectsText => Format(Text.BoardWatchDisconnectsFormat,
        _lastBoardStatus?.WatchDisconnects?.ToString(Culture) ?? Unknown);
    public string BoardR2DropsText => Format(Text.BoardR2DropsFormat, _lastBoardStatus?.R2Drops?.ToString(Culture) ?? Unknown,
        _lastBoardStatus?.R2StatusTimeouts?.ToString(Culture) ?? Unknown);
    public string BoardSavedTreadmillText => Format(Text.BoardSavedTreadmillFormat, _boardTreadmill switch
    {
        null => Unknown,
        { Saved: null or "" } => Text.BoardNoSavedTreadmill,
        { Name: null or "" } => _boardTreadmill.Saved,
        _ => $"{_boardTreadmill.Name} ({_boardTreadmill.Saved})"
    });

    public bool IsForgetConfirmOpen
    {
        get => _isForgetConfirmOpen;
        private set => SetField(ref _isForgetConfirmOpen, value);
    }

    public bool CanForgetTreadmill => IsBoard && !_boardUnreachable && CanChangeSource && !_forgetPending &&
        !string.IsNullOrWhiteSpace(_boardTreadmill?.Saved);
    public string ForgetButtonText => _forgetPending ? Text.BoardForgetting : Text.BoardForgetTreadmill;
    public bool ShowForgetError => _forgetFailed;
    public bool IsKsFitReleaseEnabled => LiveBoardStatus?.KsFitRelease == true;
    public bool CanToggleKsFitRelease => IsBoard && CanChangeSource && !_ksFitReleasePending &&
        LiveBoardStatus?.KsFitRelease is not null;
    public IBrush KsFitReleaseBrush => IsKsFitReleaseEnabled ? ToggleOnBg : ToggleOffBg;
    public Thickness KsFitReleaseKnobMargin => IsKsFitReleaseEnabled ? new Thickness(16, 0, 0, 0) : new Thickness(0);
    public bool ShowKsFitReleaseError => _ksFitReleaseFailed;
    public bool ShowBoardSessionKind => IsBoard && LiveBoardStatus?.Session?.Kind is "walk" or "run";
    public bool ShowSuspendedBoardSession => ShowBoardSessionKind && LiveBoardStatus?.Session?.Suspended == true;
    public string BoardSessionKindText => Text.LocalizeBoardWorkoutKind(LiveBoardStatus?.Session?.Kind) +
        (ShowSuspendedBoardSession ? $" · {Text.BoardSessionLinkLost}" : "");
    // The auto-end countdown exists only while the board waits for the treadmill after a drop.
    public string BoardSessionText => Format(Text.BoardSessionFormat, BoardSessionKindText +
        (ShowSuspendedBoardSession && LiveBoardStatus?.Session?.ResumeLeftS is { } left
            ? $" · {Format(Text.BoardAutoEndFormat, $"{left / 60}:{left % 60:00}")}"
            : ""));

    public bool IsEndWorkoutConfirmOpen
    {
        get => _isEndWorkoutConfirmOpen;
        private set => SetField(ref _isEndWorkoutConfirmOpen, value);
    }

    public bool CanEndWorkout => ShowBoardSessionKind && CanChangeSource && !_endWorkoutPending;
    public string EndWorkoutButtonText => _endWorkoutPending ? Text.BoardEndingWorkout : Text.BoardEndWorkout;
    public bool ShowEndWorkoutError => _endWorkoutFailed;

    public void ApplySourceSettings(SourceSettings source)
    {
        var reset = source.Mode != Source.Mode || (IsBoard && source.BoardHost != Source.BoardHost);
        _sourceSettings = source;
        BoardHostDraft = source.BoardHost;
        OnPropertyChanged(nameof(Source));
        OnPropertyChanged(nameof(IsBoard));
        OnPropertyChanged(nameof(IsPcBridge));
        OnPropertyChanged(nameof(ShowRunningHero));
        OnPropertyChanged(nameof(ShowBoardDetails));
        OnPropertyChanged(nameof(ShowPcIdle));
        NotifySourceTextProperties();
        if (!reset)
        {
            return;
        }

        _lastBoardStatus = null;
        _boardTreadmill = null;
        _boardWorkouts = [];
        _boardUnreachable = false;
        _forgetPending = false;
        _forgetFailed = false;
        _endWorkoutPending = false;
        _endWorkoutFailed = false;
        IsEndWorkoutConfirmOpen = false;
        _ksFitReleasePending = false;
        _ksFitReleaseFailed = false;
        IsForgetConfirmOpen = false;
        _isLogCopied = false;
        OnPropertyChanged(nameof(CopyLogButtonText));
        OnPropertyChanged(nameof(ShowForgetError));
        NotifyTreadmillProperties();
        NotifyKsFitReleaseProperties();
        NotifyBoardSessionProperties();
        _lastSnapshot = null;
        _lastSessions = [];
        _speedHistory.Clear();
        RebuildSparkline();
        SetSessions([]);
        SetLogs([]);

        if (IsBoard)
        {
            RenderBoardStatus();
        }
        else
        {
            var previousPhase = _currentPhase;
            _currentPhase = BridgePhase.WaitingForWatch;
            _needsWatchRepairHint = true;
            _hintDismissed = false;
            ApplyDefaultIdleStrings();
            PaceText = Unknown;
            StepsText = "0";
            TimeDistanceText = "00:00 · 0.00";
            ShowLowSpeedPaceNote = false;
            NotifyPhaseChanged(previousPhase);
            NotifyToastProperties();
        }
    }

    private void SelectSource(SourceMode mode)
    {
        if (mode == SourceMode.Board && !IsBoard)
        {
            SaveBoardHostFor(mode);
        }
        else
        {
            RequestSourceChange(Source with { Mode = mode });
        }
    }

    private void SaveBoardHost() => SaveBoardHostFor(Source.Mode);

    private void SaveBoardHostFor(SourceMode mode)
    {
        var source = new SourceSettings(mode, BoardHostDraft?.Trim() ?? string.Empty);
        _invalidBoardHost = source.BoardAddress is null;
        _sourceSwitchFailed = false;
        NotifySourceError();
        if (!_invalidBoardHost)
        {
            RequestSourceChange(source);
        }
    }

    private async void RequestSourceChange(SourceSettings source)
    {
        if (!CanChangeSource || source == Source)
        {
            return;
        }

        _isSourceChangePending = true;
        NotifySourcePending();
        try
        {
            if (SourceChangeRequested is { } change)
            {
                await change(source);
            }
            else
            {
                ApplySourceSettings(source);
            }
            if (Source == source)
            {
                _settingsStore?.SaveSource(source);
            }
        }
        catch
        {
            _sourceSwitchFailed = true;
            NotifySourceError();
        }
        finally
        {
            _isSourceChangePending = false;
            NotifySourcePending();
        }
    }

    private void NotifySourcePending()
    {
        OnPropertyChanged(nameof(CanChangeSource));
        OnPropertyChanged(nameof(CanForgetTreadmill));
        OnPropertyChanged(nameof(CanToggleKsFitRelease));
        OnPropertyChanged(nameof(CanEndWorkout));
    }

    private void NotifySourceError()
    {
        OnPropertyChanged(nameof(ShowSourceError));
        OnPropertyChanged(nameof(SourceErrorText));
    }

    // Live readings are blanked while the board is unreachable, so a stale speed never looks current.
    private BoardStatus? LiveBoardStatus => _boardUnreachable ? null : _lastBoardStatus;

    public void ApplyBoardStatus(BoardStatus? status, bool unreachable)
    {
        if (_lastBoardStatus == status && _boardUnreachable == unreachable)
        {
            return;
        }

        _lastBoardStatus = status;
        _boardUnreachable = unreachable;
        RenderBoardStatus();
    }

    private void RenderBoardStatus()
    {
        var previousPhase = _currentPhase;
        var live = LiveBoardStatus;
        var state = live?.R2State;
        _currentPhase = _boardUnreachable ? BridgePhase.Error : state switch
        {
            "scanning/connecting" or "not found" => BridgePhase.ScanningR2,
            "connected, belt idle" => BridgePhase.ConnectedIdle,
            "streaming" => BridgePhase.Running,
            "released for KS Fit" => BridgePhase.ReleasedForKsFit,
            _ => BridgePhase.WaitingForWatch
        };

        R2ShortStatus = state switch
        {
            "idle" => Text.R2Idle,
            "scanning/connecting" => Text.R2Scanning,
            "not found" => Text.BoardR2NotFound,
            "connected, belt idle" => Text.R2Connected,
            "streaming" => Text.BoardR2Streaming,
            "released for KS Fit" => Text.R2Released,
            _ => state ?? Unknown
        };
        var watch = live?.Watch;
        var subscribed = watch?.Subscribed ?? (watch?.SubscribedHandles is { } count ? count > 0 : (bool?)null);
        WatchShortStatus = subscribed switch
        {
            true => Text.BoardWatchSubscribed,
            false => Text.BoardWatchNotSubscribed,
            _ => Unknown
        };
        PipeLabel = _boardUnreachable ? Text.BoardOffline : _lastBoardStatus is null ? Text.BoardConnecting : Text.BoardOnline;
        SpeedText = NumberWithUnit(_boardUnreachable ? 0 : _lastBoardStatus?.Kmh, "0.0", Text.SpeedUnit);
        CadenceText = NumberWithUnit(_boardUnreachable ? 0 : _lastBoardStatus?.SpmMeasured ?? _lastBoardStatus?.Spm, "0", Text.CadenceUnit);
        var session = live?.Session;
        // The status steps are the treadmill's own counter and are never reset, so show them only inside a workout.
        StepsText = session?.Steps is { } steps ? FormatThousands(steps) : Unknown;

        var running = _currentPhase == BridgePhase.Running;
        var kmh = live?.Kmh ?? 0;
        PaceText = running ? HeroReadout(kmh) : Unknown;
        ShowLowSpeedPaceNote = running && kmh < 2.5;
        TimeDistanceText = session is { RunningS: { } seconds, DistanceM: { } meters }
            ? FormatTimeDistance((int)seconds, meters / 1000)
            : Unknown;
        if (running)
        {
            _speedHistory.Add(kmh);
            if (_speedHistory.Count > MaxSparkPoints)
            {
                _speedHistory.RemoveAt(0);
            }
        }
        else if (!_boardUnreachable)
        {
            _speedHistory.Clear();
        }
        RebuildSparkline();

        OnPropertyChanged(nameof(BoardBeltText));
        OnPropertyChanged(nameof(BoardWifiText));
        OnPropertyChanged(nameof(BoardTimeText));
        OnPropertyChanged(nameof(BoardWatchDisconnectsText));
        OnPropertyChanged(nameof(BoardR2DropsText));
        OnPropertyChanged(nameof(TrayTooltip));
        OnPropertyChanged(nameof(CanForgetTreadmill));
        if (!ShowBoardSessionKind)
        {
            // Nothing left to end: a 409 because the board closed it first is not an error worth keeping.
            IsEndWorkoutConfirmOpen = false;
            _endWorkoutFailed = false;
        }
        NotifyBoardSessionProperties();
        NotifyKsFitReleaseProperties();
        NotifyPhaseChanged(previousPhase);
        NotifyToastProperties();
    }

    public void ApplyBoardTreadmill(BoardTreadmill treadmill)
    {
        _boardTreadmill = treadmill;
        NotifyTreadmillProperties();
    }

    private void ConfirmForgetTreadmill()
    {
        if (!IsForgetConfirmOpen || !CanForgetTreadmill || ForgetTreadmillRequested is not { } forget)
        {
            return;
        }

        _forgetPending = true;
        IsForgetConfirmOpen = false;
        NotifyTreadmillProperties();
        forget();
    }

    public void CompleteForgetTreadmill(bool forgotten)
    {
        _forgetPending = false;
        _forgetFailed = !forgotten;
        if (forgotten)
        {
            _boardTreadmill = new BoardTreadmill(null, null);
        }
        NotifyTreadmillProperties();
        OnPropertyChanged(nameof(ShowForgetError));
    }

    private void ConfirmEndWorkout()
    {
        if (!IsEndWorkoutConfirmOpen || !CanEndWorkout || EndWorkoutRequested is not { } end)
        {
            return;
        }

        _endWorkoutPending = true;
        IsEndWorkoutConfirmOpen = false;
        NotifyBoardSessionProperties();
        end();
    }

    public void CompleteEndWorkout(bool ended)
    {
        _endWorkoutPending = false;
        _endWorkoutFailed = !ended;
        NotifyBoardSessionProperties();
    }

    private void NotifyBoardSessionProperties()
    {
        OnPropertyChanged(nameof(ShowBoardSessionKind));
        OnPropertyChanged(nameof(ShowSuspendedBoardSession));
        OnPropertyChanged(nameof(BoardSessionKindText));
        OnPropertyChanged(nameof(BoardSessionText));
        OnPropertyChanged(nameof(CanEndWorkout));
        OnPropertyChanged(nameof(EndWorkoutButtonText));
        OnPropertyChanged(nameof(ShowEndWorkoutError));
    }

    private void NotifyTreadmillProperties()
    {
        OnPropertyChanged(nameof(BoardSavedTreadmillText));
        OnPropertyChanged(nameof(CanForgetTreadmill));
        OnPropertyChanged(nameof(ForgetButtonText));
    }

    private void ToggleKsFitRelease()
    {
        if (CanToggleKsFitRelease && KsFitReleaseRequested is { } request)
        {
            _ksFitReleasePending = true;
            _ksFitReleaseFailed = false;
            NotifyKsFitReleaseProperties();
            request(!IsKsFitReleaseEnabled);
        }
    }

    public void CompleteKsFitRelease(bool saved)
    {
        _ksFitReleasePending = false;
        _ksFitReleaseFailed = !saved;
        NotifyKsFitReleaseProperties();
    }

    private void NotifyKsFitReleaseProperties()
    {
        OnPropertyChanged(nameof(IsKsFitReleaseEnabled));
        OnPropertyChanged(nameof(CanToggleKsFitRelease));
        OnPropertyChanged(nameof(KsFitReleaseBrush));
        OnPropertyChanged(nameof(KsFitReleaseKnobMargin));
        OnPropertyChanged(nameof(ShowKsFitReleaseError));
    }

    public void SetBoardWorkouts(IReadOnlyList<BoardWorkout> workouts)
    {
        if (!_boardWorkouts.SequenceEqual(workouts))
        {
            _boardWorkouts = workouts;
            RenderBoardWorkouts();
        }
    }

    private void RenderBoardWorkouts()
    {
        Sessions.Clear();
        foreach (var workout in _boardWorkouts)
        {
            var title = workout.StartTime is { } start
                ? $"{(start.LocalDateTime.Date == DateTime.Today ? Text.TodayLabel : start.ToString("d MMM", Culture))} · {start:HH:mm}"
                : workout.StartUptimeMs is { } uptime
                    ? Format(Text.BoardWorkoutUptimeFormat, uptime / 1000.0)
                    : Unknown;
            var detail = Text.LocalizeBoardEndReason(workout.EndReason) ?? Unknown;
            if (workout.Resumes is > 0)
            {
                var gap = workout.GapS is { } gapS ? HistoryFormat.Duration(gapS, Text) : Unknown;
                detail += $" · {Format(Text.BoardWorkoutDropsFormat, workout.Resumes, gap)}";
            }

            var extras = new List<string>();
            if (workout.Steps is > 0 and var steps)
            {
                extras.Add(Format(Text.BoardWorkoutStepsFormat, FormatThousands(steps)));
            }
            if (workout.AvgSpm is > 0 and var spm)
            {
                extras.Add(Format(Text.HistoryCadenceFormat, Math.Round(spm, MidpointRounding.AwayFromZero)));
            }
            if (workout.MaxKmh is > 0 and var max)
            {
                extras.Add(Format(Text.HistoryMaxSpeedFormat, HistoryFormat.Speed(max, Text, Culture)));
            }

            var pace = workout.AvgKmh is { } avg ? HistoryFormat.Pace(avg, Text) : null;
            Sessions.Add(new SessionItemViewModel(
                Text.LocalizeBoardWorkoutKind(workout.Kind),
                workout.Kind == "walk",
                title,
                workout.DistanceMIntegrated is { } meters ? HistoryFormat.Distance(meters, Text, Culture) : Unknown,
                workout.RunningS is { } seconds ? HistoryFormat.Duration(seconds, Text) : Unknown,
                pace ?? Unknown,
                pace is not null ? $"({HistoryFormat.Speed(workout.AvgKmh!.Value, Text, Culture)})" : null,
                string.Join(" · ", extras),
                detail));
        }

        OnPropertyChanged(nameof(HasSessions));
        OnPropertyChanged(nameof(HasNoSessions));
    }

    private void NotifySourceTextProperties()
    {
        OnPropertyChanged(nameof(SourceIndicator));
        OnPropertyChanged(nameof(TrayTooltip));
        OnPropertyChanged(nameof(TrayExitLabel));
        OnPropertyChanged(nameof(ExitConfirmMessage));
        OnPropertyChanged(nameof(HistoryEmptyText));
        OnPropertyChanged(nameof(LogEmptyText));
        NotifySourceError();
        NotifyTreadmillProperties();
    }

    private CultureInfo Culture => CultureInfo.GetCultureInfo(Text.DateCultureName);
    private string Format(string format, params object?[] args) => string.Format(Culture, format, args);
    private string NumberWithUnit(double? value, string format, string unit) =>
        value is { } number ? $"{number.ToString(format, Culture)} {unit}" : Unknown;
}
