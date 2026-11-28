using System.Diagnostics;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Markup.Xaml;
using Avalonia.Threading;
using TreadPod.App.Bluetooth;
using TreadPod.App.Localization;
using TreadPod.App.Platform;
using TreadPod.App.ViewModels;
using TreadPod.App.Views;
using TreadPod.Core.Bridge;

namespace TreadPod.App;

public sealed class App : Application
{
    private AppSources? _sources;
    private HttpClient? _boardHttp;
    private FileLogSink? _fileLogSink;
    private PowerResumeMonitor? _powerMonitor;
    private bool _shuttingDown;
    private TrayIcon? _trayIcon;
    private NativeMenuItem? _trayToggleItem;
    private NativeMenuItem? _trayExitItem;
    private MainWindow? _mainWindow;
    private MainViewModel? _viewModel;
    private IClassicDesktopStyleApplicationLifetime? _desktop;

    public override void Initialize()
    {
        AvaloniaXamlLoader.Load(this);
    }

    public override void OnFrameworkInitializationCompleted()
    {
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            _desktop = desktop;
            desktop.ShutdownMode = ShutdownMode.OnExplicitShutdown;

            try
            {
                _fileLogSink = new FileLogSink();
                _fileLogSink.WriteSystem("--- TreadPod started ---");
            }
            catch
            {
                // Ignore if %LocalAppData%\TreadPod\logs is unwritable.
            }

            AppDomain.CurrentDomain.UnhandledException += (_, e) =>
            {
                _fileLogSink?.WriteSystem($"FATAL UnhandledException: {e.ExceptionObject}");
            };
            TaskScheduler.UnobservedTaskException += (_, e) =>
            {
                _fileLogSink?.WriteSystem($"UnobservedTaskException: {e.Exception}");
            };

            var autostart = new WindowsAutostartService();
            var settingsStore = new JsonAppSettingsStore();
            var initialLanguage = settingsStore.LoadLanguage() ?? JsonAppSettingsStore.DetectDefaultLanguage();
            var sessionStore = new JsonSessionStore();
            _viewModel = new MainViewModel(autostart, settingsStore, initialLanguage);
            _mainWindow = new MainWindow { DataContext = _viewModel };
            _boardHttp = new HttpClient(new HttpClientHandler { AllowAutoRedirect = false, UseProxy = false });
            _sources = new AppSources(
                _viewModel,
                () => new BridgeEngine(new WinRtRscPeripheralServer(), new WinRtR2ClientFactory(), sessionStore),
                sessionStore,
                _boardHttp,
                line => _fileLogSink?.Write(line));

            _viewModel.SourceChangeRequested += _sources.SwitchAsync;
            _mainWindow.PropertyChanged += (_, e) =>
            {
                if (e.Property == Visual.IsVisibleProperty)
                {
                    _sources.SetWindowVisible(_mainWindow.IsVisible);
                }
            };
            _viewModel.HideRequested += () => _mainWindow?.Hide();
            _viewModel.ExitRequested += () => _ = ShutdownGracefullyAsync();
            _viewModel.LanguageChanged += lang => ApplyTrayLanguage(lang);
            _viewModel.PropertyChanged += (_, e) =>
            {
                if (e.PropertyName is nameof(MainViewModel.TrayTooltip) or nameof(MainViewModel.TrayExitLabel))
                {
                    ApplyTraySource();
                }
            };
            _viewModel.CopyLogsRequested += text =>
            {
                if (_mainWindow?.Clipboard is { } clipboard)
                {
                    _ = clipboard.SetTextAsync(text);
                }
            };
            _viewModel.OpenLogsFolderRequested += OpenLogsFolder;
            _viewModel.StatusVisualChanged += phase =>
            {
                if (_trayIcon is not null)
                {
                    _trayIcon.Icon = TrayIconBitmapFactory.Create(phase);
                }
            };

            SetupTrayIcon(initialLanguage);
            ApplyTraySource();
            _powerMonitor = new PowerResumeMonitor(() => Dispatcher.UIThread.Post(_sources.RequestResume));
            Dispatcher.UIThread.Post(() => _ = StartInitialSourceAsync());

            ShowPopover();
        }

        base.OnFrameworkInitializationCompleted();
    }

    private void SetupTrayIcon(AppLanguage language)
    {
        var strings = UiStrings.For(language);
        var menu = new NativeMenu();
        _trayToggleItem = new NativeMenuItem(strings.TrayOpenLabel);
        _trayToggleItem.Click += (_, _) => TogglePopover();
        _trayExitItem = new NativeMenuItem(strings.TrayExitLabel);
        _trayExitItem.Click += (_, _) => _ = ShutdownGracefullyAsync();

        menu.Items.Add(_trayToggleItem);
        menu.Items.Add(new NativeMenuItemSeparator());
        menu.Items.Add(_trayExitItem);

        _trayIcon = new TrayIcon
        {
            ToolTipText = strings.TrayTooltip,
            Icon = TrayIconBitmapFactory.Create(BridgePhase.WaitingForWatch),
            Menu = menu,
            IsVisible = true
        };
        _trayIcon.Clicked += (_, _) => TogglePopover();
    }

    private void ApplyTrayLanguage(AppLanguage language)
    {
        var strings = UiStrings.For(language);
        if (_trayToggleItem is not null)
        {
            _trayToggleItem.Header = strings.TrayOpenLabel;
        }

        ApplyTraySource();
    }

    private void ApplyTraySource()
    {
        if (_viewModel is not { } vm)
        {
            return;
        }

        if (_trayExitItem is not null && !Equals(_trayExitItem.Header, vm.TrayExitLabel))
        {
            _trayExitItem.Header = vm.TrayExitLabel;
        }

        if (_trayIcon is not null && _trayIcon.ToolTipText != vm.TrayTooltip)
        {
            _trayIcon.ToolTipText = vm.TrayTooltip;
        }
    }

    private void TogglePopover()
    {
        if (_mainWindow is null)
        {
            return;
        }

        if (_mainWindow.IsVisible)
        {
            _mainWindow.Hide();
        }
        else
        {
            ShowPopover();
        }
    }

    private void ShowPopover()
    {
        if (_mainWindow is null)
        {
            return;
        }

        _mainWindow.Show();
        _mainWindow.PositionNearTaskbar();
        _mainWindow.Activate();
    }

    private async Task StartInitialSourceAsync()
    {
        try
        {
            if (_sources is not null && _viewModel is not null)
            {
                await _sources.SwitchAsync(_viewModel.Source);
            }
        }
        catch (Exception ex)
        {
            _fileLogSink?.WriteSystem($"Source startup error: {ex.Message}");
        }
    }

    private void OpenLogsFolder()
    {
        try
        {
            var dir = _fileLogSink?.LogDirectory ?? Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "TreadPod",
                "logs");
            Directory.CreateDirectory(dir);
            Process.Start(new ProcessStartInfo
            {
                FileName = dir,
                UseShellExecute = true
            });
        }
        catch
        {
            // Ignore shell open failures.
        }
    }

    private async Task ShutdownGracefullyAsync()
    {
        if (_shuttingDown)
        {
            return;
        }

        _shuttingDown = true;
        try
        {
            _powerMonitor?.Dispose();
            if (_sources is not null)
            {
                await _sources.DisposeAsync();
            }
        }
        catch
        {
            // Continue shutting down UI cleanly.
        }
        finally
        {
            _boardHttp?.Dispose();
            _fileLogSink?.WriteSystem("--- TreadPod exiting ---");
            _fileLogSink?.Dispose();
            _fileLogSink = null;
        }

        Dispatcher.UIThread.Post(() =>
        {
            if (_trayIcon is not null)
            {
                _trayIcon.IsVisible = false;
                _trayIcon.Dispose();
                _trayIcon = null;
            }

            if (_mainWindow is not null)
            {
                _mainWindow.AllowProcessClose = true;
                _mainWindow.Close();
            }

            _desktop?.Shutdown();
        });
    }
}
