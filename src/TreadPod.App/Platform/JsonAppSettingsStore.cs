using System.Globalization;
using System.Text.Json;
using TreadPod.App.Localization;

namespace TreadPod.App.Platform;

public enum SourceMode
{
    PcBridge,
    Board
}

public sealed record SourceSettings(SourceMode Mode, string BoardHost)
{
    public static SourceSettings Default { get; } = new(SourceMode.PcBridge, "treadpod.local");

    public Uri? BoardAddress => Uri.CheckHostName(BoardHost) == UriHostNameType.Unknown
        ? null
        : new UriBuilder(Uri.UriSchemeHttp, BoardHost).Uri;
}

public interface IAppSettingsStore
{
    AppLanguage? LoadLanguage();
    void SaveLanguage(AppLanguage language);
    SourceSettings LoadSource();
    void SaveSource(SourceSettings source);
}

public sealed class JsonAppSettingsStore : IAppSettingsStore
{
    private sealed class AppSettingsModel
    {
        public string? Language { get; set; }
        public string? Source { get; set; }
        public string? BoardHost { get; set; }
    }

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private readonly string _filePath;

    public JsonAppSettingsStore(string? filePath = null)
    {
        _filePath = filePath ?? Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "TreadPod",
            "settings.json");
    }

    public static AppLanguage DetectDefaultLanguage() =>
        CultureInfo.CurrentUICulture.TwoLetterISOLanguageName.Equals("uk", StringComparison.OrdinalIgnoreCase)
            ? AppLanguage.Uk
            : AppLanguage.En;

    public AppLanguage? LoadLanguage() => Read().Language?.ToLowerInvariant() switch
    {
        "uk" => AppLanguage.Uk,
        "en" => AppLanguage.En,
        _ => null
    };

    public void SaveLanguage(AppLanguage language)
    {
        var model = Read();
        model.Language = language == AppLanguage.Uk ? "uk" : "en";
        Write(model);
    }

    public SourceSettings LoadSource()
    {
        var model = Read();
        var mode = string.Equals(model.Source, "board", StringComparison.OrdinalIgnoreCase)
            ? SourceMode.Board
            : SourceMode.PcBridge;
        var source = new SourceSettings(mode, model.BoardHost?.Trim() ?? SourceSettings.Default.BoardHost);
        return source.BoardAddress is null ? source with { BoardHost = SourceSettings.Default.BoardHost } : source;
    }

    public void SaveSource(SourceSettings source)
    {
        var model = Read();
        model.Source = source.Mode == SourceMode.Board ? "board" : "pc-bridge";
        model.BoardHost = source.BoardHost;
        Write(model);
    }

    private AppSettingsModel Read()
    {
        try
        {
            return File.Exists(_filePath)
                ? JsonSerializer.Deserialize<AppSettingsModel>(File.ReadAllText(_filePath), JsonOptions) ?? new()
                : new();
        }
        catch
        {
            return new();
        }
    }

    private void Write(AppSettingsModel model)
    {
        try
        {
            var dir = Path.GetDirectoryName(_filePath);
            if (!string.IsNullOrWhiteSpace(dir))
            {
                Directory.CreateDirectory(dir);
            }

            var pendingPath = _filePath + ".tmp";
            File.WriteAllText(pendingPath, JsonSerializer.Serialize(model, JsonOptions));
            File.Move(pendingPath, _filePath, overwrite: true);
        }
        catch
        {
            // Ignore transient settings write failures.
        }
    }
}
