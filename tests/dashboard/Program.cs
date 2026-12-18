using System.IO;
using System.Reflection;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
using System.Xml.Linq;
using WeChat_PC_x_GUI;

internal static class Program
{
    [STAThread]
    static void Main(string[] args)
    {
        var output = args switch
        {
            [] => null,
            ["--output", var path] => Directory.CreateDirectory(path).FullName,
            _ => throw new ArgumentException("Usage: DashboardTests [--output directory]")
        };

        int passed = 0;
        void Check(bool condition, string message)
        {
            if (!condition) throw new InvalidOperationException(message);
            passed++;
        }

        // Check the startup markup without starting the production app or its IPC.
        using var markup = typeof(Program).Assembly.GetManifestResourceStream("App.xaml")!;
        var app = XElement.Load(markup);
        Check(app.Attribute("StartupUri") == null && (string?)app.Attribute("ShutdownMode") == "OnExplicitShutdown",
            "WPF must not open a panel automatically or exit while in the tray");
        var inTray = typeof(App).GetMethod("StartInTray", BindingFlags.Static | BindingFlags.NonPublic)
            ?.CreateDelegate<Func<string[], bool>>() ?? throw new MissingMethodException("StartInTray");
        Check(inTray(["--minimized"]), "Login starts in tray");
        Check(inTray(["--other", "--MINIMIZED"]), "Tray argument is case insensitive");
        Check(!inTray([]), "Manual launch opens the panel");
        Check(!inTray(["--minimized-extra"]), "Only the exact tray argument is accepted");

        // Only the preview constructor skips IPC, timers and local configuration.
        _ = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
        const BindingFlags flags = BindingFlags.NonPublic | BindingFlags.Instance;
        var type = typeof(MainWindow);
        var preview = type.GetConstructor(flags, null, [typeof(bool)], null)
            ?? throw new MissingMethodException("Offline preview constructor required");
        var window = (MainWindow)preview.Invoke([true]);
        var root = (FrameworkElement)window.Content;
        Action<T> Bind<T>(string name) => type.GetMethod(name, flags, null, [typeof(T)], null)
            ?.CreateDelegate<Action<T>>(window) ?? throw new MissingMethodException(type.FullName, name);
        var status = Bind<JsonNode?>("ApplyStatus");
        var sessions = Bind<JsonObject>("ApplySessions");
        var theme = Bind<bool>("SetTheme");
        var dotPreview = Bind<bool>("SetDotPreview");
        var dotVisible = type.GetProperty("ShouldShowCornerDot", flags)?.GetGetMethod(true)
            ?.CreateDelegate<Func<bool>>(window) ?? throw new MissingMemberException("ShouldShowCornerDot");
        var local = type.GetField("_localCfg", flags)?.GetValue(window) as GuiLocalConfig
            ?? throw new MissingFieldException("_localCfg");
        T Control<T>(string name) where T : FrameworkElement =>
            window.FindName(name) as T ?? throw new InvalidOperationException($"Missing {name}");
        var list = Control<ListBox>("SessionListView");
        var search = Control<TextBox>("SearchBox");
        var save = Control<Button>("BtnSave");
        var health = Control<ItemsControl>("HealthItems");
        var storage = Control<CheckBox>("ChkHideDiskUsage");
        string StorageStatus() => health.Items.Cast<HealthCheck>().Single(c => c.Name == "聊天数据管理").Status;
        string Stat(string name) => Control<TextBlock>("Stat" + name).Text;
        SessionItemModel Row(int index) => (SessionItemModel)list.Items[index];
        void Page(string name)
        {
            Control<RadioButton>("Nav" + name).IsChecked = true;
            var page = name == "List" ? "RosterPage" : name + "Page";
            Check(Control<FrameworkElement>(page).Visibility == Visibility.Visible, $"Navigation to {name}");
        }
        void Refresh(int revision)
        {
            status(Sample.Status(revision));
            sessions(Sample.Sessions(revision));
        }
        void Layout(string name, bool compact = false)
        {
            var size = compact ? new Size(window.MinWidth, window.MinHeight) : new Size(window.Width, window.Height);
            root.Measure(size);
            root.Arrange(new Rect(size));
            root.Dispatcher.Invoke(() => { }, DispatcherPriority.ApplicationIdle);
            root.UpdateLayout();
            Check(!window.IsVisible && root.RenderSize == size, $"{name} offscreen size");
            foreach (string id in new[] { "PageTitle", "BtnSave", "BtnCheck", "BtnOptions" })
            {
                var item = Control<FrameworkElement>(id);
                if (item.Visibility != Visibility.Visible || item.Parent is FrameworkElement { Visibility: Visibility.Collapsed })
                    continue;
                var rect = new Rect(item.TranslatePoint(new Point(), root), item.RenderSize);
                Check(rect.Width > 0 && rect.Height > 0 && new Rect(size).Contains(rect), $"{name} bounds of {id}");
            }

            if (output == null) return;
            var bitmap = new RenderTargetBitmap((int)size.Width, (int)size.Height, 96, 96, PixelFormats.Pbgra32);
            var background = new DrawingVisual();
            using (var dc = background.RenderOpen()) dc.DrawRectangle(window.Background, null, new Rect(size));
            bitmap.Render(background);
            bitmap.Render(root);
            var encoder = new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using var stream = File.Create(Path.Combine(output, name + ".png"));
            encoder.Save(stream);
        }

        theme(false);
        var light = ((SolidColorBrush)window.Background).Color;
        status(null);
        Layout("offline");
        Check(!window.IsVisible && new WindowInteropHelper(window).Handle == IntPtr.Zero,
            "Initializing the panel and processing events does not create a native window");
        Check(list.Items.Count == 0 && !save.IsEnabled && !Control<Button>("BtnAdd").IsEnabled, "Offline actions");
        Check(!storage.IsEnabled && storage.IsChecked == true, "Storage defaults on but is unavailable offline");
        Refresh(0);
        Layout("waiting");
        Check(list.Items.Count == 2 && Row(0).Placeholder && Row(1).Placeholder, "Waiting for sessions");
        Check(Stat("Total") == "—" && Stat("Selected") == "2" && Stat("Hidden") == "—", "Placeholder counts");
        Page("Health");
        Layout("waiting-health");
        Check(Control<Border>("HealthBadge").Tag is "Info", "Waiting for session data");
        Page("List");
        Refresh(1);
        Check(!Row(1).Placeholder && !Row(1).HasName, "Session before nickname");
        Refresh(2);
        Check(Row(1).Caption == "陈晓" && !save.IsEnabled, "Nickname update at the same row count");
        Check(Stat("Total") == "13" && Stat("Selected") == "2" && Stat("Hidden") == "2" && Stat("Unread") == "1", "Complete counts");
        Layout("list");
        Layout("list-min", true);
        search.Text = "wxid_demo_0002";
        Check(list.Items.Count == 1 && Row(0).Caption == "陈晓", "ID search");
        search.Text = "陈晓";
        Check(list.Items.Count == 1, "Name search");
        search.Text = "none_found";
        Check(list.Items.Count == 0 && Control<FrameworkElement>("EmptyState").Visibility == Visibility.Visible, "No results");
        search.Clear();
        Control<RadioButton>("FilterSelected").IsChecked = true;
        Check(list.Items.Count == 2, "Selected filter");
        Control<RadioButton>("FilterAll").IsChecked = true;
        Check(list.Items.Count > 2, "All filter");

        Page("Health");
        Layout("health");
        Layout("health-min", true);
        Check(health.Items.Count >= 10 && Control<Border>("HealthBadge").Tag is "Good", "Healthy snapshot");
        Page("Settings");
        Layout("settings");
        Check(Control<ComboBox>("ComboKey").SelectedItem is "K" && Control<CheckBox>("ChkShift").IsChecked == false
            && Control<TextBox>("TxtAutoHideDelay").Text == "2300", "Options synchronized");
        Check(storage.IsEnabled && storage.IsChecked == true && StorageStatus() == "已过滤", "Storage enabled");
        var settings = Control<ScrollViewer>("SettingsPage");
        settings.ScrollToVerticalOffset(storage.TranslatePoint(new Point(), settings).Y - 50);
        Layout("storage");
        var storageBounds = new Rect(storage.TranslatePoint(new Point(), settings), storage.RenderSize);
        Check(storage.Content is "隐藏密友聊天数据统计" && storageBounds.Height > 0 &&
            new Rect(settings.RenderSize).Contains(storageBounds), "Storage switch label and visibility");
        settings.ScrollToHome();
        theme(true);
        Layout("settings-dark");
        Check(((SolidColorBrush)window.Background).Color != light, "Dark theme applied");
        Control<ScrollViewer>("SettingsPage").ScrollToEnd();
        Layout("settings-dark-end", true);
        Check(Control<ScrollViewer>("SettingsPage").VerticalOffset > 0, "Settings scroll");
        Page("List");
        Layout("list-dark");
        Page("Health");
        Layout("health-dark");
        status(Sample.Status(2, degraded: true));
        Layout("degraded-dark");
        Check(health.Items.Cast<HealthCheck>().Any(c => c.Tone == "Bad") &&
            health.Items.Cast<HealthCheck>().Any(c => c.Tone == "Warning"), "Missing and degraded components");
        theme(false);
        Layout("degraded");
        Check(((SolidColorBrush)window.Background).Color == light, "Light theme restored");
        Page("List");
        Layout("degraded-list", true);
        Check(Control<FrameworkElement>("Notice").Visibility == Visibility.Visible, "Issue notice");

        Refresh(2);
        search.Text = "Andrea";
        Layout("search");
        var container = list.ItemContainerGenerator.ContainerFromIndex(0) as ListBoxItem
            ?? throw new InvalidOperationException("Missing search result");
        var checkbox = FindCheckbox(container) ?? throw new InvalidOperationException("Missing row checkbox");
        checkbox.SetCurrentValue(CheckBox.IsCheckedProperty, true);
        Check(save.IsEnabled && Stat("Selected") == "3", "Pending checkbox edit");
        search.Clear();
        Refresh(3);
        Check(save.IsEnabled && list.Items.Cast<SessionItemModel>().Any(r => r.Caption == "Andrea" && r.IsSecret), "Refresh retained edit");
        search.Text = "陈晓";
        status(null);
        Layout("disconnected");
        Check(list.Items.Count == 0 && search.Text == "" && Stat("Selected") == "—" && !save.IsEnabled, "No stale rows after disconnect");
        status(Sample.Status(3));
        Check(list.Items.Count == 0, "No stale rows before new snapshot");
        sessions(Sample.Sessions(3));
        Check(Stat("Selected") == "3" && save.IsEnabled, "Reconnect retained edit");
        status(new JsonObject { ["ok"] = false });
        Check(list.Items.Count == 0 && Control<Border>("HealthBadge").Tag is "Bad", "Core error");
        Check(!storage.IsEnabled, "Storage switch locked after disconnect");
        status(Sample.Status(3));
        storage.IsChecked = false;
        status(Sample.Status(3));
        Check(storage.IsEnabled && storage.IsChecked == false && StorageStatus() == "已过滤",
            "Polling preserves an unsaved edit and reports the saved setting");
        var changed = Sample.Status(3);
        changed["pid"] = 4322;
        status(changed);
        Check(storage.IsEnabled && storage.IsChecked == true, "Process change clears the old pending edit");
        changed["settings"]!["hide_disk_usage_when_hidden"] = false;
        status(changed);
        Check(storage.IsEnabled && storage.IsChecked == false && StorageStatus() == "已关闭",
            "Newly confirmed storage opt-out hides stale filter counts");
        changed["settings"]!.AsObject().Remove("hide_disk_usage_when_hidden");
        status(changed);
        Check(!storage.IsEnabled && storage.IsChecked == true && StorageStatus() == "待核验",
            "Legacy core exposes a read-only default");
        status(Sample.Status(3));
        Check(storage.IsEnabled && storage.IsChecked == true && StorageStatus() == "已过滤",
            "Current core restores the storage switch");

        // Use the preview constructor's in-memory config and inspect the visibility decision.
        // No overlay, timer, IPC or configuration writes are needed.
        Check(local.CovertCornerDot && dotVisible(), "Hidden unread enables the corner dot by default");
        status(Sample.Status(0));
        Check(!dotVisible() && Stat("Unread") == "—", "No confirmed count while waiting for sessions");
        var earlyUnread = Sample.Status(0);
        earlyUnread["stats"]!["secret_unread_count"] = 2L;
        status(earlyUnread);
        Check(dotVisible() && Stat("Unread") == "2" && Stat("Total") == "—",
            "Positive unread is independent of roster readiness");
        var visible = Sample.Status(3);
        visible["hidden"] = false;
        status(visible);
        Check(!dotVisible(), "Visible mode ignores stale unread");
        status(Sample.Status(3));
        Check(dotVisible(), "Hidden mode restores the reminder");
        status(null);
        Check(!dotVisible() && Stat("Unread") == "—", "Disconnect clears the reminder");
        local.CovertCornerDot = false;
        status(Sample.Status(3));
        Check(!dotVisible() && Stat("Unread") == "1", "Opting out only disables the dot");
        dotPreview(true);
        Check(dotVisible(), "Manual preview works while reminders are disabled");
        dotPreview(false);
        Check(!dotVisible(), "Preview respects the disabled setting on exit");

        local.CovertCornerDot = true;
        status(Sample.Status(3));
        dotPreview(true);
        var read = Sample.Status(3);
        read["stats"]!["secret_unread_count"] = 0L;
        status(read);
        Check(dotVisible() && Stat("Unread") == "0", "Preview stays on while messages are read");
        dotPreview(false);
        Check(!dotVisible(), "Preview ends immediately after messages are read");
        dotPreview(true);
        status(earlyUnread);
        Check(dotVisible() && Stat("Unread") == "2", "Unread count updates during preview");
        dotPreview(false);
        Check(dotVisible(), "A new unread keeps the dot on without another poll");
        Console.WriteLine($"Dashboard checks passed: {passed}");
    }

    static CheckBox? FindCheckbox(DependencyObject parent)
    {
        if (parent is CheckBox box) return box;
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(parent); i++)
            if (FindCheckbox(VisualTreeHelper.GetChild(parent, i)) is { } found) return found;
        return null;
    }
}
