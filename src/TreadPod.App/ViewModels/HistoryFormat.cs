using System.Globalization;
using TreadPod.App.Localization;

namespace TreadPod.App.ViewModels;

// History card numbers: whole metres and seconds are the smallest units, and a larger unit takes over
// once there is at least one whole of it (1000 m -> 1 km, 61 s -> 1 min 1 s, 61 min -> 1 h 1 min).
public static class HistoryFormat
{
    public static string Duration(double seconds, UiStrings text)
    {
        var total = (long)Math.Round(Math.Max(0, seconds), MidpointRounding.AwayFromZero);
        if (total < 60)
        {
            return $"{total} {text.SecondsUnit}";
        }

        if (total < 3600)
        {
            var (min, sec) = (total / 60, total % 60);
            return sec == 0 ? $"{min} {text.MinUnit}" : $"{min} {text.MinUnit} {sec} {text.SecondsUnit}";
        }

        // Past an hour seconds are dropped, so round to whole minutes.
        var minutes = (long)Math.Round(total / 60.0, MidpointRounding.AwayFromZero);
        var (h, m) = (minutes / 60, minutes % 60);
        return m == 0 ? $"{h} {text.HourUnit}" : $"{h} {text.HourUnit} {m} {text.MinUnit}";
    }

    public static string Distance(double meters, UiStrings text, CultureInfo culture)
    {
        var whole = (long)Math.Round(Math.Max(0, meters), MidpointRounding.AwayFromZero);
        return whole < 1000
            ? $"{whole} {text.MetersUnit}"
            : $"{(whole / 1000.0).ToString("0.##", culture)} {text.DistanceUnit}";
    }

    // Minutes per km; null when there is no speed to turn into a pace.
    public static string? Pace(double kmh, UiStrings text)
    {
        if (kmh <= 0)
        {
            return null;
        }

        var secPerKm = (long)Math.Round(3600.0 / kmh, MidpointRounding.AwayFromZero);
        return string.Create(CultureInfo.InvariantCulture, $"{secPerKm / 60}:{secPerKm % 60:00} {text.PaceUnit}");
    }

    public static string Speed(double kmh, UiStrings text, CultureInfo culture) =>
        $"{kmh.ToString("0.#", culture)} {text.SpeedUnit}";
}
