using System.Net;
using System.Net.Sockets;

namespace TreadPod.App.Platform;

// Windows resolves "treadpod.local" over mDNS in ~3 s, as long as the board's 3 s request timeout,
// and the board closes every connection, so each poll would resolve again and time out.
// The resolved address is kept until a connect to it fails.
public static class BoardHttpHandler
{
    private static readonly TimeSpan ResolveTimeout = TimeSpan.FromSeconds(10);

    public static SocketsHttpHandler Create()
    {
        var cache = new Dictionary<string, IPAddress[]>(StringComparer.OrdinalIgnoreCase);
        var gate = new object();

        return new SocketsHttpHandler
        {
            AllowAutoRedirect = false,
            UseProxy = false,
            ConnectCallback = async (context, token) =>
            {
                var host = context.DnsEndPoint.Host;
                var port = context.DnsEndPoint.Port;
                IPAddress[]? addresses;
                lock (gate)
                {
                    cache.TryGetValue(host, out addresses);
                }

                if (addresses is null)
                {
                    if (IPAddress.TryParse(host, out var literal))
                    {
                        addresses = [literal];
                    }
                    else
                    {
                        // Not tied to the request token: a slow mDNS answer still fills the cache.
                        using var resolve = new CancellationTokenSource(ResolveTimeout);
                        addresses = (await Dns.GetHostAddressesAsync(host, resolve.Token).ConfigureAwait(false))
                            .OrderBy(a => a.AddressFamily == AddressFamily.InterNetwork ? 0 : 1)
                            .ToArray();
                    }

                    lock (gate)
                    {
                        cache[host] = addresses;
                    }
                }

                var socket = new Socket(SocketType.Stream, ProtocolType.Tcp) { NoDelay = true };
                try
                {
                    await socket.ConnectAsync(addresses, port, token).ConfigureAwait(false);
                    return new NetworkStream(socket, ownsSocket: true);
                }
                catch
                {
                    socket.Dispose();
                    if (!token.IsCancellationRequested)
                    {
                        lock (gate)
                        {
                            cache.Remove(host);
                        }
                    }
                    throw;
                }
            }
        };
    }
}
