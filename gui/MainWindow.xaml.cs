using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Drawing;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using WinForms = System.Windows.Forms;

namespace WeChat_PC_x_GUI;

public class SessionItemModel : INotifyPropertyChanged
{
    private bool _isSecret;
    public string Wxid { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public bool IsSecret
    {
        get => _isSecret;
        set
        {
            if (_isSecret != value)
            {
                _isSecret = value;
                PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(IsSecret)));
            }
        }
    }
    public event PropertyChangedEventHandler? PropertyChanged;
}

public partial class MainWindow : Window
{
    private readonly ObservableCollection<SessionItemModel> _allSessions = new();
    private readonly ObservableCollection<SessionItemModel> _filteredSessions = new();
    private readonly DispatcherTimer _pollTimer = new();
    private readonly GuiLocalConfig _localCfg;
    private readonly CovertIndicatorWindow _covertDot = new();
    private WinForms.NotifyIcon? _trayIcon;
    private bool _reallyExiting;
    private bool _dotPreviewActive;

    public MainWindow()
    {
        RuntimeExtractor.EnsureExtracted();
        _localCfg = GuiLocalConfig.Load();
        InitializeComponent();
        SessionListView.ItemsSource = _filteredSessions;

        for (char c = 'A'; c <= 'Z'; c++) ComboKey.Items.Add(c.ToString());
        for (int i = 1; i <= 12; i++) ComboKey.Items.Add($"F{i}");
        ComboKey.SelectedItem = "F";

        ChkAutoGuard.IsChecked = _localCfg.AutoGuard;
        ChkPrivateOnly.IsChecked = _localCfg.PrivateOnly;
        ChkCovertDot.IsChecked = _localCfg.CovertCornerDot;
        ChkAutoStart.IsChecked = GuiLocalConfig.IsAutoStartEnabled();
        UpdatePasswordStatusLabel();

        InitTrayIcon();

        _pollTimer.Interval = TimeSpan.FromSeconds(2);
        _pollTimer.Tick += async (_, _) => await RefreshStatusAsync();
        _pollTimer.Start();

        var args = Environment.GetCommandLineArgs();
        bool startMinimized = args.Any(a => a.Equals("--minimized", StringComparison.OrdinalIgnoreCase));

        Loaded += async (_, _) =>
        {
            if (startMinimized)
            {
                Hide();
            }
            else if (!VerifyPasswordIfNeeded())
            {
                Hide();
            }
            await RefreshStatusAsync(syncSettingsUi: true);
            await RefreshSessionsAsync();
        };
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
            Height = 150,
            WindowStartupLocation = WindowStartupLocation.CenterScreen,
            ResizeMode = ResizeMode.NoResize,
            Topmost = true,
        };
        var panel = new System.Windows.Controls.StackPanel { Margin = new Thickness(16) };
        panel.Children.Add(new System.Windows.Controls.TextBlock { Text = "请输入控制面板解锁密码:", Margin = new Thickness(0, 0, 0, 8) });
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
        // Disguised system tray identity (no mention of WeChat or secret friends)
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
            await IpcBridge.SendPipeCommandAsync(new { cmd = "unload" });
            _reallyExiting = true;
            _covertDot.Close();
            _trayIcon.Visible = false;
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

    private async Task RefreshStatusAsync(bool syncSettingsUi = false)
    {
        var resp = await IpcBridge.SendPipeCommandAsync(new { cmd = "status" }, 600);
        if (resp != null && resp["ok"]?.GetValue<bool>() == true)
        {
            bool hidden = resp["hidden"]?.GetValue<bool>() ?? true;
            int pid = resp["pid"]?.GetValue<int>() ?? 0;
            string ver = resp["weixin_version"]?.GetValue<string>() ?? "";
            int total = resp["stats"]?["last_total_sessions"]?.GetValue<int>() ?? 0;
            int hiddenCnt = resp["stats"]?["last_hidden_sessions"]?.GetValue<int>() ?? 0;
            int secretUnread = resp["stats"]?["secret_unread_count"]?.GetValue<int>() ?? 0;

            if (!_dotPreviewActive)
            {
                _covertDot.SetDotVisible(_localCfg.CovertCornerDot && hidden && secretUnread > 0);
            }

            StatusDot.Fill = new SolidColorBrush(hidden
                ? System.Windows.Media.Color.FromRgb(7, 193, 96)
                : System.Windows.Media.Color.FromRgb(245, 158, 11));
            StatusTitle.Text = hidden
                ? $"保护中（已隐藏） - WeChat {ver} (PID {pid})"
                : $"当前可见 - WeChat {ver} (PID {pid})";
            StatusDetail.Text = $"会话 {total} | 已藏 {hiddenCnt} | 隐藏未读 {secretUnread} | 左上角暗记 / 搜索过滤 / 右侧清屏 / 防撤回";

            int savedSecCnt = resp["secret_friends"]?.AsArray().Count ?? 0;
            if (total > 0 && _allSessions.Count <= savedSecCnt)
            {
                await RefreshSessionsAsync();
            }

            if (syncSettingsUi && resp["settings"] is JsonObject s)
            {
                ChkAutoHide.IsChecked = s["auto_hide_on_focus_loss"]?.GetValue<bool>() ?? true;
                TxtAutoHideDelay.Text = (s["auto_hide_delay_ms"]?.GetValue<int>() ?? 1500).ToString();
                ChkDialogLeaveHide.IsChecked = s["dialog_leave_hide_enabled"]?.GetValue<bool>() ?? true;
                TxtDialogLeaveDelayMs.Text = (s["dialog_leave_hide_delay_ms"]?.GetValue<int>() ?? 1000).ToString();
                ChkIdleHide.IsChecked = s["idle_hide_enabled"]?.GetValue<bool>() ?? true;
                TxtIdleHideDelayMs.Text = (s["idle_hide_delay_ms"]?.GetValue<int>() ?? 30000).ToString();
                ChkClearRightPane.IsChecked = s["clear_right_pane_on_hide"]?.GetValue<bool>() ?? true;
                ChkMuteNotifications.IsChecked = s["mute_notifications_when_hidden"]?.GetValue<bool>() ?? true;
                ChkMuteSound.IsChecked = s["mute_sound_when_hidden"]?.GetValue<bool>() ?? true;
                ChkBlockVoip.IsChecked = s["block_voip_when_hidden"]?.GetValue<bool>() ?? true;
                ChkAntiRevoke.IsChecked = s["anti_revoke"]?.GetValue<bool>() ?? true;

                if (s["hotkey"] is JsonObject hk)
                {
                    var mods = hk["modifiers"]?.AsArray().Select(x => x?.GetValue<string>()?.ToUpperInvariant()).ToHashSet() ?? new();
                    ChkCtrl.IsChecked = mods.Contains("CTRL");
                    ChkAlt.IsChecked = mods.Contains("ALT");
                    ChkShift.IsChecked = mods.Contains("SHIFT");
                    var k = hk["key"]?.GetValue<string>();
                    if (!string.IsNullOrEmpty(k)) ComboKey.SelectedItem = k.ToUpperInvariant();
                }
            }
        }
        else
        {
            if (!_dotPreviewActive) _covertDot.SetDotVisible(false);
            StatusDot.Fill = new SolidColorBrush(System.Windows.Media.Color.FromRgb(148, 163, 184));
            StatusTitle.Text = "未连接目标进程";
            StatusDetail.Text = "点击“注入引擎”连接到当前运行的 WeChat 4.2.0.13";
            if (ChkAutoGuard.IsChecked == true)
            {
                await IpcBridge.RunLauncherAsync("--inject");
            }
        }
    }

    private async Task RefreshSessionsAsync()
    {
        var resp = await IpcBridge.SendPipeCommandAsync(new { cmd = "list_sessions" }, 1500);
        if (resp == null || resp["ok"]?.GetValue<bool>() != true)
        {
            FooterLog.Text = "请先注入引擎并在微信中轻滚一次主会话列表，再点刷新。";
            return;
        }
        _allSessions.Clear();
        if (resp["sessions"] is JsonArray arr)
        {
            foreach (var item in arr)
            {
                if (item == null) continue;
                _allSessions.Add(new SessionItemModel
                {
                    Wxid = item["wxid"]?.GetValue<string>() ?? "",
                    DisplayName = item["display_name"]?.GetValue<string>() ?? "",
                    IsSecret = item["is_secret"]?.GetValue<bool>() ?? false,
                });
            }
        }
        ApplyFilter();
        FooterLog.Text = $"已加载 {_allSessions.Count} 个会话，勾选后点击“保存名单”立即生效。";
    }

    private void ApplyFilter()
    {
        var kw = SearchBox.Text.Trim();
        bool privateOnly = ChkPrivateOnly.IsChecked == true;
        _filteredSessions.Clear();

        var ordered = _allSessions
            .Where(item =>
                (!privateOnly || item.IsSecret || !item.Wxid.EndsWith("@chatroom", StringComparison.OrdinalIgnoreCase)) &&
                (string.IsNullOrEmpty(kw) ||
                 item.DisplayName.Contains(kw, StringComparison.OrdinalIgnoreCase) ||
                 item.Wxid.Contains(kw, StringComparison.OrdinalIgnoreCase)))
            .OrderByDescending(x => x.IsSecret);

        foreach (var item in ordered)
        {
            _filteredSessions.Add(item);
        }
    }

    private void SearchBox_TextChanged(object sender, System.Windows.Controls.TextChangedEventArgs e)
    {
        if (!IsLoaded) return;
        ApplyFilter();
    }

    private void ChkPrivateOnly_Changed(object sender, RoutedEventArgs e)
    {
        if (!IsLoaded) return;
        _localCfg.PrivateOnly = ChkPrivateOnly.IsChecked == true;
        _localCfg.Save();
        ApplyFilter();
    }

    private async void BtnInject_Click(object sender, RoutedEventArgs e)
    {
        var (ok, outText) = await IpcBridge.RunLauncherAsync("--inject");
        FooterLog.Text = ok ? "注入成功：" + outText : "注入失败：" + outText;
        await Task.Delay(1200);
        await RefreshStatusAsync(syncSettingsUi: true);
        await RefreshSessionsAsync();
    }

    private async Task ToggleHiddenAsync()
    {
        var resp = await IpcBridge.SendPipeCommandAsync(new { cmd = "toggle" });
        FooterLog.Text = resp != null ? $"已切换状态：{(resp["hidden"]?.GetValue<bool>() == true ? "隐藏" : "显示")}" : "未连接核心引擎";
        await RefreshStatusAsync();
    }

    private async void BtnToggle_Click(object sender, RoutedEventArgs e) => await ToggleHiddenAsync();

    private async void BtnMulti_Click(object sender, RoutedEventArgs e)
    {
        var (ok, outText) = await IpcBridge.RunLauncherAsync("--multi");
        FooterLog.Text = ok ? outText : "多开失败：" + outText;
    }

    private async void BtnUnload_Click(object sender, RoutedEventArgs e)
    {
        await IpcBridge.SendPipeCommandAsync(new { cmd = "unload" });
        FooterLog.Text = "已发送安全卸载指令，微信已恢复原状。";
        await Task.Delay(300);
        await RefreshStatusAsync();
    }

    private async void BtnRefreshSessions_Click(object sender, RoutedEventArgs e) => await RefreshSessionsAsync();

    private void BtnManualAdd_Click(object sender, RoutedEventArgs e)
    {
        var val = ManualAddBox.Text.Trim();
        if (string.IsNullOrEmpty(val)) return;
        var existing = _allSessions.FirstOrDefault(x => x.Wxid.Equals(val, StringComparison.OrdinalIgnoreCase));
        if (existing != null)
        {
            existing.IsSecret = true;
        }
        else
        {
            _allSessions.Insert(0, new SessionItemModel { Wxid = val, DisplayName = val, IsSecret = true });
        }
        ManualAddBox.Clear();
        ApplyFilter();
    }

    private async void BtnSaveFriends_Click(object sender, RoutedEventArgs e)
    {
        var selected = _allSessions.Where(x => x.IsSecret).Select(x => x.Wxid).Distinct().ToList();
        var resp = await IpcBridge.SendPipeCommandAsync(new { cmd = "set_friends", friends = selected });
        FooterLog.Text = resp != null ? $"已保存 {selected.Count} 项并立即生效。" : "保存失败：请先注入核心引擎。";
        ApplyFilter();
        await RefreshStatusAsync();
    }

    private void BtnSetPassword_Click(object sender, RoutedEventArgs e)
    {
        var pwd = PwdNewBox.Password;
        if (string.IsNullOrEmpty(pwd))
        {
            FooterLog.Text = "密码不能为空。";
            return;
        }
        _localCfg.PasswordHash = GuiLocalConfig.HashPassword(pwd);
        _localCfg.Save();
        PwdNewBox.Clear();
        UpdatePasswordStatusLabel();
        FooterLog.Text = "面板解锁密码已更新，下次从托盘打开时需要输入密码。";
    }

    private void BtnClearPassword_Click(object sender, RoutedEventArgs e)
    {
        _localCfg.PasswordHash = "";
        _localCfg.Save();
        UpdatePasswordStatusLabel();
        FooterLog.Text = "已清除面板密码。";
    }

    private async void BtnPreviewDot_Click(object sender, RoutedEventArgs e)
    {
        _dotPreviewActive = true;
        _covertDot.SetDotVisible(true);
        FooterLog.Text = "正在屏幕最左上角显示 5px 暗记预览（3 秒后自动消失）...";
        await Task.Delay(3000);
        _dotPreviewActive = false;
        _covertDot.SetDotVisible(false);
        await RefreshStatusAsync();
    }

    private async void BtnSaveSettings_Click(object sender, RoutedEventArgs e)
    {
        var mods = new List<string>();
        if (ChkCtrl.IsChecked == true) mods.Add("CTRL");
        if (ChkAlt.IsChecked == true) mods.Add("ALT");
        if (ChkShift.IsChecked == true) mods.Add("SHIFT");
        if (mods.Count == 0) mods.Add("SHIFT");

        if (!uint.TryParse(TxtAutoHideDelay.Text.Trim(), out uint delayMs)) delayMs = 1500;
        if (!uint.TryParse(TxtDialogLeaveDelayMs.Text.Trim(), out uint dialogLeaveMs)) dialogLeaveMs = 1000;
        if (!uint.TryParse(TxtIdleHideDelayMs.Text.Trim(), out uint idleMs)) idleMs = 30000;
        var key = ComboKey.SelectedItem?.ToString() ?? "F";

        _localCfg.AutoGuard = ChkAutoGuard.IsChecked == true;
        _localCfg.CovertCornerDot = ChkCovertDot.IsChecked == true;
        _localCfg.Save();
        if (!_localCfg.CovertCornerDot) _covertDot.SetDotVisible(false);
        GuiLocalConfig.SetAutoStart(ChkAutoStart.IsChecked == true);

        var resp = await IpcBridge.SendPipeCommandAsync(new
        {
            cmd = "set_options",
            hotkey = new { modifiers = mods, key },
            auto_hide_on_focus_loss = ChkAutoHide.IsChecked == true,
            auto_hide_delay_ms = delayMs,
            dialog_leave_hide_enabled = ChkDialogLeaveHide.IsChecked == true,
            dialog_leave_hide_delay_ms = dialogLeaveMs,
            idle_hide_enabled = ChkIdleHide.IsChecked == true,
            idle_hide_delay_ms = idleMs,
            clear_right_pane_on_hide = ChkClearRightPane.IsChecked == true,
            mute_notifications_when_hidden = ChkMuteNotifications.IsChecked == true,
            mute_sound_when_hidden = ChkMuteSound.IsChecked == true,
            block_voip_when_hidden = ChkBlockVoip.IsChecked == true,
            anti_revoke = ChkAntiRevoke.IsChecked == true,
        });
        FooterLog.Text = resp != null ? "全部设置已保存并热生效！" : "本地守护/自启设置已保存；核心引擎未注入。";
        await RefreshStatusAsync();
    }
}
