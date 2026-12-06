namespace TreadPod.App.Localization;

public sealed class UiStrings
{
    public required string PinTooltip { get; init; }
    public required string MenuTooltip { get; init; }
    public required string HideTooltip { get; init; }

    public required string TabStatus { get; init; }
    public required string TabHistory { get; init; }
    public required string TabLog { get; init; }

    public required string ToastRepairHint { get; init; }
    public required string ToastBtOffFallback { get; init; }

    public required string WatchError { get; init; }
    public required string WatchConnected { get; init; }
    public required string WatchWaiting { get; init; }

    public required string R2Scanning { get; init; }
    public required string R2Paused { get; init; }
    public required string R2Connected { get; init; }
    public required string R2Running { get; init; }
    public required string R2Released { get; init; }
    public required string R2BtOff { get; init; }
    public required string R2Error { get; init; }
    public required string R2Idle { get; init; }

    public required string PipeScanning { get; init; }
    public required string PipeReady { get; init; }
    public required string PipeLive { get; init; }
    public required string PipeKsFit { get; init; }
    public required string PipeBtOff { get; init; }
    public required string PipeError { get; init; }
    public required string PipeWaiting { get; init; }

    public required string CurrentPaceLabel { get; init; }
    public required string LowSpeedPaceNote { get; init; }
    public required string CadenceLabel { get; init; }
    public required string StepsLabel { get; init; }
    public required string TimeDistanceLabel { get; init; }

    public required string PaceUnit { get; init; }
    public required string SpeedUnit { get; init; }
    public required string CadenceUnit { get; init; }
    public required string DistanceUnit { get; init; }
    public required string MinUnit { get; init; }
    public required string TodayLabel { get; init; }
    public required string DateCultureName { get; init; }

    public required string IdleScanningTitle { get; init; }
    public required string IdleScanningDescription { get; init; }
    public required string IdleConnectedTitle { get; init; }
    public required string IdleConnectedDescription { get; init; }
    public required string IdleReleasedTitle { get; init; }
    public required string IdleReleasedDescription { get; init; }
    public required string IdleBtOffTitle { get; init; }
    public required string IdleBtOffDescription { get; init; }
    public required string IdleErrorTitle { get; init; }
    public required string IdleErrorDescription { get; init; }
    public required string IdleWaitingTitle { get; init; }
    public required string IdleWaitingDescription { get; init; }

    public required string HistoryEmpty { get; init; }
    public required string LogEmpty { get; init; }
    public required string CopyLogLabel { get; init; }
    public required string CopiedLogLabel { get; init; }
    public required string OpenLogsFolderLabel { get; init; }

    public required string AutostartLabel { get; init; }
    public required string LanguageLabel { get; init; }
    public required string ExitMenuLabel { get; init; }
    public required string ExitConfirmMessage { get; init; }
    public required string ExitCancelLabel { get; init; }
    public required string ExitConfirmLabel { get; init; }

    public required string TrayOpenLabel { get; init; }
    public required string TrayExitLabel { get; init; }
    public required string TrayTooltip { get; init; }

    public required string SourceLabel { get; init; }
    public required string PcBridgeSource { get; init; }
    public required string BoardSource { get; init; }
    public required string BoardSourceFormat { get; init; }
    public required string BoardHostLabel { get; init; }
    public required string BoardApplyHost { get; init; }
    public required string BoardInvalidHost { get; init; }
    public required string SourceSwitchFailed { get; init; }
    public required string BoardConnecting { get; init; }
    public required string BoardOnline { get; init; }
    public required string BoardOffline { get; init; }
    public required string BoardUnreachable { get; init; }
    public required string BoardWatchSubscribed { get; init; }
    public required string BoardWatchNotSubscribed { get; init; }
    public required string BoardR2NotFound { get; init; }
    public required string BoardR2Streaming { get; init; }
    public required string BoardBeltFormat { get; init; }
    public required string BoardBeltRunning { get; init; }
    public required string BoardBeltStopped { get; init; }
    public required string BoardWifiFormat { get; init; }
    public required string BoardTimeFormat { get; init; }
    public required string BoardWatchDisconnectsFormat { get; init; }
    public required string BoardR2DropsFormat { get; init; }
    public required string BoardSavedTreadmillFormat { get; init; }
    public required string BoardNoSavedTreadmill { get; init; }
    public required string BoardForgetTreadmill { get; init; }
    public required string BoardForgetting { get; init; }
    public required string BoardForgetConfirmMessage { get; init; }
    public required string BoardForgetFailed { get; init; }
    public required string BoardKsFitReleaseLabel { get; init; }
    public required string BoardKsFitReleaseFailed { get; init; }
    public required string BoardExitConfirmMessage { get; init; }
    public required string BoardHistoryEmpty { get; init; }
    public required string BoardLogEmpty { get; init; }
    public required string SpeedLabel { get; init; }
    public required string SecondsUnit { get; init; }
    public required string MetersUnit { get; init; }
    public required string SignalUnit { get; init; }
    public required string BoardWorkoutUptimeFormat { get; init; }
    public required string BoardWorkoutStepsFormat { get; init; }
    public required string BoardWorkoutDropsFormat { get; init; }
    public required string HourUnit { get; init; }
    public required string HistoryCadenceFormat { get; init; }
    public required string HistoryMaxSpeedFormat { get; init; }
    public required string BoardWorkoutWalk { get; init; }
    public required string BoardWorkoutRun { get; init; }
    public required string BoardSessionLinkLost { get; init; }
    public required string BoardSessionFormat { get; init; }
    public required string BoardAutoEndFormat { get; init; }
    public required string BoardEndWorkout { get; init; }
    public required string BoardEndingWorkout { get; init; }
    public required string BoardEndWorkoutConfirmMessage { get; init; }
    public required string BoardEndWorkoutFailed { get; init; }
    public required string BoardReasonUser { get; init; }
    public required string BoardReasonWatchJoined { get; init; }
    public required string BoardReasonWatchLeft { get; init; }
    public required string BoardReasonBeltIdle { get; init; }
    public required string BoardReasonR2Drop { get; init; }
    public required string BoardReasonStatusTimeout { get; init; }
    public required string BoardReasonReboot { get; init; }

    public required string ReasonWatchSaved { get; init; }
    public required string ReasonBeltIdle { get; init; }
    public required string ReasonR2Disconnected { get; init; }
    public required string ReasonPcSleep { get; init; }
    public required string ReasonExit { get; init; }

    public string LocalizeReleaseReason(string reason) => reason switch
    {
        "watch saved" or "годинник зберіг" => ReasonWatchSaved,
        "3 min idle" or "простій 3 хв" => ReasonBeltIdle,
        "R2 disconnected" or "R2 відключилась" => ReasonR2Disconnected,
        "PC sleep" or "сон ПК" => ReasonPcSleep,
        "exit" or "вихід" => ReasonExit,
        _ => reason
    };

    public string LocalizeBoardWorkoutKind(string? kind) => kind == "walk" ? BoardWorkoutWalk : BoardWorkoutRun;

    public string? LocalizeBoardEndReason(string? reason) => reason switch
    {
        "watch_joined" => BoardReasonWatchJoined,
        "watch_left" => BoardReasonWatchLeft,
        "belt_idle" => BoardReasonBeltIdle,
        "r2_drop" => BoardReasonR2Drop,
        "status_timeout" => BoardReasonStatusTimeout,
        "reboot" => BoardReasonReboot,
        "user" => BoardReasonUser,
        _ => reason
    };

    public static UiStrings For(AppLanguage language) => language == AppLanguage.Uk ? Uk : En;

    public static UiStrings En { get; } = new()
    {
        PinTooltip = "Pin always on top",
        MenuTooltip = "Settings",
        HideTooltip = "Hide to tray",

        TabStatus = "Status",
        TabHistory = "History",
        TabLog = "Log",

        ToastRepairHint = "New BLE address — re-pair pod on your watch",
        ToastBtOffFallback = "PC Bluetooth is turned off (RADIO_NOT_AVAILABLE)",

        WatchError = "error",
        WatchConnected = "connected",
        WatchWaiting = "waiting",

        R2Scanning = "scanning…",
        R2Paused = "paused",
        R2Connected = "connected",
        R2Running = "running (1)",
        R2Released = "released",
        R2BtOff = "off",
        R2Error = "error",
        R2Idle = "idle",

        PipeScanning = "scanning",
        PipeReady = "ready",
        PipeLive = "1 Hz",
        PipeKsFit = "KS Fit",
        PipeBtOff = "BT OFF",
        PipeError = "error",
        PipeWaiting = "standby",

        CurrentPaceLabel = "Current pace",
        LowSpeedPaceNote = "watch shows pace from 2.5 km/h",
        CadenceLabel = "Cadence",
        StepsLabel = "Steps",
        TimeDistanceLabel = "Time / Dist",

        PaceUnit = "/km",
        SpeedUnit = "km/h",
        CadenceUnit = "spm",
        DistanceUnit = "km",
        MinUnit = "min",
        TodayLabel = "Today",
        DateCultureName = "en-US",

        IdleScanningTitle = "Watch ready — scanning R2",
        IdleScanningDescription = "Power on KingSmith R2 (make sure KS Fit on your phone is closed).",
        IdleConnectedTitle = "Treadmill connected",
        IdleConnectedDescription = "Belt is stationary. Once you start running, pace will stream to COROS every second.",
        IdleReleasedTitle = "Treadmill released for KS Fit",
        IdleReleasedDescription = "You can sync the session in KS Fit now. Next workout on your watch starts automatically.",
        IdleBtOffTitle = "PC Bluetooth is off",
        IdleBtOffDescription = "Turn on Bluetooth in Windows so the bridge can resume automatically.",
        IdleErrorTitle = "Bluetooth adapter error",
        IdleErrorDescription = "Check your Bluetooth adapter in Device Manager.",
        IdleWaitingTitle = "Bridge active in tray",
        IdleWaitingDescription = "Start Indoor Run on COROS — the rest connects automatically.",

        HistoryEmpty = "Completed runs will appear here (duration, R2 distance, and release reason).",
        LogEmpty = "No protocol events yet.",
        CopyLogLabel = "Copy",
        CopiedLogLabel = "Copied",
        OpenLogsFolderLabel = "Logs folder",

        AutostartLabel = "Start with Windows",
        LanguageLabel = "Language",
        ExitMenuLabel = "Quit TreadPod",
        ExitConfirmMessage = "Quitting rotates the BLE sensor address — you will need to re-pair it on your watch. Quit anyway?",
        ExitCancelLabel = "Cancel",
        ExitConfirmLabel = "Quit",

        TrayOpenLabel = "Open TreadPod",
        TrayExitLabel = "Quit (resets BLE address)",
        TrayTooltip = "TreadPod — KingSmith R2 → COROS bridge",

        SourceLabel = "Source",
        PcBridgeSource = "PC bridge",
        BoardSource = "Board",
        BoardSourceFormat = "Board: {0}",
        BoardHostLabel = "Board host",
        BoardApplyHost = "Apply",
        BoardInvalidHost = "Enter a hostname or IP address.",
        SourceSwitchFailed = "Could not switch the data source.",
        BoardConnecting = "connecting…",
        BoardOnline = "online",
        BoardOffline = "offline",
        BoardUnreachable = "Board unreachable",
        BoardWatchSubscribed = "subscribed",
        BoardWatchNotSubscribed = "unsubscribed",
        BoardR2NotFound = "not found",
        BoardR2Streaming = "streaming",
        BoardBeltFormat = "Belt state: {0}",
        BoardBeltRunning = "1 (running)",
        BoardBeltStopped = "0 (stopped)",
        BoardWifiFormat = "Wi-Fi RSSI: {0}",
        BoardTimeFormat = "Board time: {0}",
        BoardWatchDisconnectsFormat = "Watch disconnects: {0}",
        BoardR2DropsFormat = "R2 drops: {0} · Timeouts: {1}",
        BoardSavedTreadmillFormat = "Saved treadmill: {0}",
        BoardNoSavedTreadmill = "none",
        BoardForgetTreadmill = "Forget treadmill",
        BoardForgetting = "Forgetting…",
        BoardForgetConfirmMessage = "Forget the saved treadmill? The board will search for a treadmill on its next connection attempt.",
        BoardForgetFailed = "Could not forget the treadmill. Try again.",
        BoardKsFitReleaseLabel = "Release the treadmill for KS Fit",
        BoardKsFitReleaseFailed = "Could not update the board setting. Try again.",
        BoardExitConfirmMessage = "Quit TreadPod?",
        BoardHistoryEmpty = "No board workouts to show.",
        BoardLogEmpty = "No board log entries to show.",
        SpeedLabel = "Speed",
        SecondsUnit = "s",
        MetersUnit = "m",
        SignalUnit = "dBm",
        BoardWorkoutUptimeFormat = "Uptime {0:0.###} s",
        BoardWorkoutStepsFormat = "{0} steps",
        BoardWorkoutDropsFormat = "{0} drops, {1} without link",
        HourUnit = "h",
        HistoryCadenceFormat = "{0} spm",
        HistoryMaxSpeedFormat = "max {0}",
        BoardWorkoutWalk = "Walk",
        BoardWorkoutRun = "Run",
        BoardSessionLinkLost = "treadmill link lost",
        BoardSessionFormat = "Workout: {0}",
        BoardAutoEndFormat = "ends on its own in {0}",
        BoardEndWorkout = "End workout",
        BoardEndingWorkout = "Ending…",
        BoardEndWorkoutConfirmMessage = "End the workout now? The board saves it, and a new one starts only after the belt stops.",
        BoardEndWorkoutFailed = "Could not end the workout. Try again.",
        BoardReasonUser = "ended from the app",
        BoardReasonWatchJoined = "watch connected",
        BoardReasonWatchLeft = "watch disconnected",
        BoardReasonBeltIdle = "belt idle",
        BoardReasonR2Drop = "R2 disconnected",
        BoardReasonStatusTimeout = "R2 status timeout",
        BoardReasonReboot = "board restarted",

        ReasonWatchSaved = "watch saved",
        ReasonBeltIdle = "3 min idle",
        ReasonR2Disconnected = "R2 disconnected",
        ReasonPcSleep = "PC sleep",
        ReasonExit = "exit"
    };

    public static UiStrings Uk { get; } = new()
    {
        PinTooltip = "Закріпити поверх вікон",
        MenuTooltip = "Параметри",
        HideTooltip = "Згорнути в трей",

        TabStatus = "Стан",
        TabHistory = "Історія",
        TabLog = "Лог",

        ToastRepairHint = "Нова адреса — додай датчик на годиннику заново",
        ToastBtOffFallback = "Bluetooth на ПК вимкнено (RADIO_NOT_AVAILABLE)",

        WatchError = "помилка",
        WatchConnected = "підключено",
        WatchWaiting = "очікує",

        R2Scanning = "пошук…",
        R2Paused = "пауза",
        R2Connected = "підключено",
        R2Running = "біг (1)",
        R2Released = "відпущено",
        R2BtOff = "вимкнено",
        R2Error = "помилка",
        R2Idle = "вільна",

        PipeScanning = "пошук",
        PipeReady = "готові",
        PipeLive = "1 Гц",
        PipeKsFit = "KS Fit",
        PipeBtOff = "BT OFF",
        PipeError = "помилка",
        PipeWaiting = "готовий",

        CurrentPaceLabel = "Темп зараз",
        LowSpeedPaceNote = "на годиннику від 2.5 км/год",
        CadenceLabel = "Каденс",
        StepsLabel = "Кроки",
        TimeDistanceLabel = "Час / Дис.",

        PaceUnit = "/км",
        SpeedUnit = "км/год",
        CadenceUnit = "кр/хв",
        DistanceUnit = "км",
        MinUnit = "хв",
        TodayLabel = "Сьогодні",
        DateCultureName = "uk-UA",

        IdleScanningTitle = "Годинник готовий — шукаю R2",
        IdleScanningDescription = "Увімкни доріжку KingSmith R2 (KS Fit на телефоні має бути закритий).",
        IdleConnectedTitle = "Доріжку підключено",
        IdleConnectedDescription = "Полотно зараз стоїть. Коли почнеш біг, темп піде на COROS щосекунди.",
        IdleReleasedTitle = "Доріжку відпущено для KS Fit",
        IdleReleasedDescription = "Можеш забрати сесію в KS Fit. Наступне тренування на годиннику стартує автоматично.",
        IdleBtOffTitle = "Bluetooth на ПК вимкнено",
        IdleBtOffDescription = "Увімкни Bluetooth у Windows, щоб міст відновив роботу.",
        IdleErrorTitle = "Помилка Bluetooth-адаптера",
        IdleErrorDescription = "Перевір Bluetooth-адаптер у Диспетчері пристроїв.",
        IdleWaitingTitle = "Міст активний у фоні",
        IdleWaitingDescription = "Почни Indoor Run на COROS — далі все підхопиться автоматично.",

        HistoryEmpty = "Тут зʼявляться завершені пробіжки (час, дистанція R2 та причина відключення).",
        LogEmpty = "Подій протоколу ще немає.",
        CopyLogLabel = "Копіювати",
        CopiedLogLabel = "Скопійовано",
        OpenLogsFolderLabel = "Папка логів",

        AutostartLabel = "Автозапуск з Windows",
        LanguageLabel = "Мова",
        ExitMenuLabel = "Вийти з TreadPod",
        ExitConfirmMessage = "Перезапуск змінить BLE-адресу датчика — годинник доведеться додавати заново. Точно вийти?",
        ExitCancelLabel = "Ні",
        ExitConfirmLabel = "Вийти",

        TrayOpenLabel = "Відкрити TreadPod",
        TrayExitLabel = "Вийти (змінить BLE-адресу)",
        TrayTooltip = "TreadPod — міст KingSmith R2 → COROS",

        SourceLabel = "Джерело",
        PcBridgeSource = "Міст на ПК",
        BoardSource = "Плата",
        BoardSourceFormat = "Плата: {0}",
        BoardHostLabel = "Адреса плати",
        BoardApplyHost = "Зберегти",
        BoardInvalidHost = "Вкажи ім’я хоста або IP-адресу.",
        SourceSwitchFailed = "Не вдалося змінити джерело даних.",
        BoardConnecting = "з’єднання…",
        BoardOnline = "на зв’язку",
        BoardOffline = "офлайн",
        BoardUnreachable = "Плата недоступна",
        BoardWatchSubscribed = "підписано",
        BoardWatchNotSubscribed = "без підписки",
        BoardR2NotFound = "не знайдено",
        BoardR2Streaming = "передає дані",
        BoardBeltFormat = "Стан полотна: {0}",
        BoardBeltRunning = "1 (рухається)",
        BoardBeltStopped = "0 (стоїть)",
        BoardWifiFormat = "Сигнал Wi-Fi (RSSI): {0}",
        BoardTimeFormat = "Час плати: {0}",
        BoardWatchDisconnectsFormat = "Відключення годинника: {0}",
        BoardR2DropsFormat = "Розриви R2: {0} · Тайм-аути: {1}",
        BoardSavedTreadmillFormat = "Збережена доріжка: {0}",
        BoardNoSavedTreadmill = "немає",
        BoardForgetTreadmill = "Забути доріжку",
        BoardForgetting = "Видалення…",
        BoardForgetConfirmMessage = "Забути збережену доріжку? Під час наступної спроби підключення плата заново шукатиме доріжку.",
        BoardForgetFailed = "Не вдалося забути доріжку. Спробуй ще раз.",
        BoardKsFitReleaseLabel = "Звільняти доріжку для KS Fit",
        BoardKsFitReleaseFailed = "Не вдалося змінити налаштування плати. Спробуй ще раз.",
        BoardExitConfirmMessage = "Вийти з TreadPod?",
        BoardHistoryEmpty = "Історія тренувань плати порожня.",
        BoardLogEmpty = "Лог плати порожній.",
        SpeedLabel = "Швидкість",
        SecondsUnit = "с",
        MetersUnit = "м",
        SignalUnit = "дБм",
        BoardWorkoutUptimeFormat = "Час роботи {0:0.###} с",
        BoardWorkoutStepsFormat = "{0} кроків",
        BoardWorkoutDropsFormat = "{0} обривів, {1} без зв'язку",
        HourUnit = "год",
        HistoryCadenceFormat = "{0} кр/хв",
        HistoryMaxSpeedFormat = "макс {0}",
        BoardWorkoutWalk = "Ходьба",
        BoardWorkoutRun = "Біг",
        BoardSessionLinkLost = "немає зв'язку з доріжкою",
        BoardSessionFormat = "Тренування: {0}",
        BoardAutoEndFormat = "авто-завершення через {0}",
        BoardEndWorkout = "Завершити тренування",
        BoardEndingWorkout = "Завершення…",
        BoardEndWorkoutConfirmMessage = "Завершити тренування зараз? Плата його збереже, а нове почнеться тільки після зупинки полотна.",
        BoardEndWorkoutFailed = "Не вдалося завершити тренування. Спробуй ще раз.",
        BoardReasonUser = "завершено в застосунку",
        BoardReasonWatchJoined = "годинник підключився",
        BoardReasonWatchLeft = "годинник відключився",
        BoardReasonBeltIdle = "простій полотна",
        BoardReasonR2Drop = "доріжка відключилася",
        BoardReasonStatusTimeout = "тайм-аут стану R2",
        BoardReasonReboot = "перезавантаження плати",

        ReasonWatchSaved = "годинник зберіг",
        ReasonBeltIdle = "простій 3 хв",
        ReasonR2Disconnected = "R2 відключилась",
        ReasonPcSleep = "сон ПК",
        ReasonExit = "вихід"
    };
}
