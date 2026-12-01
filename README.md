# xoHelper (WeChat_PC_x)

> [!WARNING]
> **免责声明与风险提示**
> 1. 本项目仅用于 Windows 桌面端逆向学习与个人技术研究交流，**严禁用于任何违反法律法规或侵害他人合法权益的用途**。
> 2. 本项目通过运行时 DLL 注入与内存 Hook 修改微信 PC 客户端界面行为，属于非官方第三方扩展，**存在触发微信安全检测、收到“非官方客户端”警告、限制登录甚至封号的风险**。
> 3. 使用本项目所产生的一切后果（包括但不限于账号受限、数据异常、程序崩溃等）均由使用者自行承担，作者及贡献者不承担任何直接或间接责任。建议仅在**备用/测试账号**上体验，切勿用于重要主力账号。

面向 **微信 PC 4.2.0.13 (x64, `Weixin.dll`)** 的纯内存隐私保护与增强工具。支持**单文件绿色运行（`xoHelper.exe`）**，全程**不修改磁盘上的任何微信文件**，支持热键秒切、无痕卸载及跨小版本特征码配置更新。

---

## 核心功能

* **会话列表隐藏 + 原生即时刷新**：Hook `mmui::ChatMasterViewModel` 会话访问器，并调用微信原生 `VirtualListView::ReloadData` 原地重载列表与选中态，无闪烁、无双选错位。
* **右侧聊天窗口联动清屏**：隐藏状态下（按热键或失焦自动隐藏）若右侧正停留在密友对话，自动调用 `SetCurrentChat` 清空右侧面板。
* **全局搜索与“最常使用”隐藏**：Hook `SearchSection::GetVisibleCount` 与 `GetItemAt`（带缓存与重入保护），隐藏搜索弹窗中的“最常使用”、联系人与聊天记录。
* **隐藏态提醒静默**：拦截 `user32!FlashWindowEx` 任务栏闪烁与 `shell32!Shell_NotifyIconW` 托盘气泡通知。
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
打包完成后直接运行 `dist\WeChat_PC_x\WeChat_PC_x_GUI.exe` 即可。

### 2. 常用命令行（可选）
```powershell
WeChat_PC_x.exe --detect                 # 探测微信 4.x 安装路径与主进程 PID
WeChat_PC_x.exe --inject                 # 注入核心 DLL
WeChat_PC_x.exe --status                 # 查看 11 个 Hook 与当前配置状态
WeChat_PC_x.exe --toggle                 # 手动切换显隐
WeChat_PC_x.exe --friends wxid1,wxid2    # 更新隐藏名单
WeChat_PC_x.exe --sessions               # 列出当前主会话列表（私聊与群聊）
WeChat_PC_x.exe --find <关键词>           # 按备注名/微信号反查 wxid
WeChat_PC_x.exe --multi                  # 微信多开
WeChat_PC_x.exe --unload                 # 安全无痕卸载
```

---

## 微信升级后的适配方式

微信升级到新版本（例如 `4.2.1.x`）后，运行特征码体检脚本：
```powershell
python .\tools\analyze_weixin.py --check-patterns .\config\patterns.json "C:\Program Files\Tencent\Weixin\<新版本号>\Weixin.dll"
```
全部 `[PASS]` 即可直接复用；若有 `[FAIL]`，只需更新 `config/patterns.json` 对应条目，无需改动主程序架构。
