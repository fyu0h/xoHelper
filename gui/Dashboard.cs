using System.Text.Json.Nodes;
using System.Windows;

namespace WeChat_PC_x_GUI;

public partial class MainWindow
{
    private bool? _savedDiskUsage;

    // Serialize polling and commands. A late reply must never replace a newer edit.
    private async Task RunAsync(Func<Task> operation, bool poll = false)
    {
        if (poll && _operations.CurrentCount == 0) return;
        await _operations.WaitAsync();
        try
        {
            if (!_reallyExiting) await operation();
        }
        catch (Exception ex) when (ex is InvalidOperationException or FormatException or OverflowException)
        {
            ApplyStatus(new JsonObject());
            FooterLog.Text = "核心返回的数据格式异常，请检查运行版本并重新连接。";
        }
        finally { _operations.Release(); }
    }

    private static bool Ok(JsonNode? result) => result is JsonObject obj &&
        obj["ok"] is JsonValue value && value.TryGetValue<bool>(out var ok) && ok;

    private async Task RefreshStatusAsync(bool force = false, bool automatic = false)
    {
        var status = await IpcBridge.SendPipeCommandAsync(new { cmd = "status" }, 1100);
        ApplyStatus(status);
        if (!_connected)
        {
            _failures++;
            if (automatic && !_paused && _runtimeReady && _localCfg.AutoGuard && status == null &&
                (_pid == null || _failures >= 3) && Environment.TickCount64 >= _nextAttempt)
                await ConnectAsync();
            return;
        }

        _failures = 0;
        var stats = status!["stats"] as JsonObject;
        string? revision = stats?["session_revision"]?.ToString();
        string? signature = status["secret_friends"]?.ToJsonString();
        if (force) _retries = 0;
        // A new core signals changes even when the count stays the same.
        // Retry older cores a few times while their list or names are missing.
        bool legacyRetry = revision == null && (!_ready || _roster.Rows.Any(x => !x.HasName)) && _retries++ < 5;
        if (!force && _haveList && _listRevision == revision && _friendSignature == signature && !legacyRetry)
            return;

        var response = await IpcBridge.SendPipeCommandAsync(new { cmd = "list_sessions", force_refresh = force }, 3000);
        if (!Ok(response) || response is not JsonObject list || list["sessions"] is not JsonArray)
        {
            _haveList = false;
            _syncError = "名单同步失败，已保留本地修改。请刷新会话。";
            ApplyFilter();
            ShowReport(HealthReport.Evaluate(status));
            FooterLog.Text = _syncError;
            return;
        }

        _friendSignature = signature;
        ApplySessions(list);
        ShowReport(HealthReport.Evaluate(status));
    }

    private void ApplyStatus(JsonNode? status)
    {
        bool wasConnected = _connected;
        _connected = Ok(status);
        var report = HealthReport.Evaluate(status);
        var stats = _connected ? status!["stats"] as JsonObject : null;
        bool? hidden = _connected ? status!["hidden"]?.GetValue<bool>() : null;
        _ready = stats?["session_ready"]?.GetValue<bool>() ?? (stats?["last_total_sessions"]?.GetValue<long>() > 0);
        var unread = stats?["secret_unread_count"]?.GetValue<long>();
        // An unread count can arrive before the roster, including during a preview.
        _hasHiddenUnread = hidden == true && unread > 0;
        UpdateCornerDot();

        StatusDot.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, _connected ? "Good" : "Hint");
        ConnectionText.Text = _connected ? "已连接微信" : "未连接微信";
        BtnInject.Visibility = ShowIf(!_connected);
        BtnUnload.Visibility = ShowIf(_connected);
        BtnToggle.IsEnabled = _connected;
        BtnToggle.Content = hidden == true ? "显示密友" : hidden == false ? "隐藏密友" : "切换显隐";
        BtnToggle.Tag = hidden == true ? "\uE890" : "\uED1A";
        ModeText.Text = hidden == true ? "隐藏模式" : hidden == false ? "可见模式" : _connected ? "状态待核验" : "未连接";
        ModeBadge.Tag = hidden == true ? "Info" : hidden == false ? "Warning" : "Muted";
        ModeIcon.Text = hidden == true ? "\uE72E" : hidden == false ? "\uE890" : "\uE823";
        StatTotal.Text = _ready ? (stats?["snapshot_count"] ?? stats?["last_total_sessions"])?.ToString() ?? "—" : "—";
        StatHidden.Text = _ready && hidden.HasValue ? stats?["last_hidden_sessions"]?.ToString() ?? "—" : "—";
        StatUnread.Text = _hasHiddenUnread ? unread.ToString() :
            _ready && hidden.HasValue && unread.HasValue ? "0" : "—";
        if (_connected)
        {
            string? pid = status!["pid"]?.ToString();
            if (_pid != pid)
            {
                if (_pid != null) _roster.Clear();
                _pid = pid;
                _haveList = _haveSettings = false;
                _savedDiskUsage = null;
                _retries = 0;
            }
            ClientInfo.Text = $"WeChat {status["weixin_version"]}\nPID {pid}";
            LastSync.Text = $"同步于 {DateTime.Now:HH:mm:ss}";
            if (!_haveSettings && status["settings"] is JsonObject settings)
            {
                SyncSettings(settings);
                _haveSettings = true;
            }
            SyncDiskUsageOption(status["settings"] as JsonObject);
            if (!wasConnected) FooterLog.Text = "已连接，正在同步会话。";
        }
        else
        {
            _haveList = false;
            _syncError = "";
            ChkHideDiskUsage.IsEnabled = false;
            DiskUsageHint.Text = "连接微信后可调整此设置。";
            ClientInfo.Text = _paused ? "自动连接已暂停" : "请先打开微信";
            LastSync.Text = "";
            if (wasConnected || _failures == 0)
                FooterLog.Text = _paused ? "已断开连接。" : "微信未连接，请先打开微信并登录。";
        }
        if (_connected != wasConnected || !_haveList)
        {
            if (!_connected) { SearchBox.Clear(); ManualAddBox.Clear(); }
            ApplyFilter();
        }
        ShowReport(report);
    }

    private void ShowReport(HealthReport report)
    {
        if (_connected && _syncError.Length > 0)
            report = new("名单同步失败", _syncError, "Bad",
                [new("名单同步", _syncError, "失败", "Bad"), .. report.Checks]);
        if (!_runtimeReady)
        {
            const string updateHint = "请从旧版托盘菜单停止服务并退出，检查目录权限后重试。";
            report = new("运行文件更新失败", updateHint, "Bad",
                [new("运行文件", updateHint, "待更新", "Bad"), .. report.Checks]);
        }
        HealthTitle.Text = report.Title;
        HealthDetail.Text = report.Detail;
        HealthBadge.Tag = report.Tone;
        HealthIcon.Text = report.Tone switch { "Good" => "\uE73E", "Warning" => "\uE7BA", "Bad" => "\uEA39", _ => "\uE946" };
        HealthItems.ItemsSource = report.Checks;
        bool issue = report.Tone is "Bad" or "Warning";
        IssueDot.Visibility = ShowIf(issue);
        Notice.Visibility = ShowIf(issue || !_ready);
        NoticeText.Text = report.Detail;
        Notice.SetResourceReference(System.Windows.Controls.Border.BackgroundProperty, issue ? report.Tone + "Bg" : "InfoBg");
    }

    private void ApplySessions(JsonObject reply)
    {
        if (reply["sessions"] is not JsonArray sessions) return;
        _ready = reply["session_ready"]?.GetValue<bool>() ?? _ready;
        _listRevision = reply["session_revision"]?.ToString();
        _syncError = "";
        _haveList = true;
        _roster.Merge(sessions, _ready);
        StatTotal.Text = _ready ? _roster.RealCount.ToString() : "—";
        ApplyFilter();
        int missing = _roster.Rows.Count(x => x.Placeholder && x.IsSecret);
        int unnamed = _roster.Rows.Count(x => !x.Placeholder && !x.HasName);
        FooterLog.Text = (_ready ? $"已同步 {_roster.RealCount} 个会话" : "等待微信聊天页同步") +
            (missing > 0 ? $"   ·   {missing} 项待匹配" : "") +
            (unnamed > 0 ? $"   ·   {unnamed} 个昵称待同步" : "");
    }

    private async Task ConnectAsync()
    {
        BtnInject.IsEnabled = false;
        try
        {
            if (!_runtimeReady && !(_runtimeReady = RuntimeExtractor.EnsureExtracted()))
            {
                FooterLog.Text = "运行文件未更新，详情见功能自检。";
                return;
            }
            FooterLog.Text = "正在连接微信…";
            var (ok, message) = await IpcBridge.RunLauncherAsync("--inject");
            _nextAttempt = Environment.TickCount64 + 15000;
            if (!ok) { FooterLog.Text = $"连接失败。{message}"; return; }
            await Task.Delay(900);
            await RefreshStatusAsync(force: true);
            if (!_connected) FooterLog.Text = "正在等待核心响应。";
        }
        finally { BtnInject.IsEnabled = true; }
    }

    private async void BtnInject_Click(object sender, RoutedEventArgs e)
    {
        _paused = false;
        await RunAsync(async () => { if (!_connected) await ConnectAsync(); });
    }

    private Task ToggleHiddenAsync() => RunAsync(async () =>
    {
        var response = await IpcBridge.SendPipeCommandAsync(new { cmd = "toggle" });
        await RefreshStatusAsync();
        FooterLog.Text = Ok(response) ? "已切换显隐模式。请在自检中确认过滤状态。" : "切换失败，请检查微信连接。";
    });

    private async void BtnToggle_Click(object sender, RoutedEventArgs e) => await ToggleHiddenAsync();

    private async void BtnMulti_Click(object sender, RoutedEventArgs e)
    {
        var (ok, message) = await IpcBridge.RunLauncherAsync("--multi");
        FooterLog.Text = ok ? "已启动新实例。" : $"多开失败。{message}";
    }

    private async void BtnUnload_Click(object sender, RoutedEventArgs e)
    {
        _paused = true;
        await RunAsync(async () =>
        {
            var reply = await IpcBridge.SendPipeCommandAsync(new { cmd = "unload" });
            await Task.Delay(400);
            await RefreshStatusAsync();
            FooterLog.Text = Ok(reply) ? "已发送卸载指令，自动连接已暂停。" : "未收到卸载确认，自动连接已暂停。";
        });
    }

    private async Task RefreshNowAsync()
    {
        BtnRefresh.IsEnabled = BtnCheck.IsEnabled = false;
        try
        {
            await RunAsync(() => RefreshStatusAsync(force: true));
            if (!_connected) FooterLog.Text = "未收到微信响应，请先连接引擎。";
        }
        finally { BtnRefresh.IsEnabled = BtnCheck.IsEnabled = true; }
    }

    private async void BtnRefreshSessions_Click(object sender, RoutedEventArgs e) => await RefreshNowAsync();
    private async void BtnCheck_Click(object sender, RoutedEventArgs e) => await RefreshNowAsync();

    private async void BtnSaveFriends_Click(object sender, RoutedEventArgs e)
    {
        var submitted = _roster.Rows.Where(r => r.IsSecret).Select(r => r.Wxid).ToArray();
        var pid = _pid;
        await RunAsync(async () =>
        {
            if (!_connected || !_haveList || pid != _pid)
            {
                FooterLog.Text = "连接已变化，请刷新并重新核对名单。";
                return;
            }
            var response = await IpcBridge.SendPipeCommandAsync(new { cmd = "set_friends", friends = submitted });
            if (!Ok(response))
            {
                FooterLog.Text = response?["error"]?.ToString() == "save_failed"
                    ? "写入名单失败，已保留勾选。请检查配置目录的权限和可用空间。"
                    : "未收到保存确认，已保留更改，请刷新后核对。";
                return;
            }
            _roster.AcceptSaved(submitted);
            ApplyFilter();
            await RefreshStatusAsync();
            if (_connected && _haveList)
                FooterLog.Text = $"已保存 {submitted.Length} 项。" + (_roster.Dirty ? "还有新的更改待保存。" : "过滤状态见功能自检。");
        });
    }

    private void SyncDiskUsageOption(JsonObject? settings)
    {
        // An old settings file defaults to on in the new core. A missing IPC
        // option means the connected core cannot confirm or change this setting.
        bool? saved = settings?["hide_disk_usage_when_hidden"] is JsonValue field &&
            field.TryGetValue<bool>(out var value) ? value : null;
        if (!saved.HasValue || _savedDiskUsage != saved)
            ChkHideDiskUsage.IsChecked = saved ?? true;
        _savedDiskUsage = saved;
        ChkHideDiskUsage.IsEnabled = saved.HasValue;
        DiskUsageHint.Text = saved.HasValue
            ? "保存设置后，请重新进入微信的“管理微信聊天数据”页面。"
            : "当前核心未返回开关状态，请更新核心后重新连接。";
    }

    private void SyncSettings(JsonObject s)
    {
        ChkAutoHide.IsChecked = s["auto_hide_on_focus_loss"]?.GetValue<bool>() ?? true;
        TxtAutoHideDelay.Text = (s["auto_hide_delay_ms"]?.GetValue<uint>() ?? 1500).ToString();
        ChkDialogLeaveHide.IsChecked = s["dialog_leave_hide_enabled"]?.GetValue<bool>() ?? true;
        TxtDialogLeaveDelayMs.Text = (s["dialog_leave_hide_delay_ms"]?.GetValue<uint>() ?? 1000).ToString();
        ChkIdleHide.IsChecked = s["idle_hide_enabled"]?.GetValue<bool>() ?? true;
        TxtIdleHideDelayMs.Text = (s["idle_hide_delay_ms"]?.GetValue<uint>() ?? 30000).ToString();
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
            ChkWin.IsChecked = mods.Contains("WIN");
            var k = hk["key"]?.GetValue<string>();
            if (!string.IsNullOrEmpty(k)) ComboKey.SelectedItem = k.ToUpperInvariant();
        }
    }

    private async void BtnSaveSettings_Click(object sender, RoutedEventArgs e)
    {
        var mods = new List<string>();
        if (ChkCtrl.IsChecked == true) mods.Add("CTRL");
        if (ChkAlt.IsChecked == true) mods.Add("ALT");
        if (ChkShift.IsChecked == true) mods.Add("SHIFT");
        if (ChkWin.IsChecked == true) mods.Add("WIN");
        if (mods.Count == 0 || ComboKey.SelectedItem is not string key)
        {
            FooterLog.Text = "请选择至少一个修饰键和一个主键。";
            return;
        }
        if (!uint.TryParse(TxtAutoHideDelay.Text.Trim(), out uint delayMs) ||
            !uint.TryParse(TxtDialogLeaveDelayMs.Text.Trim(), out uint dialogLeaveMs) ||
            !uint.TryParse(TxtIdleHideDelayMs.Text.Trim(), out uint idleMs))
        {
            FooterLog.Text = "请输入有效的毫秒数，使用非负整数。";
            return;
        }

        _localCfg.AutoGuard = ChkAutoGuard.IsChecked == true;
        bool previousDot = _localCfg.CovertCornerDot;
        _localCfg.CovertCornerDot = ChkCovertDot.IsChecked == true;
        if (!SaveLocalSettings()) { _localCfg.CovertCornerDot = previousDot; return; }
        UpdateCornerDot();
        bool startupSaved = GuiLocalConfig.SetAutoStart(ChkAutoStart.IsChecked == true);
        if (!_connected || !_haveSettings)
        {
            FooterLog.Text = (startupSaved ? "已更新本地设置。" : "开机启动设置未保存。") + "请连接微信后再保存核心设置。";
            return;
        }
        var options = new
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
            hide_disk_usage_when_hidden = ChkHideDiskUsage.IsEnabled ? ChkHideDiskUsage.IsChecked : null,
            mute_notifications_when_hidden = ChkMuteNotifications.IsChecked == true,
            mute_sound_when_hidden = ChkMuteSound.IsChecked == true,
            block_voip_when_hidden = ChkBlockVoip.IsChecked == true,
            anti_revoke = ChkAntiRevoke.IsChecked == true,
        };
        var pid = _pid;
        await RunAsync(async () =>
        {
            if (pid != _pid || !_connected) { FooterLog.Text = "连接已变化，请重新核对设置。"; return; }
            var response = await IpcBridge.SendPipeCommandAsync(options);
            await RefreshStatusAsync();
            FooterLog.Text = Ok(response) ? (startupSaved ? "已提交设置，请在自检中查看各项状态。" : "核心设置已保存，开机启动设置未保存。") :
                response?["error"]?.ToString() == "save_failed"
                    ? "写入核心设置失败，请检查配置目录的权限和可用空间。"
                    : "核心设置未收到确认，请检查连接。";
        });
    }
}
