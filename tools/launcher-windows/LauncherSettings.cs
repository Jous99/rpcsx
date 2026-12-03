using System.IO;
using System.Text;
using System.Text.Json;

namespace RpcsxLauncher;

// Persisted in %APPDATA%\rpcsx-launcher\settings.json.
public sealed class LauncherSettings
{
    public string RpcsxPath { get; set; } = "";
    public string FirmwarePath { get; set; } = "";
    public List<string> GameFolders { get; set; } = new();
    public string ExtraArguments { get; set; } = "";

    static string FilePath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "rpcsx-launcher", "settings.json");

    static readonly JsonSerializerOptions kJsonOptions = new() { WriteIndented = true };

    public static LauncherSettings Load()
    {
        LauncherSettings? settings = null;
        try
        {
            if (File.Exists(FilePath))
            {
                settings = JsonSerializer.Deserialize<LauncherSettings>(File.ReadAllText(FilePath));
            }
        }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException)
        {
            settings = null;
        }

        settings ??= new LauncherSettings();
        if (string.IsNullOrEmpty(settings.RpcsxPath))
        {
            settings.RpcsxPath = FindRpcsx() ?? "";
        }
        return settings;
    }

    public void Save()
    {
        Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
        File.WriteAllText(FilePath, JsonSerializer.Serialize(this, kJsonOptions));
    }

    // rpcsx.exe next to the launcher, or the repository's build-windows\bin
    // when the launcher runs from its own build folder.
    static string? FindRpcsx()
    {
        var directory = new DirectoryInfo(AppContext.BaseDirectory);
        while (directory != null)
        {
            foreach (var candidate in new[]
                     {
                         Path.Combine(directory.FullName, "rpcsx.exe"),
                         Path.Combine(directory.FullName, "build-windows", "bin", "rpcsx.exe"),
                     })
            {
                if (File.Exists(candidate))
                {
                    return candidate;
                }
            }
            directory = directory.Parent;
        }
        return null;
    }

    // Splits ExtraArguments like a command line: spaces separate arguments,
    // double quotes group them.
    public IEnumerable<string> SplitExtraArguments()
    {
        var current = new StringBuilder();
        var quoted = false;
        var any = false;
        foreach (var c in ExtraArguments)
        {
            if (c == '"')
            {
                quoted = !quoted;
                any = true;
            }
            else if (char.IsWhiteSpace(c) && !quoted)
            {
                if (any)
                {
                    yield return current.ToString();
                    current.Clear();
                    any = false;
                }
            }
            else
            {
                current.Append(c);
                any = true;
            }
        }
        if (any)
        {
            yield return current.ToString();
        }
    }
}
