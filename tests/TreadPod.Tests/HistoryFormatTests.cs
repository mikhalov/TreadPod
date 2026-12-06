using Xunit;
using System.Globalization;
using TreadPod.App.Localization;
using TreadPod.App.ViewModels;

namespace TreadPod.Tests;

public sealed class HistoryFormatTests
{
    private static readonly CultureInfo Uk = CultureInfo.GetCultureInfo("uk-UA");

    [Theory]
    [InlineData(0.4, "0 с")]
    [InlineData(59.4, "59 с")]
    [InlineData(59.6, "1 хв")]
    [InlineData(61, "1 хв 1 с")]
    [InlineData(68.153, "1 хв 8 с")]
    [InlineData(3599.6, "1 год")]
    [InlineData(3660, "1 год 1 хв")]
    [InlineData(3722.288, "1 год 2 хв")]
    [InlineData(7180.165, "2 год")]
    [InlineData(7199, "2 год")]
    public void DurationUsesLargestWholeUnits(double seconds, string expected) =>
        Assert.Equal(expected, HistoryFormat.Duration(seconds, UiStrings.Uk));

    [Theory]
    [InlineData(55.32, "55 м")]
    [InlineData(999.4, "999 м")]
    [InlineData(999.6, "1 км")]
    [InlineData(1000, "1 км")]
    [InlineData(1200, "1,2 км")]
    [InlineData(7355.51, "7,36 км")]
    public void DistanceSwitchesToKilometres(double meters, string expected) =>
        Assert.Equal(expected, HistoryFormat.Distance(meters, UiStrings.Uk, Uk));

    [Fact]
    public void PaceIsMinutesPerKilometre()
    {
        Assert.Equal("8:26 /км", HistoryFormat.Pace(7.11, UiStrings.Uk));
        Assert.Equal("20:33 /km", HistoryFormat.Pace(2.92, UiStrings.En));
        Assert.Null(HistoryFormat.Pace(0, UiStrings.Uk));
        Assert.Equal("7,1 км/год", HistoryFormat.Speed(7.11, UiStrings.Uk, Uk));
        Assert.Equal("12 км/год", HistoryFormat.Speed(12.0, UiStrings.Uk, Uk));
    }
}
