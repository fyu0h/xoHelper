# xoHelper (WeChat_PC_x)

> [!WARNING]
> **免责声明与风险提示**
> 1. 本项目仅用于 Windows 桌面端逆向学习与个人技术研究交流，**严禁用于任何违反法律法规或侵害他人合法权益的用途**。
> 2. 本项目通过运行时 DLL 注入与内存 Hook 修改微信 PC 客户端界面行为，属于非官方第三方扩展，**存在触发微信安全检测、收到“非官方客户端”警告、限制登录甚至封号的风险**。
> 3. 使用本项目所产生的一切后果（包括但不限于账号受限、数据异常、程序崩溃等）均由使用者自行承担，作者及贡献者不承担任何直接或间接责任。建议仅在**备用/测试账号**上体验，切勿用于重要主力账号。

面向微信 PC x64 的桌面隐私工具，提供 4.2.0.13 和 4.2.1.11 版本配置。运行单文件 `xoHelper.exe` 后，可在“功能自检”中查看当前版本的组件加载情况。

---

## 核心功能

* **会话列表隐藏 + 原生即时刷新**：Hook `mmui::ChatMasterViewModel` 会话访问器，并调用微信原生 `VirtualListView::ReloadData` 原地重载列表与选中态，无闪烁、无双选错位。
* **右侧聊天窗口联动清屏**：隐藏状态下（按热键或失焦自动隐藏）若右侧正停留在密友对话，自动调用 `SetCurrentChat` 清空右侧面板。
* **全局搜索与“最常使用”隐藏**：Hook `SearchSection::GetVisibleCount` 与 `GetItemAt`（带缓存与重入保护），隐藏搜索弹窗中的“最常使用”、联系人与聊天记录。
* **隐藏密友聊天数据统计**。在“隐私设置 → 微信存储空间”中单独控制，默认开启，旧配置也沿用开启状态。开启后，微信 4.2.1.11 在隐藏模式下生成“管理微信聊天数据”的按聊天汇总列表时会排除密友。关闭后会恢复显示，其他隐藏功能和原文件不受影响。保存设置、切换显隐或更新名单后，请退出并重新进入存储空间页面。可在“功能自检 → 聊天数据管理”查看状态。用备注添加的密友需要先在会话列表中匹配到对应账号。
* **隐藏态提醒静默**：屏蔽密友的任务栏和托盘闪烁、气泡通知及托盘悬停预览。微信 4.2.1.11 的悬停卡片会逐条过滤密友，只剩密友未读时不弹卡片，混合未读时保留普通聊天。若仅能识别悬停入口，隐藏时会屏蔽整张卡片。4.2.0.x 的配置尚未覆盖悬停预览。
* **纯内存消息防撤回**：在内存中动态开关 `revokemsg` 条件跳转，卸载后字节自动还原。
* **微信一键多开**：清理单实例互斥量句柄并启动新实例。
* **桌面端 GUI + 伪装托盘守护**：
  * 托盘名称伪装为 **`Windows Audio Helper`**（中性图标，无任何微信/密友字样）；
  * 支持面板解锁密码锁（SHA-256 本地存储）；
  * 支持可视化勾选私聊好友（自动过滤公众号并置顶已勾选条目）、修改热键、开机静默托盘自启与微信重启自动重连。

---

## 目录结构

```text
WeChat_PC_x/
├── common/      # 共享协议、配置模型与版本工具（C++20）
├── core/        # WeChat_PC_x_Core.dll（注入微信主进程的核心 Hook 引擎）
├── launcher/    # WeChat_PC_x.exe（探测、注入、IPC 控制、微信多开）
├── gui/         # WeChat_PC_x_GUI.exe（.NET 8 WPF 伪装托盘与管理界面）
├── config/      # patterns.json（版本特征码）与 settings.json（用户配置）
├── tools/       # analyze_weixin.py（微信升级后特征码体检脚本）
└── scripts/     # package_release.ps1（一键编译并打包绿色便携版到 dist/）
```

---

## 快速使用

### 1. 一键构建并打包绿色便携版
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1
```
打包完成后运行 `dist\single\xoHelper.exe`。升级前先在旧版助手托盘菜单选择“停止服务并退出”，以便新版加载更新后的核心。

### 2. 使用新版控制面板

1. **名单管理**。登录微信并打开聊天页。首次连接时，面板会尝试刷新会话。若长时间显示“等待会话同步”，请让微信主列表可见，再点“刷新会话”。新版不会把单独保存的 ID 计入会话数。尚未匹配的条目会单独标记，昵称加载后会自动更新。头像使用名称首字。
2. **保存名单**。可按名称或微信 ID 搜索，勾选后切到“已选密友”核对。多个联系人同名时请用微信 ID 区分。保存前的更改会保留到本次面板关闭退出或更换微信进程。保存成功和实际过滤会分别显示。
3. **功能自检**。点“重新检查”可重新获取状态。“已加载”表示相应组件已就绪。“已过滤”表示会话列表最近一次读取时过滤了条目，或搜索、托盘预览、聊天数据管理在本次核心运行中记录过过滤动作。计数不代表所有入口都经过实际验证。未加载、降级、部分匹配及旧版核心的信息缺失会单独提示。
4. **隐私设置**。在这里修改热键、自动隐藏、通知及面板密码等选项。右上角可切换深浅色。侧栏“安全卸载”会暂停本次运行的自动连接，点“连接引擎”即可恢复。

### 3. 常用命令行（可选）
```powershell
WeChat_PC_x.exe --detect                 # 探测微信 4.x 安装路径与主进程 PID
WeChat_PC_x.exe --inject                 # 注入核心 DLL
WeChat_PC_x.exe --status                 # 查看组件、会话统计与当前配置
WeChat_PC_x.exe --toggle                 # 手动切换显隐
WeChat_PC_x.exe --friends wxid1,wxid2    # 更新隐藏名单
WeChat_PC_x.exe --sessions               # 列出当前主会话列表（私聊与群聊）
WeChat_PC_x.exe --find <关键词>           # 按备注名/微信号反查 wxid
WeChat_PC_x.exe --multi                  # 微信多开
WeChat_PC_x.exe --unload                 # 安全无痕卸载
```

---

## 离线回归测试

在 Windows 上使用 CMake、MSVC 和 .NET 8 SDK。测试使用模拟会话和隔离的临时配置，无需打开微信。

```powershell
cmake -S . -B build/checks -DBUILD_TESTING=ON
cmake --build build/checks --config Release
ctest --test-dir build/checks -C Release --output-on-failure
dotnet run --project tests/health/HealthTests.csproj -c Release
dotnet run --project tests/roster/RosterTests.csproj -c Release
dotnet run --project tests/transport/TransportTests.csproj -c Release
dotnet run --project tests/dashboard/DashboardTests.csproj -c Release -- --output build/dashboard-preview
```

---

## 微信升级后的适配方式

微信升级到新版本（例如 `4.2.1.x`）后，运行特征码体检脚本：
```powershell
python .\tools\analyze_weixin.py --check-patterns .\config\patterns.json "C:\Program Files\Tencent\Weixin\<新版本号>\Weixin.dll"
```
全部 `[PASS]` 即可直接复用；若有 `[FAIL]`，只需更新 `config/patterns.json` 对应条目，无需改动主程序架构。
