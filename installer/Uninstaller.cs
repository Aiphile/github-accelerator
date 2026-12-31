// 网络加速器 · 原生版 卸载程序（Windows，per-user 安装版卸载程序，无需管理员权限）
// 行为：
//   1) 如本目录的加速器正在运行：向原生主窗口发 WM_CLOSE 让它还原代理、Git 与托盘后退出，失败则只结束本目录的进程
//   2) 还原系统代理与 Git 代理（仅当当前代理确实指向本程序 127.0.0.1:17890）
//   3) 删除指向本目录程序的桌面 / 开始菜单快捷方式、开机自启项、Windows「应用和功能」卸载项
//   4) 复制自身到 %TEMP% 后退出，临时副本等待本进程退出后删除整个安装目录并自删
// 命令行（自动化测试/静默卸载）：卸载程序.exe /quiet
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("网络加速器 原生版 卸载程序")]
[assembly: AssemblyDescription("Network accelerator native edition uninstaller")]
[assembly: AssemblyProduct("网络加速器 原生版")]
[assembly: AssemblyCompany("Aiphile")]
[assembly: AssemblyCopyright("MIT License")]
[assembly: AssemblyVersion("2.2.0.0")] // preflight-audit:ignore (version, not an IPv4 address)
[assembly: AssemblyFileVersion("2.2.0.0")] // preflight-audit:ignore (version, not an IPv4 address)

namespace GitHubAcceleratorNativeUninstaller
{
    internal static class Program
    {
        private const string ProxyServerSelf = "127.0.0.1:17890";
        private const string ProxyPortSelf = ":17890";
        private const string UninstallRegPath = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\GitHubAcceleratorNative";
        private const string InetRegPath = @"Software\Microsoft\Windows\CurrentVersion\Internet Settings";
        private static readonly string LogFile = Path.Combine(Path.GetTempPath(), "gha-uninstall.log");

        [DllImport("wininet.dll", SetLastError = true)]
        private static extern bool InternetSetOption(IntPtr hInternet, int dwOption, IntPtr lpBuffer, int dwBufferLength);

        private static void Log(string msg)
        {
            try
            {
                File.AppendAllText(LogFile, DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + " " + msg + "\r\n", Encoding.UTF8);
            }
            catch { }
        }

        [STAThread]
        private static int Main(string[] args)
        {
            bool isCleanup = args != null && args.Length >= 3 && string.Equals(args[0], "/clean", StringComparison.OrdinalIgnoreCase);
            if (!isCleanup)
            {
                try { File.WriteAllText(LogFile, "", Encoding.UTF8); } catch { }
            }
            if (isCleanup)
            {
                int parentPid = 0;
                int.TryParse(args[2], out parentPid);
                return CleanupMode(args[1], parentPid);
            }

            bool quiet = false;
            if (args != null)
            {
                foreach (string a in args)
                {
                    if (string.Equals(a, "/quiet", StringComparison.OrdinalIgnoreCase) ||
                        string.Equals(a, "/silent", StringComparison.OrdinalIgnoreCase)) quiet = true;
                }
            }

            string baseDir = AppDomain.CurrentDomain.BaseDirectory.TrimEnd('\\');
            Log("uninstall start dir=" + baseDir + " quiet=" + quiet);
            string exePath = Path.Combine(baseDir, "网络加速器.exe");
            string uninstallerPath = Path.Combine(baseDir, "卸载程序.exe");

            if (!LooksLikeInstallDir(baseDir))
            {
                Log("refuse: not an install dir");
                if (!quiet)
                    MessageBox.Show("没有在当前文件夹里找到网络加速器 原生版。\r\n请把「卸载程序.exe」放回网络加速器的安装文件夹后再运行。",
                        "网络加速器 原生版", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return 1;
            }

            if (!quiet)
            {
                DialogResult r = MessageBox.Show(
                    "确定要卸载网络加速器 原生版吗？\r\n\r\n" +
                    "• 如果加速器正在运行，会先让它完整退出并还原系统代理与 Git 配置\r\n" +
                    "• 删除桌面 / 开始菜单快捷方式、开机自启和卸载登记项\r\n" +
                    "• 最后删除整个程序文件夹（含 runtime 日志与偏好）：\r\n" + baseDir + "\r\n\r\n" +
                    "你的浏览器、Git、桌面文件不受影响。",
                    "卸载网络加速器 原生版", MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2);
                if (r != DialogResult.Yes) return 0;
            }

            // 1) 关闭本目录正在运行的加速器（只针对本目录的 exe，避免误杀另一份拷贝）
            List<Process> mine = FindProcessesByPath(exePath);
            if (mine.Count > 0)
            {
                Log("app running, count=" + mine.Count + " -> WM_CLOSE native main window");
                TryRequestShutdown(mine);
                if (!WaitProcessesExit(mine, 12000))
                {
                    Log("graceful exit timeout, kill remaining");
                    foreach (Process p in mine)
                    {
                        try { if (!p.HasExited) p.Kill(); } catch { }
                    }
                    WaitProcessesExit(mine, 3000);
                }
            }
            Thread.Sleep(300);

            bool otherRunning = false;
            try
            {
                string selfName = Path.GetFileName(exePath);
                string myFull = NormalizePath(exePath);
                foreach (Process p in Process.GetProcesses())
                {
                    try
                    {
                        string path = SafeProcessPath(p);
                        if (string.IsNullOrEmpty(path)) continue;
                        if (!string.Equals(Path.GetFileName(path), selfName, StringComparison.OrdinalIgnoreCase)) continue;
                        if (!string.Equals(NormalizePath(path), myFull, StringComparison.OrdinalIgnoreCase))
                        {
                            otherRunning = true;
                            break;
                        }
                    }
                    catch { }
                }
            }
            catch { }

            // 2) 还原系统代理 / Git 代理（另一份拷贝在跑时不要动它的网络配置）
            if (!otherRunning)
            {
                try { RestoreSystemProxy(baseDir); } catch (Exception ex) { Log("RestoreSystemProxy err: " + ex.Message); }
                try { RestoreGitProxy(baseDir); } catch (Exception ex) { Log("RestoreGitProxy err: " + ex.Message); }
            }
            else Log("another accelerator copy is running, skip network restore");

            // 3) 清理自启、快捷方式、卸载登记项（都只处理确实指向本目录的项）
            try { RemoveAutostart(baseDir, exePath); } catch (Exception ex) { Log("RemoveAutostart err: " + ex.Message); }
            try { RemoveShortcuts(baseDir, exePath, uninstallerPath); } catch (Exception ex) { Log("RemoveShortcuts err: " + ex.Message); }
            try { RemoveUninstallRegistry(baseDir); } catch (Exception ex) { Log("RemoveUninstallRegistry err: " + ex.Message); }

            // 4) 复制到 %TEMP% 后退出，由临时副本删除本目录并自删
            try
            {
                string selfExe = Assembly.GetExecutingAssembly().Location;
                string tempExe = Path.Combine(Path.GetTempPath(), "gha-uninstall-" + Guid.NewGuid().ToString("N").Substring(0, 10) + ".exe");
                File.Copy(selfExe, tempExe, true);
                ProcessStartInfo psi = new ProcessStartInfo(tempExe,
                    "/clean \"" + baseDir + "\" " + Process.GetCurrentProcess().Id);
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WorkingDirectory = Path.GetTempPath();
                Process.Start(psi);
                Log("cleanup helper started: " + tempExe);
                return 0;
            }
            catch (Exception ex)
            {
                Log("spawn cleanup failed: " + ex);
                if (!quiet)
                    MessageBox.Show("无法启动清理进程：" + ex.Message, "网络加速器 原生版", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }
        }

        private static bool LooksLikeInstallDir(string dir)
        {
            if (string.IsNullOrEmpty(dir)) return false;
            string root = Path.GetPathRoot(dir);
            if (string.IsNullOrEmpty(root)) return false;
            if (string.Equals(NormalizePath(dir), NormalizePath(root), StringComparison.OrdinalIgnoreCase)) return false;
            if (Directory.Exists(Path.Combine(dir, "resources"))) return true;
            if (File.Exists(Path.Combine(dir, "网络加速器.exe"))) return true;
            if (File.Exists(Path.Combine(dir, "github-accelerator.exe"))) return true;
            if (File.Exists(Path.Combine(dir, "使用说明.txt"))) return true;
            if (File.Exists(Path.Combine(dir, "便携版说明.txt"))) return true;
            try
            {
                if (Directory.GetFiles(dir, "*.dll").Length > 0) return true;
            }
            catch { }
            return false;
        }

        private static string NormalizePath(string p)
        {
            try { return Path.GetFullPath(p).TrimEnd('\\'); } catch { return (p ?? "").TrimEnd('\\'); }
        }

        private static string SafeProcessPath(Process p)
        {
            try { return p.MainModule.FileName; } catch { return null; }
        }

        private static List<Process> FindProcessesByPath(string exePath)
        {
            List<Process> list = new List<Process>();
            string want = NormalizePath(exePath);
            try
            {
                foreach (Process p in Process.GetProcesses())
                {
                    try
                    {
                        string path = SafeProcessPath(p);
                        if (!string.IsNullOrEmpty(path) && string.Equals(NormalizePath(path), want, StringComparison.OrdinalIgnoreCase))
                            list.Add(p);
                    }
                    catch { }
                }
            }
            catch { }
            return list;
        }

        // 原生版没有 HTTP 面板：向主窗口发 WM_CLOSE，走完整的「还原代理/Git → 移除托盘/悬浮球 → 退出」
        private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
        [DllImport("user32.dll")] private static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
        [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
        [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int n);
        [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

        private static void TryRequestShutdown(List<Process> mine)
        {
            foreach (Process p in mine)
            {
                try
                {
                    uint pid = (uint)p.Id;
                    EnumWindows(delegate(IntPtr h, IntPtr l)
                    {
                        uint wp; GetWindowThreadProcessId(h, out wp);
                        if (wp != pid) return true;
                        StringBuilder sb = new StringBuilder(128);
                        GetClassName(h, sb, 128);
                        if (string.Equals(sb.ToString(), "GitHubAcceleratorNativeMainWnd", StringComparison.Ordinal))
                        {
                            PostMessage(h, 0x0010, IntPtr.Zero, IntPtr.Zero); // WM_CLOSE
                        }
                        return true;
                    }, IntPtr.Zero);
                }
                catch { /* 进程可能已退出 */ }
            }
        }

        private static bool WaitProcessesExit(List<Process> procs, int timeoutMs)
        {
            int waited = 0;
            while (waited < timeoutMs)
            {
                bool any = false;
                foreach (Process p in procs)
                {
                    try { if (!p.HasExited) { any = true; break; } } catch { }
                }
                if (!any) return true;
                Thread.Sleep(200);
                waited += 200;
            }
            return false;
        }

        // ---------------- 代理还原 ----------------
        private sealed class StateBackup
        {
            public bool HasSystem;
            public bool SysEnable;
            public string SysServer = "";
            public string SysOverride = "";
            public bool HasGit;
            public string GitHttp = "";
            public string GitHttps = "";
        }

        private static StateBackup ReadStateBackup(string baseDir)
        {
            StateBackup b = new StateBackup();
            string statePath = Path.Combine(Path.Combine(baseDir, "runtime"), "state.json");
            if (!File.Exists(statePath)) return b;
            try
            {
                string txt = File.ReadAllText(statePath, Encoding.UTF8);
                if (string.IsNullOrEmpty(txt.Trim()) || txt.Trim() == "{}") return b;
                JavaScriptSerializer ser = new JavaScriptSerializer();
                Dictionary<string, object> root = ser.Deserialize<Dictionary<string, object>>(txt);
                object sysObj, gitObj;
                if (root != null && root.TryGetValue("sysProxyBackup", out sysObj) && sysObj is Dictionary<string, object>)
                {
                    Dictionary<string, object> s = (Dictionary<string, object>)sysObj;
                    object v;
                    b.HasSystem = true;
                    b.SysEnable = s.TryGetValue("enable", out v) && v != null && Convert.ToBoolean(v);
                    b.SysServer = s.TryGetValue("server", out v) && v != null ? Convert.ToString(v) : "";
                    b.SysOverride = s.TryGetValue("override", out v) && v != null ? Convert.ToString(v) : "";
                }
                if (root != null && root.TryGetValue("gitProxyBackup", out gitObj) && gitObj is Dictionary<string, object>)
                {
                    Dictionary<string, object> g = (Dictionary<string, object>)gitObj;
                    object v;
                    b.HasGit = true;
                    b.GitHttp = g.TryGetValue("http", out v) && v != null ? Convert.ToString(v) : "";
                    b.GitHttps = g.TryGetValue("https", out v) && v != null ? Convert.ToString(v) : "";
                }
            }
            catch (Exception ex) { Log("ReadStateBackup err: " + ex.Message); }
            return b;
        }

        private static bool IsOurProxy(string server)
        {
            if (string.IsNullOrEmpty(server)) return false;
            return server.IndexOf(ProxyServerSelf, StringComparison.OrdinalIgnoreCase) >= 0 ||
                   server.IndexOf(ProxyPortSelf, StringComparison.OrdinalIgnoreCase) >= 0;
        }

        private static void RestoreSystemProxy(string baseDir)
        {
            using (RegistryKey key = Registry.CurrentUser.OpenSubKey(InetRegPath, true))
            {
                if (key == null) return;
                object enObj = key.GetValue("ProxyEnable");
                int enable = enObj == null ? 0 : Convert.ToInt32(enObj);
                string server = Convert.ToString(key.GetValue("ProxyServer") ?? "");
                if (enable == 0 || !IsOurProxy(server))
                {
                    Log("system proxy not pointing to us, skip restore (enable=" + enable + " server=" + server + ")");
                    return;
                }
                StateBackup b = ReadStateBackup(baseDir);
                if (b.HasSystem && !IsOurProxy(b.SysServer))
                {
                    key.SetValue("ProxyEnable", b.SysEnable ? 1 : 0, RegistryValueKind.DWord);
                    key.SetValue("ProxyServer", b.SysServer ?? "", RegistryValueKind.String);
                    key.SetValue("ProxyOverride", b.SysOverride ?? "", RegistryValueKind.String);
                    Log("system proxy restored from backup enable=" + b.SysEnable + " server=" + b.SysServer);
                }
                else
                {
                    key.SetValue("ProxyEnable", 0, RegistryValueKind.DWord);
                    key.SetValue("ProxyServer", "", RegistryValueKind.String);
                    key.SetValue("ProxyOverride", "127.0.0.1;<local>", RegistryValueKind.String);
                    Log("system proxy force disabled (no backup)");
                }
            }
            try
            {
                InternetSetOption(IntPtr.Zero, 39, IntPtr.Zero, 0); // SETTINGS_CHANGED
                InternetSetOption(IntPtr.Zero, 37, IntPtr.Zero, 0); // REFRESH
            }
            catch { }
        }

        private static string FindGit()
        {
            string[] candidates = new string[]
            {
                Environment.ExpandEnvironmentVariables(@"%ProgramFiles%\Git\cmd\git.exe"),
                Environment.ExpandEnvironmentVariables(@"%ProgramFiles(x86)%\Git\cmd\git.exe"),
                Environment.ExpandEnvironmentVariables(@"%LOCALAPPDATA%\Programs\Git\cmd\git.exe"),
                "git",
            };
            foreach (string c in candidates)
            {
                if (c == "git" || File.Exists(c)) return c;
            }
            return null;
        }

        private static string RunGit(string git, string args, out int exitCode)
        {
            exitCode = -1;
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo(git, args);
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.RedirectStandardOutput = true;
                psi.RedirectStandardError = true;
                psi.WorkingDirectory = Path.GetTempPath();
                using (Process p = Process.Start(psi))
                {
                    string stdout = p.StandardOutput.ReadToEnd();
                    p.StandardError.ReadToEnd();
                    if (!p.WaitForExit(6000))
                    {
                        try { p.Kill(); } catch { }
                        return "";
                    }
                    exitCode = p.ExitCode;
                    return (stdout ?? "").Trim();
                }
            }
            catch { return ""; }
        }

        private static void RestoreGitProxy(string baseDir)
        {
            string git = FindGit();
            if (git == null) return;
            int code;
            string http = RunGit(git, "config --global --get http.proxy", out code);
            string https = RunGit(git, "config --global --get https.proxy", out code);
            bool ours = IsOurProxy(http) || IsOurProxy(https);
            if (!ours)
            {
                Log("git proxy not pointing to us, skip (http=" + http + " https=" + https + ")");
                return;
            }
            StateBackup b = ReadStateBackup(baseDir);
            RestoreGitKey(git, "http.proxy", b.HasGit ? b.GitHttp : "");
            RestoreGitKey(git, "https.proxy", b.HasGit ? b.GitHttps : "");
            Log("git proxy restored");
        }

        private static void RestoreGitKey(string git, string key, string val)
        {
            int code;
            if (IsOurProxy(val)) val = "";
            if (!string.IsNullOrEmpty(val))
            {
                RunGit(git, "config --global " + key + " \"" + val.Replace("\"", "") + "\"", out code);
            }
            else
            {
                RunGit(git, "config --global --unset " + key, out code);
            }
        }

        // ---------------- 自启 / 快捷方式 / 卸载登记 ----------------
        private static void RemoveAutostart(string baseDir, string exePath)
        {
            string normExe = NormalizePath(exePath);
            using (RegistryKey run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run", true))
            {
                if (run != null)
                {
                    List<string> remove = new List<string>();
                    foreach (string name in run.GetValueNames())
                    {
                        string val = Convert.ToString(run.GetValue(name) ?? "");
                        if (val.IndexOf(normExe, StringComparison.OrdinalIgnoreCase) >= 0 ||
                            val.IndexOf(NormalizePath(baseDir) + "\\", StringComparison.OrdinalIgnoreCase) >= 0)
                            remove.Add(name);
                    }
                    foreach (string name in remove)
                    {
                        try { run.DeleteValue(name, false); Log("autostart removed: " + name); } catch { }
                        try
                        {
                            using (RegistryKey approved = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run", true))
                            {
                                if (approved != null) approved.DeleteValue(name, false);
                            }
                        }
                        catch { }
                    }
                }
            }
        }

        private static string ShortcutTarget(string lnkPath)
        {
            try
            {
                if (!File.Exists(lnkPath)) return null;
                Type shellType = Type.GetTypeFromProgID("WScript.Shell");
                if (shellType == null) return null;
                object shell = Activator.CreateInstance(shellType);
                object sc = shellType.InvokeMember("CreateShortcut", BindingFlags.InvokeMethod, null, shell, new object[] { lnkPath });
                if (sc == null) return null;
                object target = sc.GetType().InvokeMember("TargetPath", BindingFlags.GetProperty, null, sc, null);
                return target == null ? null : target.ToString();
            }
            catch { return null; }
        }

        private static void TryDeleteShortcutIfOurs(string lnkPath, string baseDir, string[] allowedTargets)
        {
            try
            {
                if (!File.Exists(lnkPath)) return;
                string target = ShortcutTarget(lnkPath);
                if (string.IsNullOrEmpty(target)) return;
                string t = NormalizePath(target);
                string b = NormalizePath(baseDir) + "\\";
                bool allowed = false;
                foreach (string a in allowedTargets)
                {
                    if (string.Equals(t, NormalizePath(a), StringComparison.OrdinalIgnoreCase)) { allowed = true; break; }
                }
                // 卸载快捷方式直接指向 卸载程序.exe（或旧版启动器），只要目标在本目录且文件名匹配即可
                if (!allowed && t.StartsWith(b, StringComparison.OrdinalIgnoreCase)) allowed = true;
                if (!allowed) return;
                File.Delete(lnkPath);
                Log("shortcut removed: " + lnkPath);
            }
            catch (Exception ex) { Log("shortcut delete err " + lnkPath + ": " + ex.Message); }
        }

        private static void RemoveShortcuts(string baseDir, string exePath, string uninstallerPath)
        {
            string desktop = Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
            string programs = Environment.GetFolderPath(Environment.SpecialFolder.Programs);
            string[] allowed = new string[] { exePath, uninstallerPath };
            TryDeleteShortcutIfOurs(Path.Combine(desktop, "网络加速器 原生版.lnk"), baseDir, allowed);
            TryDeleteShortcutIfOurs(Path.Combine(programs, "网络加速器 原生版.lnk"), baseDir, allowed);
            TryDeleteShortcutIfOurs(Path.Combine(programs, "卸载网络加速器 原生版.lnk"), baseDir, allowed);
        }

        private static void RemoveUninstallRegistry(string baseDir)
        {
            using (RegistryKey k = Registry.CurrentUser.OpenSubKey(UninstallRegPath, false))
            {
                if (k == null) return;
                string loc = Convert.ToString(k.GetValue("InstallLocation") ?? "");
                if (string.IsNullOrEmpty(loc) ||
                    !string.Equals(NormalizePath(loc), NormalizePath(baseDir), StringComparison.OrdinalIgnoreCase))
                {
                    Log("uninstall registry belongs to another install (" + loc + "), skip");
                    return;
                }
            }
            Registry.CurrentUser.DeleteSubKeyTree(UninstallRegPath, false);
            Log("uninstall registry removed");
        }

        // ---------------- 临时副本：等主进程退出后删目录并自删 ----------------
        private static int CleanupMode(string dir, int parentPid)
        {
            try
            {
                if (parentPid > 0)
                {
                    try
                    {
                        Process parent = Process.GetProcessById(parentPid);
                        parent.WaitForExit(12000);
                    }
                    catch { /* 已退出 */ }
                }
            }
            catch { }
            Environment.CurrentDirectory = Path.GetTempPath();
            Thread.Sleep(350);

            string target = NormalizePath(dir);
            bool removed = false;
            for (int i = 0; i < 100; i++)
            {
                if (!Directory.Exists(target)) { removed = true; break; }
                try
                {
                    // 先清只读属性，再递归删除
                    foreach (string f in Directory.GetFiles(target, "*", SearchOption.AllDirectories))
                    {
                        try { File.SetAttributes(f, FileAttributes.Normal); } catch { }
                    }
                    Directory.Delete(target, true);
                    removed = true;
                    break;
                }
                catch { }
                Thread.Sleep(300);
            }
            Log("cleanup " + target + " removed=" + removed);
            SelfDelete(removed);
            return removed ? 0 : 1;
        }

        private static void SelfDelete(bool deleteLog)
        {
            try
            {
                string self = Assembly.GetExecutingAssembly().Location;
                string cmd = "/c ping -n 2 127.0.0.1 >nul & del /f /q \"" + self + "\"";
                if (deleteLog) cmd += " \"" + LogFile + "\"";
                ProcessStartInfo psi = new ProcessStartInfo("cmd.exe", cmd);
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                psi.WindowStyle = ProcessWindowStyle.Hidden;
                psi.WorkingDirectory = Path.GetTempPath();
                Process.Start(psi);
            }
            catch { }
        }
    }
}