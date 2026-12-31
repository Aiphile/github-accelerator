# Security Policy / 安全政策

## Supported versions / 支持范围

仅最新发布的 Windows 原生版（当前 v2.2.0）获得安全修复；旧 Electron 桌面版（v1.7.1）已停止维护并退役，不再提供安全更新。

## Reporting a vulnerability / 漏洞反馈

如发现安全问题，请通过本仓库 GitHub 的 **Security → Report a vulnerability** 私密渠道提交，不要在公开 Issue 中披露细节。

Please report security issues privately via **Security → Report a vulnerability**. Do not disclose details in public issues.

## Privacy statement / 隐私说明

- 本软件是 Windows 本地网络加速器（C++ + Direct2D 原生实现，唯一在维护的桌面版），不安装根证书、不解密 TLS、不经过第三方服务器，只做本地 TCP 转发与白名单站点的线路优选。
- 无统计埋点、无账号体系、无自动上传：日志（`app.log`）、偏好（`prefs.json`）、代理备份（`state.json`）只写程序同目录的 `runtime\` 文件夹。
- 只提供安装版（v2.1.0 起不再发布便携包），只写当前用户范围：默认目录 `%LOCALAPPDATA%\Programs\GitHubAcceleratorNative`、桌面/开始菜单快捷方式与 `HKCU\...\Uninstall\GitHubAcceleratorNative` 卸载登记项；随包提供 `卸载程序.exe`，会先关闭正在运行的实例并还原系统代理与 Git，再删除程序文件夹与上述所有痕迹。
- 源码中出现的公网 IP 属于 `src/config.h` 中 GitHub 等公开站点的 DoH 解析/种子节点与白名单域名，是软件正常运行所需的公开网络信息，不是维护者私密基础设施地址。
- 仓库已按 `safe-github-open-source` 流程完成发布前隐私脱敏、隐私审核、Launch Audit、二进制包审计与远端复核；审计中出现的邮箱/路径/IP 命中均逐条核验，非真实个人敏感信息。

## 使用边界

本工具只对白名单内的公开站点做线路优选，不提供代理服务，不提供跨境信道，不改变网络连通性；请遵守所在地法律法规与目标站点使用条款。
