# 安全政策 / Security Policy

## 支持范围 / Supported versions

仅最新发布版本获得安全修复。

## 漏洞反馈 / Reporting a vulnerability

如发现安全问题，请通过 GitHub 仓库的 **Security → Report a vulnerability** 私密渠道提交，不要在公开 Issue 中披露细节。

Please report security issues privately via **Security → Report a vulnerability**. Do not disclose details in public issues.

## 隐私说明 / Privacy statement

- 本工具是 Windows 本地 TCP 转发程序：不安装根证书、不解密传输层安全协议（TLS, Transport Layer Security），无法读取账号、密码或传输内容。
- 流量经本地隧道直达目标站点，不经过第三方服务器；只对配置中列出的 GitHub、学术文献与 USDA 域名做节点优选。
- 下载吞吐探测只读取 GitHub 公开仓库源码包的开头一小段（每个候选 ≤ 1.2 MB，读完即断开），用于比较各节点的下载速度，不发送任何用户数据、不记录下载内容。
- 无账号体系、无遥测、无统计埋点。浏览器配置、访问日志、代理状态与进程号仅在用户本机的 `runtime/` 下生成，已由 `.gitignore` 排除，不进入本仓库。
- 托盘图标由系统自带的 Windows PowerShell 承载（`src/tray-agent.ps1`，仅使用 .NET Framework 的 WinForms 与 Win32 窗口调用）。它只做三件事：显示托盘图标与菜单、按窗口标题与窗口进程 PID 定位本程序自己的面板窗口并切换显示与隐藏、每 0.8 秒向本机 `127.0.0.1:17891` 取一次命令。它不联网、不写文件、不读取用户数据，主进程退出后同步退出。
- 发布附件 `github-accelerator-setup-v*.exe` 与 `github-accelerator-portable-v*.zip` 由本仓库源码与 Node.js 官方 Windows 运行时构建；安装程序仅解压到当前用户目录并创建快捷方式，无需管理员权限、不注册系统服务、不采集任何数据。
- 面板中的外部链接均为公开 HTTPS 地址，不含账号或令牌。

## 发布前审计说明 / Pre-release audit notes

发布前已运行三项独立扫描：发布前脱敏体检（publish-preflight）、隐私审核（preflight-privacy-leak-audit）与上线审计（launch-audit），并对发布附件运行压缩包/二进制展开审计（bundle_audit）。命中项逐条核验结论如下：

- `src/config.js` 与 `src/resolver.js` 中的公网 IP 是目标服务的公开边缘节点：GitHub / Azure（20.x、140.82.x）、GitHub Pages（185.199.x）、Cloudflare anycast（104.x、162.159.x、188.114.x、172.67.x）以及 USDA NASS 政府云（20.140.x 段）。它们作为域名解析不可用时的种子地址，是程序正常运行所必需的功能性数据，不是维护者或使用者的个人信息；替换会破坏连接，因此保留原文。
- `src/web/app.js` 内置引导教程中的示例节点 IP（GitHub 20.247.166.64、codeload 20.205.243.165、PNAS 104.18.33.155、USDA 20.140.48.70）与上述种子地址同源，是界面演示用的公开服务地址，不是个人信息。
- `src/main.js` 注释中的 `57.155.x.x` 是实测中「TCP 可连但实际无响应」的问题节点示例，用于说明为何验证不能只看 CONNECT 状态码；它是公开网络地址，不是个人信息，保留作为缺陷复现依据。
- `127.0.0.1` 为本地代理绑定地址，`10.*` / `172.16.*` / `192.168.*` 为系统代理绕过规则，均非敏感地址。
- `C:\Program Files\...` 等为 Chrome、Edge 与 Windows 系统组件的标准安装路径，不是个人家目录或本机私有路径。
- 未发现私钥、令牌、硬编码口令、真实手机号或身份证号、个人用户名与家目录路径。
