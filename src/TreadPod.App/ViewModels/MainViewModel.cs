using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Windows.Input;
using Avalonia;
using Avalonia.Media;
using TreadPod.App.Localization;
using TreadPod.App.Platform;
using TreadPod.Core.Bridge;
using TreadPod.Core.Protocol;

namespace TreadPod.App.ViewModels;

public sealed class RelayCommand : ICommand
{
    private readonly Action _execute;
    private readonly Func<bool>? _canExecute;

    public RelayCommand(Action execute, Func<bool>? canExecute = null)
    {
        _execute = execute;
        _canExecute = canExecute;
    }

    public event EventHandler? CanExecuteChanged;

    public bool CanExecute(object? parameter) => _canExecute?.Invoke() ?? true;

    public void Execute(object? parameter) => _execute();

    public void RaiseCanExecuteChanged() => CanExecuteChanged?.Invoke(this, EventArgs.Empty);
}

public sealed record SessionItemViewModel(
    string Kind,
    bool IsWalk,
    string Title,
    string DistanceText,
    string DurationText,
    string PaceText,
    string? SpeedText,
    string? DetailsText,
    string? EndReason = null)
{
    public bool HasSpeed => SpeedText is not null;
    public bool HasDetails => !string.IsNullOrEmpty(DetailsText);
    public bool HasEndReason => !string.IsNullOrEmpty(EndReason);
}

public sealed partial class MainViewModel : INotifyPropertyChanged
{
    private const double SparkWidth = 280.0;
    private const double SparkHeight = 40.0;
    // About an hour of 1 s samples; the chart averages them down to SparkBuckets points.
    private const int MaxSparkPoints = 3600;
    private const int SparkBuckets = 120;

    private static readonly IBrush DotEmerald = new SolidColorBrush(Color.Parse("#10B981"));
    private static readonly IBrush DotAmber = new SolidColorBrush(Color.Parse("#F59E0B"));
    private static readonly IBrush DotSky = new SolidColorBrush(Color.Parse("#38BDF8"));
    private static readonly IBrush DotRose = new SolidColorBrush(Color.Parse("#F43F5E"));
    private static readonly IBrush DotSlate = new SolidColorBrush(Color.Parse("#94A3B8"));

    private static readonly IBrush ToastInfoBg = new SolidColorBrush(Color.Parse("#1E0EA5E9"));
    private static readonly IBrush ToastInfoBorder = new SolidColorBrush(Color.Parse("#4D38BDF8"));
    private static readonly IBrush ToastInfoText = new SolidColorBrush(Color.Parse("#7DD3FC"));

    private static readonly IBrush ToastErrBg = new SolidColorBrush(Color.Parse("#24F43F5E"));
    private static readonly IBrush ToastErrBorder = new SolidColorBrush(Color.Parse("#59F43F5E"));
    private static readonly IBrush ToastErrText = new SolidColorBrush(Color.Parse("#FDA4AF"));

    private static readonly IBrush ToggleOnBg = new SolidColorBrush(Color.Parse("#10B981"));
    private static readonly IBrush ToggleOffBg = new SolidColorBrush(Color.Parse("#475569"));

    private readonly IAutostartService? _autostart;
    private readonly IAppSettingsStore? _settingsStore;
    private readonly List<double> _speedHistory = [];

    private AppLanguage _language;
    private BridgeSnapshot? _lastSnapshot;
    private IReadOnlyList<RunSessionRecord> _lastSessions = [];

    private BridgePhase _currentPhase = BridgePhase.WaitingForWatch;
    private string _selectedTab = "status";
    private bool _isPinned;
    private bool _isMenuOpen;
    private bool _isExitConfirmOpen;
    private bool _isAutostartEnabled;
    private bool _isLogCopied;
    private bool _hintDismissed;
    private bool _needsWatchRepairHint = true;
    private string? _errorMessage;

    private string _r2ShortStatus = string.Empty;
    private string _watchShortStatus = string.Empty;
    private string _pipeLabel = string.Empty;
    private string _paceText = "—";
    private string _speedText = string.Empty;
    private string _cadenceText = string.Empty;
    private string _stepsText = "0";
    private string _timeDistanceText = "00:00 · 0.00";
    private string _idleTitle = string.Empty;
    private string _idleDescription = string.Empty;
    private bool _showLowSpeedPaceNote;
    private IList<Point> _sparklinePoints = [];
    private IList<Point> _sparklineFillPoints = [];

    public MainViewModel(
        IAutostartService? autostart = null,
        IAppSettingsStore? settingsStore = null,
        AppLanguage? initialLanguage = null)
    {
        _autostart = autostart;
        _settingsStore = settingsStore;
        _language = initialLanguage ?? settingsStore?.LoadLanguage() ?? AppLanguage.En;
        _isAutostartEnabled = autostart?.IsEnabled() ?? false;

        ApplyDefaultIdleStrings();

        SelectStatusTabCommand = new RelayCommand(() => SelectedTab = "status");
        SelectHistoryTabCommand = new RelayCommand(() => SelectedTab = "history");
        SelectLogTabCommand = new RelayCommand(() => SelectedTab = "log");
        TogglePinCommand = new RelayCommand(() => IsPinned = !IsPinned);
        ToggleMenuCommand = new RelayCommand(() =>
        {
            IsMenuOpen = !IsMenuOpen;
            if (!IsMenuOpen)
            {
                IsExitConfirmOpen = false;
            }
        });
        CloseMenuCommand = new RelayCommand(() =>
        {
            IsMenuOpen = false;
            IsExitConfirmOpen = false;
        });
        ToggleAutostartCommand = new RelayCommand(ToggleAutostart);
        SetEnglishCommand = new RelayCommand(() => SetLanguage(AppLanguage.En));
        SetUkrainianCommand = new RelayCommand(() => SetLanguage(AppLanguage.Uk));
        CopyLogCommand = new RelayCommand(CopyLog);
        OpenLogsFolderCommand = new RelayCommand(() => OpenLogsFolderRequested?.Invoke());
        DismissToastCommand = new RelayCommand(() =>
        {
            _hintDismissed = true;
            NotifyToastProperties();
        });
        RequestExitCommand = new RelayCommand(() => IsExitConfirmOpen = true);
        CancelExitCommand = new RelayCommand(() => IsExitConfirmOpen = false);
        ConfirmExitCommand = new RelayCommand(() => ExitRequested?.Invoke());
        HideWindowCommand = new RelayCommand(() =>
        {
            IsMenuOpen = false;
            IsExitConfirmOpen = false;
            HideRequested?.Invoke();
        });

        SetPcBridgeCommand = new RelayCommand(() => SelectSource(SourceMode.PcBridge));
        SetBoardCommand = new RelayCommand(() => SelectSource(SourceMode.Board));
        SaveBoardHostCommand = new RelayCommand(SaveBoardHost);
        RequestForgetTreadmillCommand = new RelayCommand(() =>
        {
            if (CanForgetTreadmill)
            {
                _forgetFailed = false;
                IsForgetConfirmOpen = true;
                OnPropertyChanged(nameof(ShowForgetError));
            }
        });
        CancelForgetTreadmillCommand = new RelayCommand(() => IsForgetConfirmOpen = false);
        ConfirmForgetTreadmillCommand = new RelayCommand(ConfirmForgetTreadmill);
        RequestEndWorkoutCommand = new RelayCommand(() =>
        {
            if (CanEndWorkout)
            {
                _endWorkoutFailed = false;
                IsEndWorkoutConfirmOpen = true;
                OnPropertyChanged(nameof(ShowEndWorkoutError));
            }
        });
        CancelEndWorkoutCommand = new RelayCommand(() => IsEndWorkoutConfirmOpen = false);
        ConfirmEndWorkoutCommand = new RelayCommand(ConfirmEndWorkout);
        ToggleKsFitReleaseCommand = new RelayCommand(ToggleKsFitRelease);
        ApplySourceSettings(settingsStore?.LoadSource() ?? SourceSettings.Default);
    }

    public event PropertyChangedEventHandler? PropertyChanged;
    public event Action? HideRequested;
    public event Action? ExitRequested;
    public event Action<BridgePhase>? StatusVisualChanged;
    public event Action<AppLanguage>? LanguageChanged;
    public event Action<string>? CopyLogsRequested;
    public event Action? OpenLogsFolderRequested;

    public ICommand SelectStatusTabCommand { get; }
    public ICommand SelectHistoryTabCommand { get; }
    public ICommand SelectLogTabCommand { get; }
    public ICommand TogglePinCommand { get; }
    public ICommand ToggleMenuCommand { get; }
    public ICommand CloseMenuCommand { get; }
    public ICommand ToggleAutostartCommand { get; }
    public ICommand SetEnglishCommand { get; }
    public ICommand SetUkrainianCommand { get; }
    public ICommand CopyLogCommand { get; }
    public ICommand OpenLogsFolderCommand { get; }
    public ICommand DismissToastCommand { get; }
    public ICommand RequestExitCommand { get; }
    public ICommand CancelExitCommand { get; }
    public ICommand ConfirmExitCommand { get; }
    public ICommand HideWindowCommand { get; }

    public AppLanguage Language => _language;
    public UiStrings Text => UiStrings.For(_language);
    public bool IsEnglish => _language == AppLanguage.En;
    public bool IsUkrainian => _language == AppLanguage.Uk;
    public string CopyLogButtonText => _isLogCopied ? Text.CopiedLogLabel : Text.CopyLogLabel;

    public ObservableCollection<SessionItemViewModel> Sessions { get; } = [];
    public ObservableCollection<string> LogEntries { get; } = [];

    public string SelectedTab
    {
        get => _selectedTab;
        set
        {
            if (SetField(ref _selectedTab, value))
            {
                _isLogCopied = false;
                OnPropertyChanged(nameof(CopyLogButtonText));
                OnPropertyChanged(nameof(IsStatusTab));
                OnPropertyChanged(nameof(ShowStatusToast));
                OnPropertyChanged(nameof(IsHistoryTab));
                OnPropertyChanged(nameof(IsLogTab));
            }
        }
    }

    public bool IsStatusTab => _selectedTab == "status";
    public bool IsHistoryTab => _selectedTab == "history";
    public bool IsLogTab => _selectedTab == "log";

    public bool IsPinned
    {
        get => _isPinned;
        set => SetField(ref _isPinned, value);
    }

    public bool IsMenuOpen
    {
        get => _isMenuOpen;
        set => SetField(ref _isMenuOpen, value);
    }

    public bool IsExitConfirmOpen
    {
        get => _isExitConfirmOpen;
        set => SetField(ref _isExitConfirmOpen, value);
    }

    public bool IsAutostartEnabled
    {
        get => _isAutostartEnabled;
        set
        {
            if (SetField(ref _isAutostartEnabled, value))
            {
                OnPropertyChanged(nameof(AutostartBrush));
                OnPropertyChanged(nameof(AutostartKnobMargin));
            }
        }
    }

    public IBrush AutostartBrush => _isAutostartEnabled ? ToggleOnBg : ToggleOffBg;
    public Thickness AutostartKnobMargin => _isAutostartEnabled ? new Thickness(16, 0, 0, 0) : new Thickness(0);

    public bool IsRunning => _currentPhase == BridgePhase.Running;
    public bool IsIdle => !IsRunning;
    // The running view is the same for both sources; the board's details show while the belt is idle.
    public bool ShowRunningHero => IsRunning;
    public bool ShowBoardDetails => IsBoard && !IsRunning;
    public bool ShowPcIdle => IsPcBridge && IsIdle;

    public bool IsToastVisible => IsBoard
        ? _boardUnreachable
        : _currentPhase is BridgePhase.BluetoothOff or BridgePhase.Error ||
          (_needsWatchRepairHint && !_hintDismissed);

    public bool ShowStatusToast => IsToastVisible && (IsStatusTab || IsBoard);

    public bool CanDismissToast => !IsBoard && _currentPhase is not (BridgePhase.BluetoothOff or BridgePhase.Error);

    public string ToastText => IsBoard
        ? Text.BoardUnreachable
        : _currentPhase is BridgePhase.BluetoothOff or BridgePhase.Error
            ? _errorMessage ?? Text.ToastBtOffFallback
            : Text.ToastRepairHint;

    public IBrush ToastBackgroundBrush => CanDismissToast ? ToastInfoBg : ToastErrBg;
    public IBrush ToastBorderBrush => CanDismissToast ? ToastInfoBorder : ToastErrBorder;
    public IBrush ToastTextBrush => CanDismissToast ? ToastInfoText : ToastErrText;

    public IBrush StatusDotBrush => _currentPhase switch
    {
        BridgePhase.Running => DotEmerald,
        BridgePhase.ScanningR2 or BridgePhase.ConnectedIdle => DotAmber,
        BridgePhase.ReleasedForKsFit => DotSky,
        BridgePhase.BluetoothOff or BridgePhase.Error => DotRose,
        _ => DotSlate
    };

    public string R2ShortStatus
    {
        get => _r2ShortStatus;
        private set => SetField(ref _r2ShortStatus, value);
    }

    public string WatchShortStatus
    {
        get => _watchShortStatus;
        private set => SetField(ref _watchShortStatus, value);
    }

    public string PipeLabel
    {
        get => _pipeLabel;
        private set => SetField(ref _pipeLabel, value);
    }

    public string PaceText
    {
        get => _paceText;
        private set => SetField(ref _paceText, value);
    }

    public bool ShowLowSpeedPaceNote
    {
        get => _showLowSpeedPaceNote;
        private set
        {
            if (SetField(ref _showLowSpeedPaceNote, value))
            {
                OnPropertyChanged(nameof(HeroLabel));
            }
        }
    }

    // Below 2.5 km/h the watch shows no pace, but the app can still show the speed itself.
    public string HeroLabel => ShowLowSpeedPaceNote ? Text.SpeedLabel : Text.CurrentPaceLabel;

    private string HeroReadout(double kmh) => kmh < 2.5
        ? string.Create(CultureInfo.InvariantCulture, $"{kmh:0.0} {Text.SpeedUnit}")
        : RscProtocol.FormatPace(kmh, Text.PaceUnit);

    public string SpeedText
    {
        get => _speedText;
        private set => SetField(ref _speedText, value);
    }

    public string CadenceText
    {
        get => _cadenceText;
        private set => SetField(ref _cadenceText, value);
    }

    public string StepsText
    {
        get => _stepsText;
        private set => SetField(ref _stepsText, value);
    }

    public string TimeDistanceText
    {
        get => _timeDistanceText;
        private set => SetField(ref _timeDistanceText, value);
    }

    public string IdleTitle
    {
        get => _idleTitle;
        private set => SetField(ref _idleTitle, value);
    }

    public string IdleDescription
    {
        get => _idleDescription;
        private set => SetField(ref _idleDescription, value);
    }

    public IList<Point> SparklinePoints
    {
        get => _sparklinePoints;
        private set => SetField(ref _sparklinePoints, value);
    }

    public IList<Point> SparklineFillPoints
    {
        get => _sparklineFillPoints;
        private set => SetField(ref _sparklineFillPoints, value);
    }

    public bool HasSessions => Sessions.Count > 0;
    public bool HasNoSessions => Sessions.Count == 0;
    public bool HasLogs => LogEntries.Count > 0;
    public bool HasNoLogs => LogEntries.Count == 0;

    public void ApplySnapshot(BridgeSnapshot snapshot, IReadOnlyList<double>? seedSpeedHistory = null) =>
        RenderSnapshot(snapshot, seedSpeedHistory, recordHistory: true);

    public void SetLanguage(AppLanguage language)
    {
        if (_language == language)
        {
            return;
        }

        _language = language;
        _settingsStore?.SaveLanguage(language);
        _isLogCopied = false;

        OnPropertyChanged(nameof(Language));
        OnPropertyChanged(nameof(Text));
        OnPropertyChanged(nameof(HeroLabel));
        OnPropertyChanged(nameof(IsEnglish));
        OnPropertyChanged(nameof(IsUkrainian));
        OnPropertyChanged(nameof(CopyLogButtonText));

        if (IsBoard)
        {
            RenderBoardStatus();
            RenderBoardWorkouts();
        }
        else if (_lastSnapshot is not null)
        {
            RenderSnapshot(_lastSnapshot, seedSpeedHistory: null, recordHistory: false);
        }
        else
        {
            ApplyDefaultIdleStrings();
        }

        if (IsPcBridge)
        {
            SetSessions(_lastSessions);
        }
        NotifySourceTextProperties();
        NotifyToastProperties();
        LanguageChanged?.Invoke(language);
    }

    private void ApplyDefaultIdleStrings()
    {
        WatchShortStatus = Text.WatchWaiting;
        R2ShortStatus = Text.R2Idle;
        PipeLabel = Text.PipeWaiting;
        IdleTitle = Text.IdleWaitingTitle;
        IdleDescription = Text.IdleWaitingDescription;
        SpeedText = string.Create(CultureInfo.InvariantCulture, $"0.0 {Text.SpeedUnit}");
        CadenceText = $"0 {Text.CadenceUnit}";
    }

    private void RenderSnapshot(BridgeSnapshot snapshot, IReadOnlyList<double>? seedSpeedHistory, bool recordHistory)
    {
        _lastSnapshot = snapshot;
        var previousPhase = _currentPhase;
        var previousHint = _needsWatchRepairHint;

        _currentPhase = snapshot.Phase;
        _errorMessage = snapshot.ErrorMessage;

        if (!previousHint && snapshot.NeedsWatchRepairHint)
        {
            _hintDismissed = false;
        }

        _needsWatchRepairHint = snapshot.NeedsWatchRepairHint;

        WatchShortStatus = snapshot.Phase switch
        {
            BridgePhase.BluetoothOff or BridgePhase.Error => Text.WatchError,
            _ => snapshot.WatchConnected ? Text.WatchConnected : Text.WatchWaiting
        };

        R2ShortStatus = snapshot.Phase switch
        {
            BridgePhase.ScanningR2 => Text.R2Scanning,
            BridgePhase.ConnectedIdle => snapshot.SpeedKmh == 0 && snapshot.Steps > 0 ? Text.R2Paused : Text.R2Connected,
            BridgePhase.Running => Text.R2Running,
            BridgePhase.ReleasedForKsFit => Text.R2Released,
            BridgePhase.BluetoothOff => Text.R2BtOff,
            BridgePhase.Error => Text.R2Error,
            _ => Text.R2Idle
        };

        PipeLabel = snapshot.Phase switch
        {
            BridgePhase.ScanningR2 => Text.PipeScanning,
            BridgePhase.ConnectedIdle => Text.PipeReady,
            BridgePhase.Running => Text.PipeLive,
            BridgePhase.ReleasedForKsFit => Text.PipeKsFit,
            BridgePhase.BluetoothOff => Text.PipeBtOff,
            BridgePhase.Error => Text.PipeError,
            _ => Text.PipeWaiting
        };

        (IdleTitle, IdleDescription) = snapshot.Phase switch
        {
            BridgePhase.ScanningR2 => (Text.IdleScanningTitle, Text.IdleScanningDescription),
            BridgePhase.ConnectedIdle => (Text.IdleConnectedTitle, Text.IdleConnectedDescription),
            BridgePhase.ReleasedForKsFit => (Text.IdleReleasedTitle, Text.IdleReleasedDescription),
            BridgePhase.BluetoothOff => (Text.IdleBtOffTitle, snapshot.ErrorMessage ?? Text.IdleBtOffDescription),
            BridgePhase.Error => (Text.IdleErrorTitle, snapshot.ErrorMessage ?? Text.IdleErrorDescription),
            _ => (Text.IdleWaitingTitle, Text.IdleWaitingDescription)
        };

        PaceText = snapshot.Phase == BridgePhase.Running
            ? HeroReadout(snapshot.SpeedKmh)
            : "—";
        ShowLowSpeedPaceNote = snapshot.Phase == BridgePhase.Running && snapshot.SpeedKmh < 2.5;
        SpeedText = string.Create(CultureInfo.InvariantCulture, $"{snapshot.SpeedKmh:0.0} {Text.SpeedUnit}");
        CadenceText = $"{snapshot.CadenceSpm} {Text.CadenceUnit}";
        StepsText = FormatThousands(snapshot.Steps);

        TimeDistanceText = FormatTimeDistance(snapshot.BeltTimeSeconds, snapshot.BeltDistanceKm);

        if (recordHistory)
        {
            if (seedSpeedHistory is { Count: > 0 })
            {
                _speedHistory.Clear();
                foreach (var v in seedSpeedHistory.TakeLast(MaxSparkPoints))
                {
                    _speedHistory.Add(v);
                }
            }
            else if (snapshot.Phase == BridgePhase.Running)
            {
                _speedHistory.Add(snapshot.SpeedKmh);
                if (_speedHistory.Count > MaxSparkPoints)
                {
                    _speedHistory.RemoveAt(0);
                }
            }
            else if (snapshot.Phase is BridgePhase.WaitingForWatch or BridgePhase.ReleasedForKsFit)
            {
                _speedHistory.Clear();
            }

            RebuildSparkline();
        }

        NotifyPhaseChanged(previousPhase);
        NotifyToastProperties();
    }

    private void NotifyPhaseChanged(BridgePhase previousPhase)
    {
        if (previousPhase != _currentPhase)
        {
            OnPropertyChanged(nameof(IsRunning));
            OnPropertyChanged(nameof(IsIdle));
            OnPropertyChanged(nameof(ShowRunningHero));
            OnPropertyChanged(nameof(ShowBoardDetails));
            OnPropertyChanged(nameof(ShowPcIdle));
            OnPropertyChanged(nameof(StatusDotBrush));
            StatusVisualChanged?.Invoke(_currentPhase);
        }

    }

    public void SetSessions(IReadOnlyList<RunSessionRecord> records)
    {
        _lastSessions = records.ToArray();
        Sessions.Clear();
        var culture = CultureInfo.GetCultureInfo(Text.DateCultureName);
        foreach (var r in _lastSessions)
        {
            var localStart = r.StartedAt.ToLocalTime();
            var datePart = localStart.Date == DateTime.Today
                ? Text.TodayLabel
                : localStart.ToString("d MMM", culture);
            var title = $"{datePart} · {localStart:HH:mm}";
            var pace = HistoryFormat.Pace(r.AvgSpeedKmh, Text);
            var steps = r.Steps > 0 ? string.Format(culture, Text.BoardWorkoutStepsFormat, FormatThousands(r.Steps)) : null;
            Sessions.Add(new SessionItemViewModel(
                Text.BoardWorkoutRun,
                false,
                title,
                HistoryFormat.Distance(r.DistanceKm * 1000.0, Text, culture),
                HistoryFormat.Duration(r.DurationSeconds, Text),
                pace ?? HistoryFormat.Speed(r.AvgSpeedKmh, Text, culture),
                pace is null ? null : $"({HistoryFormat.Speed(r.AvgSpeedKmh, Text, culture)})",
                steps,
                Text.LocalizeReleaseReason(r.ReleaseReason)));
        }

        OnPropertyChanged(nameof(HasSessions));
        OnPropertyChanged(nameof(HasNoSessions));
    }

    public void SetLogs(IReadOnlyList<string> lines)
    {
        LogEntries.Clear();
        foreach (var line in lines)
        {
            LogEntries.Add(line);
        }

        OnPropertyChanged(nameof(HasLogs));
        OnPropertyChanged(nameof(HasNoLogs));
    }

    public void AddLog(string line)
    {
        LogEntries.Add(line);
        while (LogEntries.Count > 100)
        {
            LogEntries.RemoveAt(0);
        }

        OnPropertyChanged(nameof(HasLogs));
        OnPropertyChanged(nameof(HasNoLogs));
    }

    private void CopyLog()
    {
        if (LogEntries.Count == 0)
        {
            return;
        }

        CopyLogsRequested?.Invoke(string.Join(Environment.NewLine, LogEntries));
        _isLogCopied = true;
        OnPropertyChanged(nameof(CopyLogButtonText));
    }

    private void ToggleAutostart()
    {
        var next = !IsAutostartEnabled;
        if (_autostart is { IsSupported: true })
        {
            try
            {
                _autostart.SetEnabled(next);
                IsAutostartEnabled = _autostart.IsEnabled();
                return;
            }
            catch
            {
                // Keep UI state unchanged if registry write fails.
                return;
            }
        }

        IsAutostartEnabled = next;
    }

    private void RebuildSparkline()
    {
        if (_speedHistory.Count < 2)
        {
            SparklinePoints = [];
            SparklineFillPoints = [];
            return;
        }

        var rawMin = _speedHistory.Min();
        var rawMax = _speedHistory.Max();
        var min = Math.Max(0.0, rawMin - 0.6);
        var max = Math.Max(rawMax + 0.4, min + 1.5);
        const double padY = 4.0;
        var span = max - min;

        var points = Downsample(_speedHistory, SparkBuckets);
        var line = new List<Point>(points.Count);
        for (var i = 0; i < points.Count; i++)
        {
            var x = i / (double)(points.Count - 1) * SparkWidth;
            var norm = (points[i] - min) / span;
            var y = SparkHeight - padY - norm * (SparkHeight - padY * 2.0);
            line.Add(new Point(x, y));
        }

        var fill = new List<Point>(line.Count + 2);
        fill.AddRange(line);
        fill.Add(new Point(SparkWidth, SparkHeight));
        fill.Add(new Point(0, SparkHeight));

        SparklinePoints = line;
        SparklineFillPoints = fill;
    }

    private static IReadOnlyList<double> Downsample(IReadOnlyList<double> values, int buckets)
    {
        if (values.Count <= buckets)
        {
            return values;
        }

        var result = new double[buckets];
        for (var b = 0; b < buckets; b++)
        {
            var from = b * values.Count / buckets;
            var to = Math.Max(from + 1, (b + 1) * values.Count / buckets);
            var sum = 0.0;
            for (var i = from; i < to; i++)
            {
                sum += values[i];
            }
            result[b] = sum / (to - from);
        }
        return result;
    }

    private void NotifyToastProperties()
    {
        OnPropertyChanged(nameof(IsToastVisible));
        OnPropertyChanged(nameof(ShowStatusToast));
        OnPropertyChanged(nameof(CanDismissToast));
        OnPropertyChanged(nameof(ToastText));
        OnPropertyChanged(nameof(ToastBackgroundBrush));
        OnPropertyChanged(nameof(ToastBorderBrush));
        OnPropertyChanged(nameof(ToastTextBrush));
    }

    private static string FormatThousands(int value)
    {
        var nfi = (NumberFormatInfo)CultureInfo.InvariantCulture.NumberFormat.Clone();
        nfi.NumberGroupSeparator = " ";
        return value.ToString("N0", nfi);
    }

    private static string FormatTimeDistance(int seconds, double distanceKm) =>
        string.Create(CultureInfo.InvariantCulture, $"{seconds / 60:00}:{seconds % 60:00} · {distanceKm:0.00}");

    private bool SetField<T>(ref T field, T value, [CallerMemberName] string? propertyName = null)
    {
        if (EqualityComparer<T>.Default.Equals(field, value))
        {
            return false;
        }

        field = value;
        OnPropertyChanged(propertyName);
        return true;
    }

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null) =>
        PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
}
