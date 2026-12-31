# 网络加速器 · Windows 原生版（v2.2.0）

Windows 本地网络加速器，**C++ 全原生桌面客户端**：单个 exe 约 **0.8 MB**，不携带 Electron / Chromium / Node.js，界面与桌面悬浮球全部用 Direct2D + DirectWrite 自绘。

面向 GitHub、16 个实测偏慢的学术文献站，以及 USDA 农业报告站。打开即自动开启系统代理与 Git 代理；免证书、免管理员，只做本地 TCP 转发，TLS 始终由浏览器与站点端到端完成。

> **本仓库已切换为 C++ 原生版主线（v2.2.0）**：只发布安装版（不再提供便携包）；原 Electron 桌面版（v1.7.1）已停止维护并移除历史安装包，请先卸载旧版再安装本版。

## 下载与安装

| 文件 | 说明 |
|---|---|
| [github-accelerator-native-setup-v2.2.0.exe](https://github.com/Aiphile/github-accelerator/releases/latest/download/github-accelerator-native-setup-v2.2.0.exe) | 唯一发布物 · 安装版：一键安装到 `%LOCALAPPDATA%\Programs\GitHubAcceleratorNative`，创建快捷方式并登记「应用和功能」，带独立卸载程序 |
| [GitHub Releases](https://github.com/Aiphile/github-accelerator/releases) | 全部版本、校验值与更新记录 |

- 系统要求：Windows 10 / 11 x64；无需管理员权限，无需另装 .NET / VC++ 运行库。
- **完全卸载**：从「设置 → 应用 → 网络加速器 原生版」、开始菜单「卸载网络加速器 原生版」或程序目录 `卸载程序.exe` 卸载。卸载会先让正在运行的加速器完整退出并还原系统代理与 Git，再清理快捷方式、开机自启项、卸载登记项，最后删除整个程序文件夹（含 `runtime`、日志、偏好与卸载程序自身），浏览器、Git 配置、桌面文件不受影响。

## 体积与资源

| 项目 | Electron 桌面版 v1.7.1（已退役） | C++ 原生版 v2.2.0 |
|---|---|---|
| 可执行文件 | 约 150 MB（另带整套 Chromium 运行时，解压后约 310 MB） | **约 0.8 MB 单文件** |
| 运行时依赖 | Electron / Chromium / Node.js | 仅 Windows 自带系统 DLL（无第三方运行库） |
| 界面渲染 | Chromium 网页 | Direct2D 1.0 + DirectWrite 全自绘（含悬浮球） |
| 面板端口 | 127.0.0.1:17891 本地网页服务 | 无（不再起 Web 面板服务） |
| 内存占用（本机实测） | — | 主界面约 80–90 MB；收进托盘隐藏后约 25 MB |

## 功能

- **桌面悬浮球**：默认开启，76×84 DIP 透明无边框置顶、不占任务栏，默认停在工作区右侧垂直居中（避开右下角通知区）。圆形球 54 px，外圈与底部胶囊实时同步主状态：「加速中 / 检测中 / 已暂停 / 未连接 / 连接异常」；当自检判定 GitHub 未连通时，外圈、状态点与胶囊变红并显示「连接异常」（与主界面提示保持一致）。**左键单击循环显示 / 隐藏主界面**（主窗口可见时隐藏到托盘，隐藏或最小化时唤回并置前；隐藏期间加速照常运行），按住可拖动并记住位置（自动限制在当前显示器工作区内），右键菜单为「打开主界面 / 隐藏悬浮球（可在主界面重新开启）/ 退出程序（还原网络）」。主界面顶栏与托盘右键菜单均可切换开关；收进托盘时若悬浮球开启则不再弹提示气泡。
- **退出与最小化**：点主窗口 × 或按 Alt+F4 = 完全退出（还原系统代理与 Git、移除托盘与悬浮球、清理 pid）；最小化 = 只缩到任务栏；「收进托盘」= 隐藏主窗口、加速与悬浮球继续运行。退出入口还有托盘菜单与悬浮球右键菜单。
- **双皮肤同形**：顶栏「风格」在「原版」（浅蓝白）与「仿终末地风格」（纸白 `#F4F4F2` + 墨黑 `#161616` + 信号黄 `#FFFA00`、直角描边与硬阴影）之间切换，选择写入 `runtime\prefs.json`，重启保留。悬浮球两种皮肤都是同一枚圆形球、相同尺寸与位置，只换配色和闪电色（原版白球蓝闪电，终末地黑球黄闪电）。
- **打开即加速**：启动后自动开启系统代理与 Git 代理；先等 `github.com` 首次优选落地，再做端到端自检（GitHub + 学术站点）。偶发握手超时会自动刷新节点复测一次。
- **三种状态与控制**：开启加速 / 关闭加速（只关系统代理，窗口仍在，悬浮球同步变为已暂停）/ 重新检测；Git 代理与开机自启各有独立开关。
- **节点优选**：DoH 获取真实 IP，并发做 TLS 握手与后端校验，按实测延迟排序；`codeload.github.com` 这类下载域名额外做小流量吞吐实测，按下载速度选节点（卡片上显示 KB/s）。
- **首包看门狗**：隧道建立后若选中的节点 2.5 秒无回包，自动切换候选 IP 并重放首个请求。
- **资源导航**：5 个页签 26 条（GitHub、全文获取、机构权限、期货·农业、检索发现），点击后用系统 Edge 的 `--app` 独立会话打开并强制走本地代理（找不到 Edge 时回退默认浏览器）。
- **说明与排错**：6 条手风琴，涵盖工作原理、已知限制、能/不能加速什么、不影响其他网站、浏览器没反应、× / Alt+F4 完全退出 / 最小化缩任务栏。
- **引导**：首次启动自动弹出一次，之后可点顶栏「引导」重看；支持鼠标、←/→、Esc，已补充悬浮球说明。
- **托盘与单实例**：双击托盘图标或再启动一次 exe 会唤回主窗口（单实例，不会启动第二份）。
- **开机自启**：可选开关，写当前用户 `HKCU\...\Run` 值 `github-accelerator`，带 `--autostart` 启动时不弹主窗口、直接进入后台（悬浮球开启时照常显示）。
- **网络急救**：面板右上角「网络急救」或托盘菜单可清理失效代理残留；命令行 `--check`（只在代理失效时清理）与 `--restore`（强制还原）供快捷方式或脚本调用。崩溃时通过未处理异常过滤器紧急清除系统代理。
- **高 DPI**：PerMonitorV2 感知；窗口 1180×900 逻辑像素，最小 960×640。
- **兼容性**：Windows 10 / 11 x64，UCRT 系统自带；无需安装 .NET / VC++ 运行库。

## 使用

见 [使用说明.txt](使用说明.txt)。

## 从源码构建

需要 MinGW-w64（GCC 16 x64 UCRT，静态链接可用）与 PowerShell（安装器/卸载器使用 Windows 自带的 .NET Framework 4 `csc.exe`）：

```powershell
# 一键出发布物：主程序 + 安装程序 + SHA256SUMS.txt
.\build-release.ps1 -MinGW "D:\tools\mingw64\mingw64\bin"

# 也可分步：
.\build.ps1 -MinGW "D:\tools\mingw64\mingw64\bin"   # -> build\github-accelerator.exe
.\build-uninstaller.ps1                             # -> build\tools\卸载程序.exe
.\build-payload.ps1                                 # -> build\payload-v2.2.0.zip（仅内部载荷，不发布）
.\build-installer.ps1                               # -> dist\github-accelerator-native-setup-v2.2.0.exe
```

`build.ps1` 编译 `src\*.cpp` 与 `res\app.rc`，静态链接 `-ld2d1 -ldwrite -lws2_32 -lwinhttp -lwininet -lsecur32 -lcrypt32 -lshlwapi -lole32 -luuid -lgdi32 -lshell32 -luser32 -ladvapi32 -lcomctl32 -ldwmapi`。安装器与卸载器是 .NET Framework 4 的 WinForms 小程序，不需要管理员权限，源码在 `installer\`。

## 目录

```text
src\common.h/.cpp      日志、UTF-8/UTF-16、路径、字符串工具、偏好读写（含悬浮球开关与位置）
src\config.h/.cpp      版本、端口、域名白名单、种子 IP、超时
src\net.h/.cpp         Winsock 辅助、TLS（SChannel）、DoH、TCP 拨号
src\resolver.h/.cpp    DoH 解析、并发优选、延迟/吞吐缓存、刷新线程
src\proxy.h/.cpp       本地 HTTP/CONNECT 代理、隧道桥接、首包看门狗
src\sysproxy.h/.cpp    系统代理读写/备份/还原、Git 代理、开机自启、CLI 急救
src\selftest.h/.cpp    经本地代理的端到端自检
src\app.h/.cpp         应用状态机：启动/退出、自检、刷新、资源打开
src\ui.h/.cpp          Direct2D 界面：顶栏/主面板/节点/资源/排错/引导/托盘/双皮肤/桌面悬浮球
src\ui_data.h          节点标签、资源导航 26 条、说明 6 条、引导文案
src\main.cpp           入口、命令行参数、单实例、崩溃过滤
res\app.rc / app.manifest / app.ico   图标、版本信息、DPI 清单
installer\Setup.cs     安装程序源码（per-user 安装、/silent、/extract、关闭运行中实例）
installer\Uninstaller.cs  独立卸载程序源码（完整退出、还原代理/Git、递归清理并自删）
tests\                 代理与节点探测测试程序
qa\qa_helpers.ps1      真机自动化测试辅助脚本（DPI aware + EnumWindows 定位主窗口/悬浮球）
build.ps1              编译主程序
build-uninstaller.ps1  编译卸载程序
build-payload.ps1      组装安装程序内部载荷 zip（不发布）
build-installer.ps1    编译安装程序（内嵌载荷）
build-release.ps1      一键构建安装版并生成 SHA256SUMS.txt
```

运行态文件位于 exe 同目录的 `runtime\`（`app.log`、`prefs.json`、`state.json`、`restore.log`、`app.pid`），不纳入版本控制。

## 版本说明

- **v2.2.0**：响应 Issue #3 反馈——悬浮球实时同步「连接异常」（外圈与状态点变红，胶囊同步显示），左键单击悬浮球循环显示 / 隐藏主界面；托盘提示同步异常状态。
- v2.1.0 起只提供安装版，不再提供便携 zip；原 Electron 桌面版（v1.7.1）已停止维护，本仓库已由 C++ 原生版接管。
- **不要与旧 Electron 版同时运行**：两者都使用 `127.0.0.1:17890`，会争抢端口与系统代理；升级前请先卸载旧版。
- 桌面悬浮球为原生独立置顶透明窗口（`WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW`），不占任务栏，关闭主窗口时一并销毁。

## 边界

本工具解决的是「同一域名下选错 IP、绕远路」的问题，不改变网络连通性。

不能加速 Google、维基百科、YouTube、Semantic Scholar、HuggingFace 等不在白名单内、被 SNI 阻断或直连已足够快的站点。`raw.githubusercontent.com` 因连接会被重置，换任何 IP 都无效，为已知限制。GitHub 晚高峰链路本身波动时，自检可能短暂显示「未连通」，点「重新检测」即可；全部网站都打不开时用「网络急救」。

## 合规使用声明

- 只对白名单内的公开站点（GitHub、16 个学术文献站、USDA 报告站）做**线路优选**：在能连通的多个 IP 里挑延迟更低、下载更快的那个。
- 不提供代理服务，不提供跨境信道，不改变网络连通性，不绕过任何网络管控；白名单以外的域名一律直连透传。
- 免证书、免管理员：只做本地 TCP 转发，TLS 始终由浏览器与站点端到端完成，不经过任何第三方服务器。
- 请在遵守所在地法律法规与目标站点使用条款的前提下使用，因违规使用产生的后果由使用者自行承担。

## 隐私

- 不安装根证书，不解密 TLS，看不到账号、密码与传输内容。
- 流量只经过本地隧道直达目标站点，不经过第三方服务器。
- 只有点 ×、Alt+F4、托盘 / 悬浮球「退出程序」或运行卸载程序时才停止代理并还原系统设置；收进托盘与最小化期间加速仍在运行。
- 界面、托盘与悬浮球全部在本进程内绘制，不再启动任何 Web 面板服务或 PowerShell 助手；资源窗口使用系统 Edge 的独立配置目录 `runtime\edge-resource`，或回退默认浏览器。
- 日志、偏好与状态只写本机 `runtime\` 目录，不上传。
- 源码原创重写，沿用 MIT 许可证（Copyright (c) 2026 Aiphile）。
