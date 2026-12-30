<h1 align="center">xoHelper · Windows 微信密友助手</h1>

<p align="center">在微信电脑版中一键隐藏选中的聊天，单独管理消息通知、托盘预览和存储空间统计。</p>
<p align="center"><sub>Privacy controls for WeChat on Windows · x64</sub></p>

<p align="center">
  <a href="https://github.com/fyu0h/xoHelper/releases/latest"><img alt="最新版本" src="https://img.shields.io/github/v/release/fyu0h/xoHelper?style=flat&amp;label=Release&amp;color=335fe4"></a>
  <a href="https://github.com/fyu0h/xoHelper/releases"><img alt="发布附件累计下载量" src="https://img.shields.io/github/downloads/fyu0h/xoHelper/total?style=flat&amp;label=Downloads&amp;color=0e8572"></a>
  <a href="#star-趋势"><img alt="GitHub Stars" src="https://img.shields.io/github/stars/fyu0h/xoHelper?style=flat&amp;label=Stars&amp;color=e3a008"></a>
</p>

<p align="center">
  <a href="https://github.com/fyu0h/xoHelper/releases/latest/download/xoHelper.exe"><strong>下载 xoHelper.exe · Windows x64</strong></a>
  · <a href="https://github.com/fyu0h/xoHelper/releases/latest">更新说明</a>
  · <a href="#快速开始">快速开始</a>
  · <a href="#功能自检">功能自检</a>
  · <a href="https://github.com/fyu0h/xoHelper/issues">反馈问题</a>
</p>

> [!WARNING]
> xoHelper 是非官方扩展，通过 DLL 注入和内存 Hook 改变微信客户端的界面行为。使用时可能遇到客户端崩溃、数据异常、登录限制或封号。建议仅用测试账号体验，避免在主账号上运行。
>
> 本项目仅供个人学习研究。请遵守相关法律法规，尊重他人隐私，并自行承担使用风险。

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/roster-dark.png">
    <img src="docs/images/roster.png" alt="Windows 微信密友助手的名单管理面板，显示已选密友、已隐藏会话和未读数" width="780">
  </picture>
  <br>
  <sub>界面预览使用模拟数据。<a href="docs/images/health.png">查看功能自检</a> · <a href="docs/images/storage.png">查看存储空间设置</a></sub>
</p>

## 快速开始

1. **下载与升级**　从 [Releases](https://github.com/fyu0h/xoHelper/releases/latest) 下载单文件 `xoHelper.exe`，已包含 .NET 8 运行时。升级前，先右击托盘图标 **xoHelper**（旧版为 **Windows Audio Helper**），选择 **停止服务并退出**。原有名单和设置会保留。
2. **连接微信**　登录 Windows 微信并打开聊天页，运行助手。左下角显示「已连接微信」后，进入 **名单管理**。如果仍在等待同步，保持微信聊天列表可见，再点 **刷新会话**。
3. **保存名单**　按昵称、备注或微信 ID 搜索，勾选会话，在 **已选密友** 中核对后点 **保存名单**。遇到同名联系人，优先用微信 ID 确认。要选择群聊，先取消勾选 **仅看私聊**。
4. **切换显隐**　使用默认快捷键 <kbd>Ctrl</kbd> + <kbd>Alt</kbd> + <kbd>Shift</kbd> + <kbd>H</kbd>，或使用左侧的 **显示密友 / 隐藏密友**。打开 **功能自检**，查看哪些入口已经记录到过滤动作。

右上角可切换深浅色，左侧 **微信多开** 可启动另一个实例。关闭面板后助手会留在系统托盘。要暂停自动连接，请点 **安全卸载**。要完全退出，请从托盘菜单选择 **停止服务并退出**。

## 微信电脑版兼容性

xoHelper 适用于 Windows x64 版微信（WeChat for Windows）。下表列出了仓库[版本配置](config/patterns.json)对不同版本的支持情况：

| 功能 | 微信 4.2.2+ x64（自适应，已验 4.2.2.16） | 微信 4.2.1.11 x64 | 微信 4.2.0.13 x64 |
| --- | --- | --- | --- |
| 会话列表、全局搜索和右侧清屏 | 自动适配 | 已配置 | 已配置 |
| 托盘悬停预览 | 按会话过滤，动态解析列表偏移 | 按会话过滤，保留普通聊天 | 未配置 |
| 存储空间的聊天数据统计 | 可单独开关，动态解析会话字段 | 可单独开关 | 未配置 |
| 提示音、闪烁、气泡与来电 | 可分组开关，调用图与元对象兜底 | 可分组开关 | 部分组件缺失 |
| 微信防撤回 | 可开关，字符串交叉引用定位 | 可开关 | 可开关 |

- **自适应寻址与动态偏移（4.2.2+）**：自 `4.2.2.0` 起取消版本号上限，不再依赖易随编译器变动的栈帧序言或负向尾偏移，而是通过 PE `.pdata` 异常表从函数体核心逻辑反查真实入口，并提供字符串交叉引用、调用关系和 Qt `QMetaObject` 槽函数多级兜底；同时从机器码与运行时内存动态提取并自校准会话、视图模型、托盘悬停卡片、存储空间与全局搜索的结构偏移，常规小版本升级无需手动更新配置。
- **版本核验**：若微信大版本重做界面或底层模块，请以 **功能自检** 和实际界面为准。会话隐藏只作用于当前电脑，聊天记录和原文件仍保留在设备上。

### 隐私设置

- **微信存储空间 → 隐藏密友聊天数据统计** 默认开启。隐藏模式下，助手会从「管理微信聊天数据」按会话汇总的列表中过滤密友。更改开关、切换显隐或更新名单后，请退出并重新进入存储空间。这个开关独立于通知静音。
- **通知与消息** 将托盘预览、闪烁与气泡归为一组。消息静音和来电屏蔽各有独立开关。若托盘预览显示「已降级」，普通聊天的悬停卡片也可能被隐藏。
- **通知与消息 → 左上角未读提醒（小红点）** 默认开启。在隐藏模式下有密友未读时，主屏幕左上角会显示红点。点 **预览 3 秒** 可检查显示位置，预览结束后按当前未读状态恢复。
- **自动隐藏** 支持微信失去焦点、离开密友对话、电脑空闲三种条件，延迟按毫秒设置。
- **启动与连接** 可单独设置开机启动和自动重连。勾选 **开机时自动启动到托盘** 并点 **保存设置** 后，下次登录 Windows 时助手直接进入托盘。双击 **xoHelper** 图标或手动运行 `xoHelper.exe` 可打开控制面板。设了面板密码时，打开面板才会提示输入。

## 功能自检

**已连接** 只表示面板能与核心通信。点击 **重新检查**，可逐项查看 10 项功能的状态。

| 面板显示 | 含义与处理 |
| --- | --- |
| 等待会话同步 / 待匹配 | 已保存的 ID 只计入已选名单。打开微信聊天页并刷新，昵称加载后会自动补齐。 |
| 部分匹配 | 当前过滤的会话数少于名单项数。核对微信账号、同名联系人和待匹配条目。 |
| 已加载 | 组件已就绪。打开相应页面后，再查看是否有过滤记录。 |
| 已过滤 | 会话列表显示最近一次读取的结果。搜索、托盘预览和聊天数据管理显示本次连接的累计记录。 |
| 已关闭 | 对应设置已关闭。需要时可在 **隐私设置** 中开启。 |
| 已降级 / 未加载 / 待核验 | 查看该行提示，核对微信版本。若刚升级过助手，先退出旧版再重新连接。 |

<details>
<summary>本地配置、面板密码与问题反馈</summary>

配置目录为 `%LOCALAPPDATA%\WindowsAudioHelper\config`。

- `settings.json` 保存名单、显隐快捷键和核心设置。
- `gui_settings.json` 保存主题、面板密码摘要和本地偏好。面板密码仅控制打开助手界面，配置文件本身未加密。
- `patterns.json` 保存随版本分发的特征配置（含 `4.2.2+` 开放区间的 `.pdata` 与字符串交叉引用自适应规则）。

[提交问题](https://github.com/fyu0h/xoHelper/issues/new)时，请附上微信版本、自检项目、状态和复现步骤。请遮住截图中的昵称、微信 ID 和聊天内容，避免上传个人配置或原始日志。

</details>

## Star 趋势

<a href="https://www.star-history.com/?repos=fyu0h%2FxoHelper&amp;type=date">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=fyu0h/xoHelper&amp;type=Date&amp;theme=dark">
    <img src="https://api.star-history.com/svg?repos=fyu0h/xoHelper&amp;type=Date" alt="xoHelper 在 GitHub 上的 Star 数随时间变化" width="800">
  </picture>
</a>

[查看交互图表](https://www.star-history.com/?repos=fyu0h%2FxoHelper&type=date) · [查看 GitHub Stargazers](https://github.com/fyu0h/xoHelper/stargazers)

## 开发与测试

<details>
<summary>从源码构建 Windows x64 单文件版</summary>

在仓库根目录运行以下命令。构建需要 MSVC、Windows SDK、CMake、.NET 8 SDK 和 Python 3。打包脚本会通过本机微信文件核对版本配置。请先检查[脚本](scripts/package_release.ps1)中的 CMake 路径是否符合本机安装位置，并留意脚本会重新创建 `dist\single` 目录。

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1
```

输出为 `dist\single\xoHelper.exe`。原生核心位于 [core](core)，启动器位于 [launcher](launcher)，WPF 面板位于 [gui](gui)，共享配置位于 [common](common)。

微信更新后，可用 [analyze_weixin.py](tools/analyze_weixin.py) 核对版本配置（支持 `.pdata` 函数头反查、字符串交叉引用及开放版本区间校验）。静态检查通过后，仍需验证实际功能。

```powershell
python .\tools\analyze_weixin.py --check-patterns .\config\patterns.json "C:\Program Files\Tencent\Weixin\<版本号>\Weixin.dll"
```

</details>

<details>
<summary>命令行速查</summary>

以下参数用于原生启动器 `WeChat_PC_x.exe`。其中 `--friends` 会替换整份名单。

| 参数 | 用途 |
| --- | --- |
| `--detect` / `--status` | 检查客户端和核心状态 |
| `--inject` / `--unload` | 连接或卸载核心 |
| `--toggle` | 切换会话显隐 |
| `--sessions` / `--find <关键词>` | 查看会话或按名称查找微信 ID |
| `--friends wxid1,wxid2` | 更新密友名单 |
| `--multi` | 启动另一个微信实例 |

</details>

<details>
<summary>运行离线测试与生成预览图</summary>

测试使用模拟会话和临时配置，无需启动微信。移除最后一行的 `-- --output build/dashboard-preview` 即可跳过截图导出。

```powershell
cmake -S . -B build/checks -DBUILD_TESTING=ON
cmake --build build/checks --config Release
ctest --test-dir build/checks -C Release --output-on-failure
dotnet run --project tests/health/HealthTests.csproj -c Release
dotnet run --project tests/roster/RosterTests.csproj -c Release
dotnet run --project tests/transport/TransportTests.csproj -c Release
dotnet run --project tests/dashboard/DashboardTests.csproj -c Release -- --output build/dashboard-preview
```

</details>
