using System.ComponentModel;
using System.Drawing;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Threading;
using WinForms = System.Windows.Forms;

namespace WeChat_PC_x_GUI;

public partial class MainWindow : Window
{
    private readonly SessionRoster _roster = new();
    private readonly DispatcherTimer _pollTimer = new() { Interval = TimeSpan.FromSeconds(2) };
    private readonly GuiLocalConfig _localCfg;
    private readonly CovertIndicatorWindow? _covertDot;
    private readonly SemaphoreSlim _operations = new(1);
    private WinForms.NotifyIcon? _trayIcon;
    private bool _hasHiddenUnread;
    private bool ShouldShowCornerDot => _dotPreviewActive || (_localCfg.CovertCornerDot && _hasHiddenUnread);
    private bool _reallyExiting, _dotPreviewActive, _started, _paused, _connected, _ready, _haveList, _haveSettings;
    private bool _runtimeReady;
    private string? _pid, _listRevision, _friendSignature;
    private int _retries, _failures;
    private long _nextAttempt;
    private string _syncError = "";

    public MainWindow() : this(false) { }

    // Offline rendering uses the actual controls without starting IPC, the tray or timers.
    private MainWindow(bool preview)
    {
        InitializeComponent();
        for (char c = 'A'; c <= 'Z'; c++) ComboKey.Items.Add(c.ToString());
        for (int i = 0; i <= 9; i++) ComboKey.Items.Add(i.ToString());
        for (int i = 1; i <= 12; i++) ComboKey.Items.Add($"F{i}");
        ComboKey.SelectedItem = "H";
        _runtimeReady = preview || RuntimeExtractor.EnsureExtracted();
        _localCfg = preview ? new() : GuiLocalConfig.Load();
        ChkAutoGuard.IsChecked = _localCfg.AutoGuard;
        ChkPrivateOnly.IsChecked = _localCfg.PrivateOnly;
        ChkCovertDot.IsChecked = _localCfg.CovertCornerDot;
        ChkAutoStart.IsChecked = !preview && GuiLocalConfig.IsAutoStartEnabled();
        UpdatePasswordStatusLabel();
        SetTheme(_localCfg.DarkMode);
        _roster.SelectionChanged += () =>
        {
            UpdateCounts();
            if (FilterSelected.IsChecked == true ||
                ChkPrivateOnly.IsChecked == true && SessionListView.Items.OfType<SessionItemModel>().Any(x => x.IsGroup && !x.IsSecret))
                Dispatcher.BeginInvoke(DispatcherPriority.Background, ApplyFilter);
        };
        ApplyFilter();
        if (preview) return;

        _covertDot = new();
        Width = Math.Max(MinWidth, Math.Min(Width, SystemParameters.WorkArea.Width - 24));
        Height = Math.Max(MinHeight, Math.Min(Height, SystemParameters.WorkArea.Height - 24));
        if (_localCfg.PasswordHash.Length > 0) Opacity = 0;
        InitTrayIcon();
        _pollTimer.Tick += async (_, _) => await RunAsync(() => RefreshStatusAsync(automatic: true), poll: true);
        Loaded += OnLoaded;
    }

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        Loaded -= OnLoaded;
        _started = true;
        if (Environment.GetCommandLineArgs().Contains("--minimized", StringComparer.OrdinalIgnoreCase) ||
            !VerifyPasswordIfNeeded()) Hide();
        Opacity = 1;
        _pollTimer.Start();
        await RunAsync(() => RefreshStatusAsync(automatic: true));
    }

    private void SetTheme(bool dark)
    {
        string theme = dark ? "Dark" : "Light";
        Resources.MergedDictionaries[0] = new ResourceDictionary
        {
            Source = new Uri($"/xoHelper;component/Themes/{theme}.xaml", UriKind.Relative)
        };
        BtnTheme.Tag = dark ? "\uE706" : "\uE708";
        BtnTheme.ToolTip = dark ? "切换浅色模式" : "切换深色模式";
    }

    private void Theme_Click(object sender, RoutedEventArgs e)
    {
        _localCfg.DarkMode = !_localCfg.DarkMode;
        SetTheme(_localCfg.DarkMode);
        if (_started) SaveLocalSettings();
    }

    private void Window_StateChanged(object? sender, EventArgs e)
    {
        if (Frame == null) return;
        bool max = WindowState == WindowState.Maximized;
        Frame.Margin = new Thickness(max ? 8 : 0);
        BtnMax.Tag = max ? "\uE923" : "\uE922";
        BtnMax.ToolTip = max ? "还原" : "最大化";
    }

    private void Minimize_Click(object sender, RoutedEventArgs e) => WindowState = WindowState.Minimized;
    private void Maximize_Click(object sender, RoutedEventArgs e) =>
        WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized;
    private void Close_Click(object sender, RoutedEventArgs e) => Close();
    private static Visibility ShowIf(bool visible) => visible ? Visibility.Visible : Visibility.Collapsed;

    private void Navigate(object sender, RoutedEventArgs e)
    {
        if (SettingsPage == null) return;
        RosterPage.Visibility = ListActions.Visibility = ShowIf(sender == NavList);
        HealthPage.Visibility = BtnCheck.Visibility = ShowIf(sender == NavHealth);
        SettingsPage.Visibility = BtnOptions.Visibility = ShowIf(sender == NavSettings);
        PageTitle.Text = sender == NavList ? "名单管理" : sender == NavHealth ? "功能自检" : "隐私设置";
    }

    private void GoHealth_Click(object sender, RoutedEventArgs e) => NavHealth.IsChecked = true;

    private bool SaveLocalSettings()
    {
        if (_localCfg.Save()) return true;
        FooterLog.Text = "本地设置写入失败，请检查配置目录的权限和可用空间。";
        return false;
    }

    private void UpdatePasswordStatusLabel()
    {
        TxtPwdStatus.Text = string.IsNullOrEmpty(_localCfg.PasswordHash) ? "当前未设密码" : "已启用密码保护";
    }

    private bool VerifyPasswordIfNeeded()
    {
        if (string.IsNullOrEmpty(_localCfg.PasswordHash)) return true;

        var dlg = new Window
        {
            Title = "Audio Helper Utility - 验证",
            Width = 320,
            Height = 176,
            WindowStartupLocation = WindowStartupLocation.CenterScreen,
            ResizeMode = ResizeMode.NoResize,
            Topmost = true,
        };
        var panel = new System.Windows.Controls.StackPanel { Margin = new Thickness(16) };
        panel.Children.Add(new System.Windows.Controls.TextBlock { Text = "请输入控制面板解锁密码", Margin = new Thickness(0, 0, 0, 8) });
        var pwdBox = new System.Windows.Controls.PasswordBox { Height = 28 };
        panel.Children.Add(pwdBox);
        var btn = new System.Windows.Controls.Button { Content = "确定", Width = 80, Margin = new Thickness(0, 12, 0, 0), HorizontalAlignment = System.Windows.HorizontalAlignment.Right, IsDefault = true };
        bool ok = false;
        btn.Click += (_, _) =>
        {
            if (GuiLocalConfig.HashPassword(pwdBox.Password) == _localCfg.PasswordHash)
            {
                ok = true;
                dlg.Close();
            }
            else
            {
                System.Windows.MessageBox.Show("密码错误", "提示", MessageBoxButton.OK, MessageBoxImage.Warning);
                pwdBox.Clear();
                pwdBox.Focus();
            }
        };
        panel.Children.Add(btn);
        dlg.Content = panel;
        dlg.Loaded += (_, _) => pwdBox.Focus();
        dlg.ShowDialog();
        return ok;
    }

    private void InitTrayIcon()
    {
        _trayIcon = new WinForms.NotifyIcon
        {
            Icon = SystemIcons.Application,
            Visible = true,
            Text = "Windows Audio Helper",
        };
        var menu = new WinForms.ContextMenuStrip();
        menu.Items.Add("打开控制面板", null, (_, _) => RestoreWindow());
        menu.Items.Add("切换音频模式", null, async (_, _) => await ToggleHiddenAsync());
        menu.Items.Add("启动新实例", null, async (_, _) => await IpcBridge.RunLauncherAsync("--multi"));
        menu.Items.Add(new WinForms.ToolStripSeparator());
        menu.Items.Add("停止服务并退出", null, async (_, _) =>
        {
            _paused = true;
            _pollTimer.Stop();
            await RunAsync(async () => { await IpcBridge.SendPipeCommandAsync(new { cmd = "unload" }); });
            _reallyExiting = true;
            _covertDot?.Close();
            _trayIcon.Dispose();
            System.Windows.Application.Current.Shutdown();
        });
        _trayIcon.ContextMenuStrip = menu;
        _trayIcon.DoubleClick += (_, _) => RestoreWindow();
    }

    private void RestoreWindow()
    {
        if (!VerifyPasswordIfNeeded()) return;
        Show();
        WindowState = WindowState.Normal;
        Activate();
    }

    private void Window_Closing(object? sender, CancelEventArgs e)
    {
        if (!_reallyExiting)
        {
            e.Cancel = true;
            Hide();
            FooterLog.Text = "已最小化到系统托盘（Windows Audio Helper）";
        }
    }


    private void ApplyFilter()
    {
        if (SessionListView == null) return;
        // Keep pending edits in memory across a transient disconnect, out of the visual tree.
        bool available = _connected && _haveList;
        BtnAdd.IsEnabled = available;
        if (!available) AddRow.Visibility = Visibility.Collapsed;
        var items = available
            ? _roster.Filter(SearchBox.Text, ChkPrivateOnly.IsChecked == true, FilterSelected.IsChecked == true)
            : new List<SessionItemModel>();
        SessionListView.ItemsSource = items;
        BtnClearSearch.Visibility = ShowIf(SearchBox.Text.Length > 0);
        EmptyState.Visibility = ShowIf(items.Count == 0);
        EmptyText.Text = !_connected ? "连接微信后在此查看会话" :
            !_haveList ? "正在等待名单同步" :
            SearchBox.Text.Length > 0 ? "没有匹配的联系人，试试微信 ID" :
            FilterSelected.IsChecked == true ? "还没有勾选密友" :
            !_ready ? "请打开微信聊天页，等待会话同步" : "当前筛选下没有会话";
        UpdateCounts();
    }

    private void UpdateCounts()
    {
        StatSelected.Text = _haveList ? _roster.Selected.ToString() : "—";
        BtnSave.IsEnabled = _connected && _haveList && _roster.Dirty;
        ListCount.Text = !_haveList ? "等待同步" :
            $"{SessionListView.Items.Count} 项" + (_roster.Dirty ? "   ·   有未保存的更改" : "");
    }

    private void SearchBox_TextChanged(object sender, System.Windows.Controls.TextChangedEventArgs e) => ApplyFilter();
    private void Filter_Changed(object sender, RoutedEventArgs e) => ApplyFilter();
    private void ClearSearch_Click(object sender, RoutedEventArgs e) { SearchBox.Clear(); SearchBox.Focus(); }
    private void ChkPrivateOnly_Changed(object sender, RoutedEventArgs e)
    {
        if (!_started) return;
        _localCfg.PrivateOnly = ChkPrivateOnly.IsChecked == true;
        SaveLocalSettings();
        ApplyFilter();
    }

    private void ToggleAdd_Click(object sender, RoutedEventArgs e)
    {
        AddRow.Visibility = ShowIf(AddRow.Visibility != Visibility.Visible);
        if (AddRow.Visibility == Visibility.Visible) ManualAddBox.Focus();
    }

    private void ManualAdd_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == System.Windows.Input.Key.Enter) BtnManualAdd_Click(sender, e);
        if (e.Key == System.Windows.Input.Key.Escape) ToggleAdd_Click(sender, e);
    }

    private void BtnManualAdd_Click(object sender, RoutedEventArgs e)
    {
        string error = _roster.Add(ManualAddBox.Text);
        if (error.Length > 0) { FooterLog.Text = error; return; }
        ManualAddBox.Clear();
        AddRow.Visibility = Visibility.Collapsed;
        SearchBox.Clear();
        ApplyFilter();
        FooterLog.Text = "已选中该项。请核对微信 ID 并保存名单。";
    }

    private void BtnSetPassword_Click(object sender, RoutedEventArgs e)
    {
        var pwd = PwdNewBox.Password;
        if (string.IsNullOrEmpty(pwd))
        {
            FooterLog.Text = "密码不能为空。";
            return;
        }
        string oldHash = _localCfg.PasswordHash;
        _localCfg.PasswordHash = GuiLocalConfig.HashPassword(pwd);
        if (!SaveLocalSettings()) { _localCfg.PasswordHash = oldHash; return; }
        PwdNewBox.Clear();
        UpdatePasswordStatusLabel();
        FooterLog.Text = "面板解锁密码已更新，下次从托盘打开时需要输入密码。";
    }

    private void BtnClearPassword_Click(object sender, RoutedEventArgs e)
    {
        string oldHash = _localCfg.PasswordHash;
        _localCfg.PasswordHash = "";
        if (!SaveLocalSettings()) { _localCfg.PasswordHash = oldHash; return; }
        UpdatePasswordStatusLabel();
        FooterLog.Text = "已清除面板密码。";
    }


    private void UpdateCornerDot() => _covertDot?.SetDotVisible(ShouldShowCornerDot);

    private void SetDotPreview(bool active)
    {
        _dotPreviewActive = active;
        UpdateCornerDot();
    }

    private async void BtnPreviewDot_Click(object sender, RoutedEventArgs e)
    {
        if (_dotPreviewActive || _covertDot == null) return;
        SetDotPreview(true);
        FooterLog.Text = "正在预览主屏幕左上角的小红点，3 秒后结束。";
        await Task.Delay(3000);
        if (_reallyExiting) return;
        SetDotPreview(false);
        FooterLog.Text = ShouldShowCornerDot ? "预览已结束，仍有隐藏未读，红点将继续显示。" : "预览已结束。";
    }
}
