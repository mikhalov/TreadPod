using System.Net;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.Headless.XUnit;
using Avalonia.Input;
using Avalonia.Threading;
using TreadPod.App.Localization;
using TreadPod.App.Platform;
using TreadPod.App.ViewModels;
using TreadPod.App.Views;
using TreadPod.Core.Board;
using TreadPod.Core.Bridge;
using Xunit;

namespace TreadPod.Tests;

public sealed class MainWindowHeadlessTests
{
    private static readonly string ScreenshotDir =
        Environment.GetEnvironmentVariable("TREADPOD_SCREENSHOT_DIR") is { Length: > 0 } dir
            ? dir
            : Path.Combine(Path.GetTempPath(), "TreadPod.TestScreenshots");

    [AvaloniaFact]
    public async Task BoardModeUsesTheExistingTabsAndConfirmsBeforeForgetting()
    {
        Directory.CreateDirectory(ScreenshotDir);
        var settingsPath = Path.Combine(Path.GetTempPath(), $"TreadPod.SettingsTest.{Guid.NewGuid():N}.json");
        File.WriteAllText(settingsPath, """{"Language":"en"}""");
        try
        {
            var settings = new JsonAppSettingsStore(settingsPath);
            var vm = new MainViewModel(settingsStore: settings);
            Assert.Equal(AppLanguage.En, vm.Language);
            Assert.Equal(SourceSettings.Default, vm.Source);
            var forgetCalls = 0;
            var endCalls = 0;
            var logCalls = 0;
            var statusJson = BoardClientTests.StatusWithSession;
            var releaseCalls = 0;
            using var http = new HttpClient(new FakeBoardHandler(request =>
            {
                Assert.Equal("192.168.0.64", request.RequestUri!.Host);
                switch (request.RequestUri.PathAndQuery)
                {
                    case "/status":
                        return FakeBoardHandler.Ok(statusJson);
                    case "/workouts":
                        return FakeBoardHandler.Ok($"[{BoardClientTests.WalkJson},{BoardClientTests.WorkoutJson}]");
                    case "/settings?ksfit_release=1":
                        Assert.Equal(HttpMethod.Post, request.Method);
                        releaseCalls++;
                        statusJson = statusJson.Replace("\"ksfit_release\":false", "\"ksfit_release\":true");
                        return new HttpResponseMessage(HttpStatusCode.NoContent);
                    case "/log?lines=200":
                        logCalls++;
                        return FakeBoardHandler.Ok("2026-11-28T20:14:50+02:00 R2 connected\n");
                    case "/treadmill":
                        return FakeBoardHandler.Ok(forgetCalls == 0
                            ? """{"saved":"82:20:00:28:45:ab","name":"KS-SC-BLR2C"}"""
                            : """{"saved":null,"name":"KS-SC-BLR2C"}""");
                    case "/workout/end":
                        Assert.Equal(HttpMethod.Post, request.Method);
                        endCalls++;
                        statusJson = BoardClientTests.StatusJson.Replace("\"streaming\"", "\"connected, belt idle\"").Replace("\"kmh\":0.5", "\"kmh\":0.0");
                        return new HttpResponseMessage(HttpStatusCode.Accepted);
                    case "/treadmill/forget":
                        Assert.Equal(HttpMethod.Post, request.Method);
                        forgetCalls++;
                        return new HttpResponseMessage(HttpStatusCode.NoContent);
                    default:
                        throw new InvalidOperationException($"Unexpected request {request.RequestUri}");
                }
            }));
            await using var sources = new AppSources(vm, () => throw new InvalidOperationException("BLE started"), new EmptySessions(), http);
            vm.SourceChangeRequested += sources.SwitchAsync;
            var window = new MainWindow { DataContext = vm, AllowProcessClose = true };
            window.PropertyChanged += (_, e) =>
            {
                if (e.Property == Visual.IsVisibleProperty)
                {
                    sources.SetWindowVisible(window.IsVisible);
                }
            };

            window.Show();
            try
            {
                ClickControl(window, window.FindControl<Button>("MenuButton")!);
                var ksFitRelease = window.FindControl<Button>("KsFitReleaseButton")!;
                Assert.False(ksFitRelease.IsEffectivelyVisible);
                window.FindControl<TextBox>("BoardHostInput")!.Text = "192.168.0.64";
                ClickControl(window, window.FindControl<Button>("BoardSourceButton")!);
                await WaitForUiAsync(() => vm.IsBoard && settings.LoadSource().Mode == SourceMode.Board);
                Assert.Equal("192.168.0.64", settings.LoadSource().BoardHost);
                Assert.Equal("Board: 192.168.0.64", window.FindControl<TextBlock>("SourceIndicatorText")!.Text);

                ClickControl(window, window.FindControl<Button>("LangUkButton")!);
                Assert.Equal(AppLanguage.Uk, settings.LoadLanguage());
                Assert.Equal(vm.Source, settings.LoadSource());
                Assert.Equal("Плата: 192.168.0.64", window.FindControl<TextBlock>("SourceIndicatorText")!.Text);
                await WaitForUiAsync(() => vm.CanToggleKsFitRelease);
                Assert.False(vm.IsKsFitReleaseEnabled);
                Assert.True(ksFitRelease.IsEffectivelyVisible);
                ClickControl(window, ksFitRelease);
                await WaitForUiAsync(() => vm.IsKsFitReleaseEnabled && vm.CanToggleKsFitRelease);
                Assert.Equal(1, releaseCalls);
                Assert.Equal("Ходьба", vm.BoardSessionKindText);
                ClickControl(window, window.FindControl<Button>("LangEnButton")!);
                ClickControl(window, window.FindControl<Button>("MenuButton")!);
                await WaitForUiAsync(() => vm.CanForgetTreadmill);
                Assert.False(window.FindControl<Border>("ToastBanner")!.IsVisible);
                // A streaming board uses the same running view as the PC bridge.
                Assert.True(window.FindControl<Border>("RunningHeroPanel")!.IsVisible);
                Assert.False(window.FindControl<Border>("BoardStatusPanel")!.IsVisible);
                Assert.Equal("0.5 km/h", vm.SpeedText);
                Assert.Equal("0.5 km/h", window.FindControl<TextBlock>("PaceReadoutText")!.Text);
                Assert.True(vm.ShowLowSpeedPaceNote);
                Assert.Equal("02:05 · 0.15", window.FindControl<TextBlock>("TimeDistanceReadout")!.Text);
                Assert.Equal("Walk", window.FindControl<TextBlock>("BoardSessionKindLabel")!.Text);
                Assert.Equal("258", vm.StepsText);
                SaveFrame(window, "05_board_running.png");

                statusJson = BoardClientTests.SuspendedStatusWithSession;
                var suspendedSession = window.FindControl<TextBlock>("BoardSessionLabel")!;
                await WaitForUiAsync(() => suspendedSession.IsEffectivelyVisible && vm.ShowSuspendedBoardSession);
                Assert.Equal("Workout: Walk · treadmill link lost · ends on its own in 7:42", suspendedSession.Text);
                ClickControl(window, window.FindControl<Button>("MenuButton")!);
                ClickControl(window, window.FindControl<Button>("LangUkButton")!);
                Assert.Equal("Тренування: Ходьба · немає зв'язку з доріжкою · авто-завершення через 7:42", suspendedSession.Text);
                ClickControl(window, window.FindControl<Button>("LangEnButton")!);
                ClickControl(window, window.FindControl<Button>("MenuButton")!);
                SaveFrame(window, "06a_board_suspended_countdown.png");

                // Ending asks first, then posts once; the board then reports no workout and the old steps go away.
                var endWorkout = window.FindControl<Button>("EndWorkoutButton")!;
                var endConfirmation = window.FindControl<Grid>("EndWorkoutConfirmBox")!;
                Assert.True(endWorkout.IsEffectivelyVisible);
                ClickControl(window, endWorkout);
                Assert.True(endConfirmation.IsVisible);
                SaveFrame(window, "06b_board_end_confirm.png");
                ClickControl(window, window.FindControl<Button>("CancelEndWorkoutButton")!);
                Assert.False(endConfirmation.IsVisible);
                Assert.Equal(0, endCalls);
                ClickControl(window, endWorkout);
                ClickControl(window, window.FindControl<Button>("ConfirmEndWorkoutButton")!);
                await WaitForUiAsync(() => endCalls == 1 && !vm.ShowBoardSessionKind);
                Assert.True(window.FindControl<Border>("BoardStatusPanel")!.IsVisible);
                Assert.False(suspendedSession.IsEffectivelyVisible);
                Assert.False(endWorkout.IsEffectivelyVisible);
                Assert.False(vm.ShowEndWorkoutError);
                Assert.Equal("—", vm.StepsText);

                statusJson = BoardClientTests.StatusJson.Replace("\"streaming\"", "\"connected, belt idle\"").Replace("\"kmh\":0.5", "\"kmh\":0.0");
                await WaitForUiAsync(() => !suspendedSession.IsEffectivelyVisible);
                Assert.True(window.FindControl<Border>("BoardStatusPanel")!.IsVisible);
                Assert.False(window.FindControl<Border>("RunningHeroPanel")!.IsVisible);
                Assert.Equal("0.0 km/h", window.FindControl<TextBlock>("BoardSpeedText")!.Text);
                Assert.Contains("82:20:00:28:45:ab", vm.BoardSavedTreadmillText);
                Assert.Equal("subscribed", vm.WatchShortStatus);
                SaveFrame(window, "06_board_status.png");

                var forget = window.FindControl<Button>("ForgetTreadmillButton")!;
                var confirmation = window.FindControl<Grid>("ForgetTreadmillConfirmBox")!;
                ClickControl(window, forget);
                Assert.True(confirmation.IsVisible);
                Assert.Equal(0, forgetCalls);
                SaveFrame(window, "07_board_forget_confirm.png");
                ClickControl(window, window.FindControl<Button>("CancelForgetTreadmillButton")!);
                Assert.Equal(0, forgetCalls);
                Assert.False(confirmation.IsVisible);
                ClickControl(window, forget);
                ClickControl(window, window.FindControl<Button>("ConfirmForgetTreadmillButton")!);
                await WaitForUiAsync(() => forgetCalls == 1 && !vm.CanForgetTreadmill);
                Assert.Equal("Saved treadmill: none", vm.BoardSavedTreadmillText);

                ClickControl(window, window.FindControl<Button>("TabHistoryButton")!);
                await WaitForUiAsync(() => vm.HasSessions);
                Assert.Equal(2, vm.Sessions.Count);
                var workout = vm.Sessions[0];
                Assert.EndsWith(" · 20:14", workout.Title);
                Assert.Equal("Walk", workout.Kind);
                Assert.True(workout.IsWalk);
                Assert.Equal("Run", vm.Sessions[1].Kind);
                Assert.Equal("1 min 8 s", workout.DurationText);
                Assert.Equal("55 m", workout.DistanceText);
                Assert.Equal("20:33 /km", workout.PaceText);
                Assert.Equal("(2.9 km/h)", workout.SpeedText);
                Assert.Equal("94 steps · 83 spm · max 3 km/h", workout.DetailsText);
                Assert.Equal("watch disconnected", workout.EndReason);
                SaveFrame(window, "08_board_history.png");

                window.Hide();
                vm.SelectLogTabCommand.Execute(null);
                FlushUi();
                Assert.Equal(0, logCalls);
                window.Show();
                await WaitForUiAsync(() => vm.HasLogs);
                Assert.Equal("2026-11-28T20:14:50+02:00 R2 connected", Assert.Single(vm.LogEntries));
                Assert.False(window.FindControl<Button>("OpenLogsFolderButton")!.IsVisible);

                var running = new BoardStatus(1000, DateTimeOffset.Now, -50, new BoardWatch(true, 1), "streaming", 1,
                    6.5, 80, 120, 1, 0, 1, 0, 0, null, null);
                vm.ApplyBoardStatus(running, unreachable: false);
                FlushUi();
                Assert.StartsWith("6.5", vm.SpeedText);
                Assert.Equal("80 spm", vm.CadenceText);
                // Off the belt the watch keeps the held cadence, the window shows the steps really taken.
                vm.ApplyBoardStatus(running with { SpmMeasured = 0 }, unreachable: false);
                Assert.Equal("0 spm", vm.CadenceText);
                Assert.Equal("Current pace", vm.HeroLabel);
                Assert.Equal("9:14 /km", vm.PaceText);
                // Ten minutes of 1 s samples stay on the chart, averaged down to 120 points.
                for (var i = 0; i < 600; i++)
                {
                    vm.ApplyBoardStatus(running with { UptimeMs = 2000 + i * 1000, Kmh = i < 300 ? 4.0 : 6.0 }, unreachable: false);
                }
                Assert.Equal(120, vm.SparklinePoints.Count);
                Assert.True(vm.SparklinePoints[0].Y > vm.SparklinePoints[^1].Y);
                vm.ApplyBoardStatus(running, unreachable: true);
                FlushUi();
                Assert.StartsWith("0.0", vm.SpeedText);
                Assert.StartsWith("0", vm.CadenceText);
                Assert.DoesNotContain("streaming", vm.TrayTooltip, StringComparison.OrdinalIgnoreCase);

                vm.ApplyBoardStatus(null, unreachable: true);
                FlushUi();
                Assert.True(window.FindControl<Border>("ToastBanner")!.IsVisible);
                Assert.Equal("Board unreachable", window.FindControl<TextBlock>("ToastMessageText")!.Text);
                Assert.Contains("Board unreachable", vm.TrayTooltip);
            }
            finally
            {
                window.Close();
            }
        }
        finally
        {
            File.Delete(settingsPath);
        }
    }

    private static async Task WaitForUiAsync(Func<bool> ready)
    {
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
        while (!ready())
        {
            await Task.Delay(10, timeout.Token);
        }
        FlushUi();
    }

    [AvaloniaFact]
    public void ClickThroughAllControls_AndCaptureRenderedScreenshots()
    {
        Directory.CreateDirectory(ScreenshotDir);

        var vm = new MainViewModel(initialLanguage: AppLanguage.En);
        var exitFired = false;
        string? copiedLogText = null;
        var openLogsFired = false;
        vm.ExitRequested += () => exitFired = true;
        vm.CopyLogsRequested += text => copiedLogText = text;
        vm.OpenLogsFolderRequested += () => openLogsFired = true;

        var window = new MainWindow
        {
            DataContext = vm
        };
        window.Show();
        FlushUi();

        // 1. Startup state with repair hint banner
        vm.ApplySnapshot(new BridgeSnapshot(
            Phase: BridgePhase.WaitingForWatch,
            WatchConnected: false,
            R2Name: null,
            R2StatusText: "Idle",
            SpeedKmh: 0,
            CadenceSpm: 0,
            RscCadence: 0,
            Steps: 0,
            BeltTimeSeconds: 0,
            BeltDistanceKm: 0,
            BeltState: null,
            NeedsWatchRepairHint: true,
            ErrorMessage: null,
            UpdatedAt: DateTimeOffset.Now));
        FlushUi();
        Assert.Equal(430, window.Bounds.Height);
        SaveFrame(window, "01_startup.png");

        var toastBanner = window.FindControl<Border>("ToastBanner")!;
        var dismissToastButton = window.FindControl<Button>("DismissToastButton")!;
        Assert.True(toastBanner.IsVisible);

        // Click real Dismiss button on startup hint
        ClickControl(window, dismissToastButton);
        Assert.False(toastBanner.IsVisible);
        Assert.Equal(430, window.Bounds.Height);

        // 2. Active running state at 7.5 km/h with sparkline
        vm.ApplySnapshot(
            new BridgeSnapshot(
                Phase: BridgePhase.Running,
                WatchConnected: true,
                R2Name: "KS-SC-BLR2C",
                R2StatusText: "Streaming",
                SpeedKmh: 7.5,
                CadenceSpm: 162,
                RscCadence: 81,
                Steps: 1420,
                BeltTimeSeconds: 872,
                BeltDistanceKm: 1.82,
                BeltState: 1,
                NeedsWatchRepairHint: false,
                ErrorMessage: null,
                UpdatedAt: DateTimeOffset.Now),
            seedSpeedHistory: [6.4, 6.8, 7.0, 7.2, 7.2, 7.5, 7.5, 7.4, 7.5, 7.6, 7.5, 7.5]);
        FlushUi();
        Assert.Equal("8:00 /km", window.FindControl<TextBlock>("PaceReadoutText")!.Text);
        Assert.Equal(430, window.Bounds.Height);
        SaveFrame(window, "02_running.png");

        // 3. Populate history & click History tab
        vm.SetSessions(
        [
            new RunSessionRecord(DateTimeOffset.Now.AddHours(-2), DateTimeOffset.Now.AddMinutes(-78), 2520, 5.86, 6140, 8.4, "watch saved"),
            new RunSessionRecord(DateTimeOffset.Now.AddDays(-2), DateTimeOffset.Now.AddDays(-2).AddMinutes(31), 1860, 4.20, 4390, 8.1, "3 min idle"),
            new RunSessionRecord(DateTimeOffset.Now.AddDays(-4), DateTimeOffset.Now.AddDays(-4).AddMinutes(50), 3000, 7.10, 7420, 8.5, "watch saved")
        ]);
        vm.SetLogs(
        [
            "20:32:10 R2 FE01 state=1 7.5 km/h steps=1418",
            "20:32:11 RSC 0x2A53 notify 04 15 02 51 (7.5 km/h, 162 spm)",
            "20:32:12 R2 FE01 state=1 7.5 km/h steps=1420"
        ]);
        FlushUi();

        ClickControl(window, window.FindControl<Button>("TabHistoryButton")!);
        Assert.True(window.FindControl<Control>("HistoryTabPanel")!.IsVisible);
        Assert.False(window.FindControl<Control>("StatusTabPanel")!.IsVisible);
        Assert.Equal(430, window.Bounds.Height);
        SaveFrame(window, "03_history.png");

        // Click Log tab, capture frame, and verify Copy + Logs folder actions
        ClickControl(window, window.FindControl<Button>("TabLogButton")!);
        Assert.True(window.FindControl<Control>("LogTabPanel")!.IsVisible);
        Assert.Equal(430, window.Bounds.Height);
        SaveFrame(window, "05_log_tab.png");

        var copyLogButton = window.FindControl<Button>("CopyLogButton")!;
        ClickControl(window, copyLogButton);
        Assert.NotNull(copiedLogText);
        Assert.Contains("RSC 0x2A53 notify", copiedLogText);
        Assert.Equal("Copied", copyLogButton.Content);

        ClickControl(window, window.FindControl<Button>("OpenLogsFolderButton")!);
        Assert.True(openLogsFired);

        // Return to Status tab, test Pin toggle
        ClickControl(window, window.FindControl<Button>("TabStatusButton")!);
        Assert.False(window.Topmost);
        ClickControl(window, window.FindControl<Button>("PinButton")!);
        Assert.True(window.Topmost);

        // 4. Open overlay menu -> toggle Autostart -> click Exit -> verify inline warning -> cancel -> click backdrop
        ClickControl(window, window.FindControl<Button>("MenuButton")!);
        var menuOverlay = window.FindControl<Control>("MenuOverlay")!;
        Assert.True(menuOverlay.IsVisible);
        Assert.Equal(430, window.Bounds.Height);

        var initialAutostart = vm.IsAutostartEnabled;
        ClickControl(window, window.FindControl<Button>("AutostartButton")!);
        Assert.NotEqual(initialAutostart, vm.IsAutostartEnabled);

        ClickControl(window, window.FindControl<Button>("ExitTriggerButton")!);
        var exitConfirmBox = window.FindControl<Border>("ExitConfirmBox")!;
        Assert.True(exitConfirmBox.IsVisible);
        Assert.Equal(430, window.Bounds.Height);
        SaveFrame(window, "04_menu_exit_confirm.png");

        ClickControl(window, window.FindControl<Button>("ExitCancelButton")!);
        Assert.False(exitConfirmBox.IsVisible);
        Assert.False(exitFired);

        // Toggle language to Ukrainian and back to English inside open menu
        ClickControl(window, window.FindControl<Button>("LangUkButton")!);
        Assert.True(vm.IsUkrainian);
        Assert.Equal("8:00 /км", window.FindControl<TextBlock>("PaceReadoutText")!.Text);
        Assert.Equal("Історія", window.FindControl<Button>("TabHistoryButton")!.Content);

        ClickControl(window, window.FindControl<Button>("LangEnButton")!);
        Assert.True(vm.IsEnglish);
        Assert.Equal("8:00 /km", window.FindControl<TextBlock>("PaceReadoutText")!.Text);
        Assert.Equal("History", window.FindControl<Button>("TabHistoryButton")!.Content);

        // Click bottom area of dimmed backdrop -> closes overlay menu
        var backdrop = window.FindControl<Control>("MenuBackdrop")!;
        var backdropPt = backdrop.TranslatePoint(new Point(backdrop.Bounds.Width / 2.0, backdrop.Bounds.Height - 24.0), window);
        Assert.NotNull(backdropPt);
        window.MouseDown(backdropPt!.Value, MouseButton.Left);
        window.MouseUp(backdropPt.Value, MouseButton.Left);
        FlushUi();
        Assert.False(menuOverlay.IsVisible);

        window.AllowProcessClose = true;
        window.Close();
    }

    private static void ClickControl(Window window, Control control)
    {
        FlushUi();
        var center = new Point(control.Bounds.Width / 2.0, control.Bounds.Height / 2.0);
        var pt = control.TranslatePoint(center, window);
        Assert.NotNull(pt);

        window.MouseDown(pt!.Value, MouseButton.Left);
        window.MouseUp(pt.Value, MouseButton.Left);
        FlushUi();
    }

    private static void FlushUi()
    {
        Dispatcher.UIThread.RunJobs();
        AvaloniaHeadlessPlatform.ForceRenderTimerTick(2);
        Dispatcher.UIThread.RunJobs();
    }

    private static void SaveFrame(Window window, string fileName)
    {
        var frame = window.CaptureRenderedFrame();
        Assert.NotNull(frame);
        var fullPath = Path.Combine(ScreenshotDir, fileName);
        frame!.Save(fullPath);
    }

    [Fact]
    public void UiStrings_LocalizesBothEnglishAndLegacyUkrainianReleaseReasons()
    {
        Assert.Equal("watch saved", UiStrings.En.LocalizeReleaseReason("watch saved"));
        Assert.Equal("watch saved", UiStrings.En.LocalizeReleaseReason("годинник зберіг"));
        Assert.Equal("3 min idle", UiStrings.En.LocalizeReleaseReason("простій 3 хв"));

        Assert.Equal("годинник зберіг", UiStrings.Uk.LocalizeReleaseReason("watch saved"));
        Assert.Equal("простій 3 хв", UiStrings.Uk.LocalizeReleaseReason("3 min idle"));
        Assert.Equal("R2 відключилась", UiStrings.Uk.LocalizeReleaseReason("R2 disconnected"));
    }

    [AvaloniaFact]
    public void HistoryCardsShowRoundedUnitsPaceAndDetails()
    {
        Directory.CreateDirectory(ScreenshotDir);
        var vm = new MainViewModel(initialLanguage: AppLanguage.Uk);
        var window = new MainWindow { DataContext = vm };
        window.Show();
        var kyiv = TimeSpan.FromHours(2);
        // Real board workouts from 2026-12-03/06, plus one with link drops.
        vm.SetBoardWorkouts(
        [
            new BoardWorkout(new DateTimeOffset(2026, 12, 6, 15, 59, 48, kyiv), null, null, null, 3722.288, 7355.51, null, null,
                8002, 7.11, 12.0, 128.36, "user", "run"),
            new BoardWorkout(new DateTimeOffset(2026, 12, 6, 15, 44, 43, kyiv), null, null, null, 858.226, 819.34, null, null,
                1273, 3.44, 4.0, 88.88, "user", "walk"),
            new BoardWorkout(new DateTimeOffset(2026, 12, 3, 17, 5, 36, kyiv), null, null, null, 7180.165, 6961.56, null, null,
                10598, 3.49, 6.0, 91.35, "r2_drop", "walk", Resumes: 2, GapS: 74.4)
        ]);
        vm.SelectHistoryTabCommand.Execute(null);
        FlushUi();

        var run = vm.Sessions[0];
        Assert.Equal(("Біг", "7,36 км", "1 год 2 хв", "8:26 /км", "(7,1 км/год)"),
            (run.Kind, run.DistanceText, run.DurationText, run.PaceText, run.SpeedText));
        Assert.Equal("8 002 кроків · 128 кр/хв · макс 12 км/год", run.DetailsText);
        Assert.Equal(("819 м", "14 хв 18 с"), (vm.Sessions[1].DistanceText, vm.Sessions[1].DurationText));
        Assert.Equal("2 год", vm.Sessions[2].DurationText);
        Assert.Equal("доріжка відключилася · 2 обривів, 1 хв 14 с без зв'язку", vm.Sessions[2].EndReason);
        SaveFrame(window, "09_history_cards_uk.png");
    }
}
