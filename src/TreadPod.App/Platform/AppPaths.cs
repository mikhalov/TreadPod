namespace TreadPod.App.Platform;

// Velopack installs into %LocalAppData%\TreadPod, and running Setup over an existing install wipes that folder.
// User data lives in %AppData%\TreadPod instead, so settings and history survive a reinstall.
public static class AppPaths
{
    private static readonly string LegacyDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "TreadPod");

    public static string DataDir { get; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "TreadPod");

    public static string SettingsFile => Path.Combine(DataDir, "settings.json");
    public static string SessionsFile => Path.Combine(DataDir, "sessions.json");
    public static string LogsDir => Path.Combine(DataDir, "logs");

    // Copies files left by versions that kept data in the install folder; never overwrites newer data.
    public static void MigrateLegacyData()
    {
        foreach (var name in new[] { "settings.json", "sessions.json" })
        {
            try
            {
                var from = Path.Combine(LegacyDir, name);
                var to = Path.Combine(DataDir, name);
                if (File.Exists(from) && !File.Exists(to))
                {
                    Directory.CreateDirectory(DataDir);
                    File.Copy(from, to);
                }
            }
            catch
            {
                // Missing or locked legacy files only lose old data.
            }
        }
    }
}
