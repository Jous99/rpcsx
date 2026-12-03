using System.IO;

namespace RpcsxLauncher;

static class GameLibrary
{
    // A game folder may be a game itself, hold games, or hold folders of
    // games (for example CUSA00001\CUSA00001-app).
    public static List<GameEntry> Scan(IEnumerable<string> folders)
    {
        var games = new List<GameEntry>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void TryAdd(string directory)
        {
            if (seen.Add(Path.GetFullPath(directory)) && GameEntry.FromDirectory(directory) is { } game)
            {
                games.Add(game);
            }
        }

        foreach (var folder in folders)
        {
            if (!Directory.Exists(folder))
            {
                continue;
            }

            TryAdd(folder);
            foreach (var child in SafeSubdirectories(folder))
            {
                TryAdd(child);
                foreach (var grandChild in SafeSubdirectories(child))
                {
                    TryAdd(grandChild);
                }
            }
        }

        games.Sort((a, b) => string.Compare(a.Title, b.Title, StringComparison.CurrentCultureIgnoreCase));
        return games;
    }

    static IEnumerable<string> SafeSubdirectories(string folder)
    {
        try
        {
            return Directory.GetDirectories(folder);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return Array.Empty<string>();
        }
    }
}
