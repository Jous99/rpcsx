using System.IO;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace RpcsxLauncher;

public enum EntryKind
{
    System,
    Game,
    AddFolder,
}

// One tile of the home screen.
public sealed class GameEntry
{
    public EntryKind Kind { get; init; }
    public string Title { get; init; } = "";
    public string Subtitle { get; init; } = "";
    public string? Directory { get; init; }
    public string Glyph { get; init; } = "";
    public Brush TileFill { get; init; } = Brushes.Transparent;
    public ImageSource? Backdrop { get; init; }

    public bool HasGlyph => !string.IsNullOrEmpty(Glyph);

    public string ActionText => Kind switch
    {
        EntryKind.System => "Boot system software",
        EntryKind.AddFolder => "Add a game folder",
        _ => "Start",
    };

    public string ActionGlyph => Kind == EntryKind.AddFolder ? "" : "";

    static Brush Gradient(string from, string to)
    {
        var brush = new LinearGradientBrush(
            (Color)ColorConverter.ConvertFromString(from),
            (Color)ColorConverter.ConvertFromString(to),
            45);
        brush.Freeze();
        return brush;
    }

    public static GameEntry SystemSoftware(string firmwarePath) => new()
    {
        Kind = EntryKind.System,
        Title = "System Software",
        Subtitle = string.IsNullOrEmpty(firmwarePath)
            ? "Choose the firmware folder in Settings"
            : firmwarePath,
        Glyph = "",
        TileFill = Gradient("#2B6FD6", "#123A82"),
    };

    public static GameEntry AddFolder() => new()
    {
        Kind = EntryKind.AddFolder,
        Title = "Add games",
        Subtitle = "Pick a folder that holds extracted games (each with eboot.bin)",
        Glyph = "",
        TileFill = Gradient("#3A4A66", "#1C2638"),
    };

    public static GameEntry? FromDirectory(string directory)
    {
        if (!File.Exists(Path.Combine(directory, "eboot.bin")))
        {
            return null;
        }

        var sceSys = Path.Combine(directory, "sce_sys");
        var sfo = ParamSfo.Read(Path.Combine(sceSys, "param.sfo"));

        var title = sfo.TryGetValue("TITLE", out var t) ? t as string : null;
        var titleId = sfo.TryGetValue("TITLE_ID", out var id) ? id as string : null;
        var version = sfo.TryGetValue("APP_VER", out var v) ? v as string : null;

        var details = new List<string>();
        if (!string.IsNullOrEmpty(titleId))
        {
            details.Add(titleId);
        }
        if (!string.IsNullOrEmpty(version))
        {
            details.Add("v" + version);
        }
        if (details.Count == 0)
        {
            details.Add(directory);
        }

        var icon = LoadImage(Path.Combine(sceSys, "icon0.png"), 512);
        var backdrop = LoadImage(Path.Combine(sceSys, "pic1.png"), 1920)
                       ?? LoadImage(Path.Combine(sceSys, "pic0.png"), 1920);

        Brush fill;
        if (icon != null)
        {
            var imageBrush = new ImageBrush(icon) { Stretch = Stretch.UniformToFill };
            imageBrush.Freeze();
            fill = imageBrush;
        }
        else
        {
            fill = Gradient("#4B5D7E", "#202B40");
        }

        return new GameEntry
        {
            Kind = EntryKind.Game,
            Title = string.IsNullOrWhiteSpace(title) ? Path.GetFileName(directory) : title,
            Subtitle = string.Join("  ·  ", details),
            Directory = directory,
            Glyph = icon == null ? "" : "",
            TileFill = fill,
            Backdrop = backdrop,
        };
    }

    // Loads without keeping the file open, so games can be moved while the
    // launcher runs.
    static ImageSource? LoadImage(string path, int decodeWidth)
    {
        if (!File.Exists(path))
        {
            return null;
        }

        try
        {
            var image = new BitmapImage();
            image.BeginInit();
            image.CacheOption = BitmapCacheOption.OnLoad;
            image.DecodePixelWidth = decodeWidth;
            image.UriSource = new Uri(path);
            image.EndInit();
            image.Freeze();
            return image;
        }
        catch (Exception e) when (e is IOException or NotSupportedException or UriFormatException)
        {
            return null;
        }
    }
}
