using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using Microsoft.Win32;

namespace RpcsxLauncher;

public partial class MainWindow : Window
{
    const int kMaxLogChars = 400_000;

    LauncherSettings settings = LauncherSettings.Load();
    readonly Gamepad gamepad = new();
    readonly DispatcherTimer clockTimer = new() { Interval = TimeSpan.FromSeconds(1) };
    readonly DispatcherTimer logTimer = new() { Interval = TimeSpan.FromMilliseconds(100) };
    readonly ConcurrentQueue<string> pendingLog = new();
    readonly List<System.Windows.Shapes.Path> waves = new();

    Process? emulator;
    bool backdropAOnTop;
    bool scanning;

    public MainWindow()
    {
        InitializeComponent();

        clockTimer.Tick += (_, _) => UpdateClock();
        logTimer.Tick += (_, _) => FlushLog();
        gamepad.Pressed += OnPadButton;

        Loaded += (_, _) =>
        {
            UpdateClock();
            clockTimer.Start();
            gamepad.Start();
            CreateWaves();
            _ = RescanAsync();

            if (!File.Exists(settings.RpcsxPath) || !Directory.Exists(settings.FirmwarePath))
            {
                OpenSettings();
            }
        };
        WaveLayer.SizeChanged += (_, _) => RestartWaves();
        Closing += (_, _) => StopEmulator();
    }

    // ---- Home screen -------------------------------------------------------

    async Task RescanAsync()
    {
        if (scanning)
        {
            return;
        }
        scanning = true;
        LibraryCount.Text = "Scanning…";

        var folders = settings.GameFolders.ToList();
        var games = await Task.Run(() => GameLibrary.Scan(folders));

        var previous = (Tiles.SelectedItem as GameEntry)?.Directory;
        var entries = new List<GameEntry> { GameEntry.SystemSoftware(settings.FirmwarePath) };
        entries.AddRange(games);
        entries.Add(GameEntry.AddFolder());

        Tiles.ItemsSource = entries;
        var selected = entries.FindIndex(e => e.Directory != null && e.Directory == previous);
        Tiles.SelectedIndex = selected >= 0 ? selected : (games.Count > 0 ? 1 : 0);
        FocusSelectedTile();

        LibraryCount.Text = games.Count == 1 ? "1 game" : $"{games.Count} games";
        scanning = false;
    }

    void FocusSelectedTile()
    {
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
        {
            if (Tiles.SelectedItem == null)
            {
                return;
            }
            Tiles.ScrollIntoView(Tiles.SelectedItem);
            if (Tiles.ItemContainerGenerator.ContainerFromItem(Tiles.SelectedItem) is ListBoxItem item)
            {
                item.Focus();
            }
        });
    }

    void OnSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (Tiles.SelectedItem is not GameEntry entry)
        {
            return;
        }

        InfoTitle.Text = entry.Title;
        InfoSubtitle.Text = entry.Subtitle;
        ActionText.Text = entry.ActionText;
        ActionGlyph.Text = entry.ActionGlyph;
        FolderButton.Visibility = entry.Directory != null ? Visibility.Visible : Visibility.Collapsed;
        Tiles.ScrollIntoView(entry);

        var fade = new DoubleAnimation(0.35, 1, TimeSpan.FromMilliseconds(260));
        Info.BeginAnimation(OpacityProperty, fade);

        ShowBackdrop(entry.Backdrop);
    }

    // Cross-fades between two image layers.
    void ShowBackdrop(ImageSource? image)
    {
        var incoming = backdropAOnTop ? BackdropB : BackdropA;
        var outgoing = backdropAOnTop ? BackdropA : BackdropB;
        backdropAOnTop = !backdropAOnTop;

        var duration = TimeSpan.FromMilliseconds(450);
        incoming.Source = image;
        Panel.SetZIndex(incoming, 1);
        Panel.SetZIndex(outgoing, 0);
        incoming.BeginAnimation(OpacityProperty, new DoubleAnimation(image == null ? 0 : 0.55, duration));
        outgoing.BeginAnimation(OpacityProperty, new DoubleAnimation(0, duration));
    }

    void OnTileDoubleClick(object sender, MouseButtonEventArgs e) => Activate(Tiles.SelectedItem as GameEntry);

    void OnActionClick(object sender, RoutedEventArgs e) => Activate(Tiles.SelectedItem as GameEntry);

    void Activate(GameEntry? entry)
    {
        switch (entry?.Kind)
        {
            case EntryKind.AddFolder:
                AddGameFolder();
                break;
            case EntryKind.System:
            case EntryKind.Game:
                Launch(entry);
                break;
        }
    }

    void AddGameFolder()
    {
        var dialog = new OpenFolderDialog { Title = "Folder with games" };
        if (dialog.ShowDialog(this) != true)
        {
            return;
        }
        if (!settings.GameFolders.Contains(dialog.FolderName, StringComparer.OrdinalIgnoreCase))
        {
            settings.GameFolders.Add(dialog.FolderName);
            settings.Save();
        }
        _ = RescanAsync();
    }

    void OnOpenFolderClick(object sender, RoutedEventArgs e)
    {
        if (Tiles.SelectedItem is GameEntry { Directory: { } directory } && Directory.Exists(directory))
        {
            Process.Start(new ProcessStartInfo("explorer.exe", $"\"{directory}\"") { UseShellExecute = true });
        }
    }

    void OnRescanClick(object sender, RoutedEventArgs e) => _ = RescanAsync();

    void UpdateClock() => Clock.Text = DateTime.Now.ToString("t");

    // ---- Waves -------------------------------------------------------------

    void CreateWaves()
    {
        (double amplitude, double baseline, double opacity, double seconds, bool reverse)[] specs =
        {
            (0.07, 0.62, 0.10, 46, false),
            (0.05, 0.68, 0.07, 63, true),
            (0.09, 0.74, 0.05, 85, false),
        };

        foreach (var spec in specs)
        {
            var fill = new LinearGradientBrush(
                Color.FromArgb((byte)(255 * spec.opacity), 255, 255, 255),
                Color.FromArgb(0, 255, 255, 255), 90);
            var stroke = new SolidColorBrush(Color.FromArgb((byte)(255 * spec.opacity * 2.4), 200, 225, 255));
            var path = new System.Windows.Shapes.Path
            {
                Fill = fill,
                Stroke = stroke,
                StrokeThickness = 1.2,
                Stretch = Stretch.None,
                HorizontalAlignment = HorizontalAlignment.Left,
                VerticalAlignment = VerticalAlignment.Top,
                RenderTransform = new TranslateTransform(),
                Tag = spec,
            };
            waves.Add(path);
            WaveLayer.Children.Add(path);
        }
        RestartWaves();
    }

    // Each wave is two periods wide and slides by one period, so it loops
    // without a seam.
    void RestartWaves()
    {
        var width = WaveLayer.ActualWidth;
        var height = WaveLayer.ActualHeight;
        if (width <= 0 || height <= 0)
        {
            return;
        }

        foreach (var path in waves)
        {
            var (amplitude, baseline, _, seconds, reverse) =
                ((double, double, double, double, bool))path.Tag;

            var geometry = new StreamGeometry();
            using (var context = geometry.Open())
            {
                const int steps = 160;
                context.BeginFigure(new Point(0, height), true, true);
                for (var i = 0; i <= steps; ++i)
                {
                    var x = 2 * width * i / steps;
                    var phase = 4 * Math.PI * i / steps;
                    var y = height * (baseline + amplitude * Math.Sin(phase) +
                                      amplitude * 0.35 * Math.Sin(2 * phase + 1.3));
                    context.LineTo(new Point(x, y), true, true);
                }
                context.LineTo(new Point(2 * width, height), false, true);
            }
            geometry.Freeze();
            path.Data = geometry;

            var animation = new DoubleAnimation(reverse ? -width : 0, reverse ? 0 : -width,
                TimeSpan.FromSeconds(seconds)) { RepeatBehavior = RepeatBehavior.Forever };
            ((TranslateTransform)path.RenderTransform).BeginAnimation(TranslateTransform.XProperty, animation);
        }
    }

    // ---- Input -------------------------------------------------------------

    bool SettingsOpen => SettingsOverlay.Visibility == Visibility.Visible;
    bool RunOpen => RunOverlay.Visibility == Visibility.Visible;

    void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            GoBack();
            e.Handled = true;
            return;
        }

        if (SettingsOpen || RunOpen)
        {
            return;
        }

        switch (e.Key)
        {
            case Key.Enter:
            case Key.Space:
                Activate(Tiles.SelectedItem as GameEntry);
                e.Handled = true;
                break;
            case Key.S:
                OpenSettings();
                e.Handled = true;
                break;
            case Key.F5:
                _ = RescanAsync();
                e.Handled = true;
                break;
            case Key.Left:
                MoveSelection(-1);
                e.Handled = true;
                break;
            case Key.Right:
                MoveSelection(1);
                e.Handled = true;
                break;
            case Key.Home:
                Tiles.SelectedIndex = 0;
                e.Handled = true;
                break;
            case Key.End:
                Tiles.SelectedIndex = Tiles.Items.Count - 1;
                e.Handled = true;
                break;
        }
    }

    void OnPadButton(PadButton button)
    {
        if (!IsActive)
        {
            return;
        }

        switch (button)
        {
            case PadButton.Back:
                GoBack();
                return;
            case PadButton.Settings when !SettingsOpen && !RunOpen:
                OpenSettings();
                return;
        }

        if (SettingsOpen || RunOpen)
        {
            if (button == PadButton.Confirm && Keyboard.FocusedElement is Button focused)
            {
                focused.RaiseEvent(new RoutedEventArgs(System.Windows.Controls.Primitives.ButtonBase.ClickEvent));
            }
            else if (button is PadButton.Down or PadButton.Right)
            {
                (Keyboard.FocusedElement as UIElement)?.MoveFocus(new TraversalRequest(FocusNavigationDirection.Next));
            }
            else if (button is PadButton.Up or PadButton.Left)
            {
                (Keyboard.FocusedElement as UIElement)?.MoveFocus(new TraversalRequest(FocusNavigationDirection.Previous));
            }
            return;
        }

        switch (button)
        {
            case PadButton.Left:
                MoveSelection(-1);
                break;
            case PadButton.Right:
                MoveSelection(1);
                break;
            case PadButton.Confirm:
                Activate(Tiles.SelectedItem as GameEntry);
                break;
        }
    }

    void MoveSelection(int delta)
    {
        var index = Math.Clamp(Tiles.SelectedIndex + delta, 0, Tiles.Items.Count - 1);
        if (index != Tiles.SelectedIndex)
        {
            Tiles.SelectedIndex = index;
            FocusSelectedTile();
        }
    }

    void GoBack()
    {
        if (SettingsOpen)
        {
            CloseSettings();
        }
        else if (RunOpen && (emulator == null || emulator.HasExited))
        {
            CloseRun();
        }
    }

    // ---- Window buttons ----------------------------------------------------

    void OnMinimizeClick(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;

    void OnMaximizeClick(object sender, RoutedEventArgs e) =>
        WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;

    void OnCloseClick(object sender, RoutedEventArgs e) => Close();

    // ---- Settings ----------------------------------------------------------

    void OnSettingsClick(object sender, RoutedEventArgs e) => OpenSettings();

    void OpenSettings()
    {
        RpcsxPathBox.Text = settings.RpcsxPath;
        FirmwarePathBox.Text = settings.FirmwarePath;
        FolderListBox.ItemsSource = settings.GameFolders.ToList();
        ExtraArgumentsBox.Text = settings.ExtraArguments;
        SettingsOverlay.Visibility = Visibility.Visible;
        FadeIn(SettingsOverlay);
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => RpcsxPathBox.Focus());
    }

    void CloseSettings()
    {
        SettingsOverlay.Visibility = Visibility.Collapsed;
        FocusSelectedTile();
    }

    void OnSettingsCancelClick(object sender, RoutedEventArgs e) => CloseSettings();

    void OnSettingsSaveClick(object sender, RoutedEventArgs e)
    {
        settings.RpcsxPath = RpcsxPathBox.Text.Trim().Trim('"');
        settings.FirmwarePath = FirmwarePathBox.Text.Trim().Trim('"');
        settings.GameFolders = ((IEnumerable<string>)FolderListBox.ItemsSource).ToList();
        settings.ExtraArguments = ExtraArgumentsBox.Text.Trim();
        settings.Save();
        CloseSettings();
        _ = RescanAsync();
    }

    void OnBrowseRpcsxClick(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Filter = "rpcsx.exe|rpcsx.exe|Programs (*.exe)|*.exe" };
        if (File.Exists(RpcsxPathBox.Text))
        {
            dialog.InitialDirectory = Path.GetDirectoryName(RpcsxPathBox.Text);
        }
        if (dialog.ShowDialog(this) == true)
        {
            RpcsxPathBox.Text = dialog.FileName;
        }
    }

    void OnBrowseFirmwareClick(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFolderDialog { Title = "PS4 firmware folder" };
        if (Directory.Exists(FirmwarePathBox.Text))
        {
            dialog.InitialDirectory = FirmwarePathBox.Text;
        }
        if (dialog.ShowDialog(this) == true)
        {
            FirmwarePathBox.Text = dialog.FolderName;
        }
    }

    void OnAddFolderClick(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFolderDialog { Title = "Folder with games" };
        if (dialog.ShowDialog(this) != true)
        {
            return;
        }
        var folders = ((IEnumerable<string>)FolderListBox.ItemsSource).ToList();
        if (!folders.Contains(dialog.FolderName, StringComparer.OrdinalIgnoreCase))
        {
            folders.Add(dialog.FolderName);
        }
        FolderListBox.ItemsSource = folders;
    }

    void OnRemoveFolderClick(object sender, RoutedEventArgs e)
    {
        if (FolderListBox.SelectedItem is string folder)
        {
            FolderListBox.ItemsSource = ((IEnumerable<string>)FolderListBox.ItemsSource)
                .Where(f => f != folder).ToList();
        }
    }

    static void FadeIn(UIElement element) =>
        element.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(180)));

    // ---- Running the emulator ----------------------------------------------

    void Launch(GameEntry entry)
    {
        if (emulator is { HasExited: false })
        {
            ShowRun();
            return;
        }

        if (!File.Exists(settings.RpcsxPath))
        {
            MessageBox.Show(this, "Choose rpcsx.exe in Settings first.", "RPCSX Launcher");
            OpenSettings();
            return;
        }
        if (!Directory.Exists(settings.FirmwarePath))
        {
            MessageBox.Show(this, "Choose the PS4 firmware folder in Settings first.", "RPCSX Launcher");
            OpenSettings();
            return;
        }

        var start = new ProcessStartInfo(settings.RpcsxPath)
        {
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            CreateNoWindow = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
            WorkingDirectory = Path.GetDirectoryName(settings.RpcsxPath)!,
        };
        start.ArgumentList.Add("--fw");
        start.ArgumentList.Add(settings.FirmwarePath);
        foreach (var argument in settings.SplitExtraArguments())
        {
            start.ArgumentList.Add(argument);
        }
        if (entry.Kind == EntryKind.Game && entry.Directory != null)
        {
            start.ArgumentList.Add(entry.Directory);
        }

        LogBox.Clear();
        pendingLog.Clear();
        pendingLog.Enqueue("> " + start.FileName + " " +
                           string.Join(" ", start.ArgumentList.Select(a => a.Contains(' ') ? $"\"{a}\"" : a)));
        RunTitle.Text = entry.Title;

        var process = new Process { StartInfo = start, EnableRaisingEvents = true };
        process.OutputDataReceived += (_, e) => { if (e.Data != null) pendingLog.Enqueue(e.Data); };
        process.ErrorDataReceived += (_, e) => { if (e.Data != null) pendingLog.Enqueue(e.Data); };
        process.Exited += (_, _) => Dispatcher.BeginInvoke(() => OnEmulatorExited(process));

        try
        {
            process.Start();
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            MessageBox.Show(this, "Could not start rpcsx.exe: " + e.Message, "RPCSX Launcher");
            return;
        }

        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        emulator = process;

        RunStatus.Text = $"Running  ·  process {process.Id}";
        StopButton.IsEnabled = true;
        ShowRun();
        logTimer.Start();
    }

    void ShowRun()
    {
        RunOverlay.Visibility = Visibility.Visible;
        FadeIn(RunOverlay);
        StopButton.Focus();
    }

    void CloseRun()
    {
        RunOverlay.Visibility = Visibility.Collapsed;
        FocusSelectedTile();
    }

    void OnEmulatorExited(Process process)
    {
        FlushLog();
        logTimer.Stop();
        RunStatus.Text = $"Stopped  ·  exit code {process.ExitCode}";
        StopButton.IsEnabled = false;
        CloseRunButton.Focus();
    }

    void FlushLog()
    {
        if (pendingLog.IsEmpty)
        {
            return;
        }

        var text = new StringBuilder();
        while (pendingLog.TryDequeue(out var line))
        {
            text.Append(line).Append('\n');
        }

        var atEnd = LogBox.VerticalOffset + LogBox.ViewportHeight >= LogBox.ExtentHeight - 4;
        LogBox.AppendText(text.ToString());
        if (LogBox.Text.Length > kMaxLogChars)
        {
            LogBox.Text = LogBox.Text[^(kMaxLogChars / 2)..];
        }
        if (atEnd)
        {
            LogBox.ScrollToEnd();
        }
    }

    void OnStopClick(object sender, RoutedEventArgs e) => StopEmulator();

    void OnCloseRunClick(object sender, RoutedEventArgs e)
    {
        StopEmulator();
        CloseRun();
    }

    void StopEmulator()
    {
        try
        {
            if (emulator is { HasExited: false })
            {
                emulator.Kill(entireProcessTree: true);
            }
        }
        catch (InvalidOperationException)
        {
        }
    }
}
