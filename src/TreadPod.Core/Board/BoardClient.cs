using System.Text.Json;

namespace TreadPod.Core.Board;

public sealed class BoardClient(HttpClient http, Uri address)
{
    private const int UnreachableThreshold = 5;
    private static readonly TimeSpan RequestTimeout = TimeSpan.FromSeconds(3);
    private static readonly TimeSpan BulkTimeout = TimeSpan.FromSeconds(10);
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.SnakeCaseLower
    };

    private int _statusFailures;

    public BoardStatus? LastStatus { get; private set; }
    public int ConsecutiveStatusFailures => _statusFailures;
    public string? LastError { get; private set; }
    public bool IsUnreachable => _statusFailures >= UnreachableThreshold;

    public async Task<bool> PollStatusAsync(CancellationToken cancellationToken = default)
    {
        var status = await GetJsonAsync<BoardStatus>("/status", RequestTimeout, cancellationToken).ConfigureAwait(false);
        if (status is null)
        {
            _statusFailures = Math.Min(_statusFailures + 1, UnreachableThreshold);
            return false;
        }

        LastStatus = status;
        _statusFailures = 0;
        return true;
    }

    public async Task<IReadOnlyList<BoardWorkout>?> GetWorkoutsAsync(CancellationToken cancellationToken = default)
    {
        var workouts = await GetJsonAsync<BoardWorkout?[]>("/workouts", BulkTimeout, cancellationToken).ConfigureAwait(false);
        // The firmware sends newest first, including workouts recorded without a wall clock.
        return workouts?.OfType<BoardWorkout>().ToArray();
    }

    public Task<BoardTreadmill?> GetTreadmillAsync(CancellationToken cancellationToken = default) =>
        GetJsonAsync<BoardTreadmill>("/treadmill", RequestTimeout, cancellationToken);

    public async Task<string[]?> GetLogAsync(CancellationToken cancellationToken = default)
    {
        var body = await SendAsync(HttpMethod.Get, "/log?lines=200", BulkTimeout, cancellationToken).ConfigureAwait(false);
        return body?.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
    }

    public async Task<bool> ForgetTreadmillAsync(CancellationToken cancellationToken = default) =>
        await SendAsync(HttpMethod.Post, "/treadmill/forget", RequestTimeout, cancellationToken).ConfigureAwait(false) is not null;

    // 409 when no workout is open: the board ended it already, so the result is false.
    public async Task<bool> EndWorkoutAsync(CancellationToken cancellationToken = default) =>
        await SendAsync(HttpMethod.Post, "/workout/end", RequestTimeout, cancellationToken).ConfigureAwait(false) is not null;

    public async Task<bool> SetKsFitReleaseAsync(bool enabled, CancellationToken cancellationToken = default) =>
        await SendAsync(HttpMethod.Post, enabled ? "/settings?ksfit_release=1" : "/settings?ksfit_release=0",
            RequestTimeout, cancellationToken).ConfigureAwait(false) is not null;

    private async Task<T?> GetJsonAsync<T>(string path, TimeSpan requestTimeout, CancellationToken cancellationToken) where T : class
    {
        var body = await SendAsync(HttpMethod.Get, path, requestTimeout, cancellationToken).ConfigureAwait(false);
        if (body is null)
        {
            return null;
        }

        try
        {
            return JsonSerializer.Deserialize<T>(body, JsonOptions);
        }
        catch (JsonException ex)
        {
            LastError = $"{path}: json ({ex.Message})";
            return null;
        }
    }

    private async Task<string?> SendAsync(HttpMethod method, string path, TimeSpan requestTimeout, CancellationToken cancellationToken)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(requestTimeout);
        using var request = new HttpRequestMessage(method, new Uri(address, path));
        try
        {
            using var response = await http.SendAsync(request, timeout.Token).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode)
            {
                LastError = $"{path}: http_{(int)response.StatusCode}";
                return null;
            }

            var body = await response.Content.ReadAsStringAsync(timeout.Token).ConfigureAwait(false);
            LastError = null;
            return body;
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            LastError = $"{path}: timeout";
            return null;
        }
        catch (HttpRequestException ex)
        {
            LastError = $"{path}: network ({ex.Message})";
            return null;
        }
    }
}
