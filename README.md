# 网络加速器

Windows 本地网络加速器，面向 GitHub、16 个实测偏慢的学术文献站，以及 USDA 农业报告站。

双击即用：打开软件自动开启加速，关闭窗口自动停止并还原系统代理与 Git 配置。免证书、免管理员，只做本地 TCP 转发，TLS 始终由浏览器端到端完成。

## 功能

- **GitHub 全站**：主页、API、Release 下载、源码包、头像与图片代理。
- **文献资源导航**：GitHub 主站、Docs、REST API、Trending 与 16 个学术站、USDA 报告站，点击后在加速器独立窗口中打开并强制走本地代理，不依赖外部浏览器刷新系统代理。
- **16 个学术文献站**：bioRxiv、medRxiv、DOAJ、CORE、OpenAlex、Crossref、PNAS、ACM DL、Taylor & Francis、剑桥学术、NEJM、BMJ、ASCE、ProQuest、Frontiers、PLOS。
- **USDA 报告站**：ESMIS、WASDE、NASS、Quick Stats、PSD、出口销售周报。
- **节点优选**：并发测速，按「证书有效 + 后端服务正确 + 实测延迟最低」三道校验选节点；新解析 IP 与历史种子交错探测，避免 GitHub 轮换边缘 IP 后仍只试旧地址。
- **网络急救**：主程序被强杀或崩溃后，系统代理可能残留；面板右上角「网络急救」可一键清除，或重新打开程序恢复。不设后台守护，异常退出后由用户手动处理。
- **内置引导**：首次打开自动展示一次（看过即不再自动弹，直接关窗口也算），之后可点顶栏「? 引导」随时重看。
- **Git 命令行**：自动写入代理，退出时还原。

## 下载安装（推荐）

从 [Releases](https://github.com/Aiphile/github-accelerator/releases) 下载最新的
`github-accelerator-setup-v*.exe` 安装程序（Windows 10/11 64 位），双击按提示安装；
安装完成后桌面和开始菜单会出现「网络加速器」快捷方式。

也可以下载 `github-accelerator-portable-v*.zip` 便携版，解压后双击「启动器.vbs」运行。

安装版与便携版均已内置 Node.js 运行时，免管理员权限，无需自行配置 Node.js。
需要系统已安装 Chrome 或 Edge 浏览器（用于显示面板）。详细步骤见「使用说明.txt」与压缩包内的「便携版说明.txt」。

## 使用

见 [使用说明.txt](使用说明.txt)。

## 从源码运行

需要 Node.js 18 或更高版本。项目只使用 Node 内置模块，没有 npm 依赖。

```powershell
node src\main.js
```

启动后监听：

- `127.0.0.1:17890`：本地代理
- `127.0.0.1:17891`：面板

也可以使用 `_build/` 下的脚本生成桌面快捷方式与开机自启模板。

## 目录

```text
src/          # 主程序、代理、解析、系统代理与窗口管理
_build/       # 图标、启动器、安装器源码与打包脚本
使用说明.txt   # 面向使用者的完整说明
app.ico       # 应用图标
```

`runtime/` 是本机运行时与生成物目录（Node、浏览器配置、日志、状态），不纳入版本控制。

## 边界

本工具解决的是「同一域名下选错 IP、绕远路」的问题，不改变网络连通性。

不能加速 Google、维基百科、YouTube、Semantic Scholar、HuggingFace 等被 SNI 阻断或直连已足够快的站点；它不是翻墙工具。

## 隐私

- 不安装根证书，不解密 TLS，看不到账号、密码与传输内容。
- 流量只经过本地隧道直达目标站点，不经过第三方服务器。
- 关闭窗口即停止代理并还原系统设置。

## 开源前

浏览器配置、日志、状态与含本机路径的自启模板等运行时隐私文件不纳入项目；`runtime/`、`downloads/` 与本地笔记均由 `.gitignore` 排除。
