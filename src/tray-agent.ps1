<#
  网络加速器 · 托盘助手（由 src/tray.js 以隐藏窗口方式启动，不要手动运行）
    powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File tray-agent.ps1
        -Port 17891 -ParentPid <主进程 PID> -IconPath <app.ico> -AppName 网络加速器

  为什么需要它：
    界面是浏览器 --app 窗口，Node 侧拿不到任何窗口句柄，
    既拦不住右上角 ×，也没法把窗口塞进右下角通知区域。
    所以由一个极轻的常驻进程负责窗口级操作。

  职责：
    1) 常驻右下角托盘图标 + 右键菜单（显示主界面 / 网络急救 / 退出程序）
    2) 应用窗口被「最小化」时自动 SW_HIDE 收进托盘，不留在任务栏
    3) 每 0.8 秒向 127.0.0.1:<Port>/api/tray/state 取一次待办命令并上报存活
    4) 主进程退出后自己退出，不留孤儿图标
#>
param(
  [int]$Port = 17891,
  [int]$ParentPid = 0,
  [string]$IconPath = '',
  [string]$AppName = '网络加速器'
)

$ErrorActionPreference = 'SilentlyContinue'

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

# 窗口枚举 / 显隐全部放在 C# 里做：scriptblock 转委托在这种长驻循环里不稳，
# 而且每次回调都新建 StringBuilder 太慢。
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;

public static class TrayWnd
{
    public delegate bool EnumProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] static extern int GetWindowThreadProcessId(IntPtr h, out int pid);

    const string APP_WINDOW_CLASS = "Chrome_WidgetWin_1";

    static IntPtr found;
    static string needle = "";
    static int wantPid;

    // 只认 Chromium 应用窗口 + 标题含「网络加速器」；已知窗口进程 PID 时再严格比对一次，
    // 避免用户自己开的浏览器标签恰好也叫这个名字时被误收。
    static bool Cb(IntPtr h, IntPtr l)
    {
        var cls = new StringBuilder(64);
        GetClassName(h, cls, 64);
        if (cls.ToString() != APP_WINDOW_CLASS) return true;

        var title = new StringBuilder(512);
        GetWindowText(h, title, 512);
        string t = title.ToString();
        if (t.Length == 0) return true;
        if (needle.Length > 0 && t.IndexOf(needle, StringComparison.Ordinal) < 0) return true;
        // 普通浏览器标签页的标题会追加「 - 个人 2 - Microsoft Edge」这类后缀，
        // 而我们的 --app 窗口标题就是页面标题本身。用「 - 」把浏览器标签窗口排除掉，
        // 否则用户自己开着一个面板标签页时，最小化会把那个窗口收走。
        if (t.IndexOf(" - ", StringComparison.Ordinal) >= 0) return true;

        int pid;
        GetWindowThreadProcessId(h, out pid);
        if (wantPid > 0 && pid != wantPid) return true;

        found = h;
        return false;
    }

    public static IntPtr FindPanel(string titlePart, int pid)
    {
        found = IntPtr.Zero;
        needle = titlePart == null ? "" : titlePart;
        wantPid = pid;
        EnumWindows(Cb, IntPtr.Zero);
        return found;
    }

    // 从最小化状态还原并前置
    public static void Show(IntPtr h)
    {
        ShowWindow(h, 9);   // SW_RESTORE
        ShowWindow(h, 5);   // SW_SHOW
        SetForegroundWindow(h);
    }

    // 先还原再隐藏：否则下次显示会卡在「最小化」状态
    public static void Hide(IntPtr h)
    {
        ShowWindow(h, 9);   // SW_RESTORE
        ShowWindow(h, 0);   // SW_HIDE
    }
}
'@

$script:winPid = 0
$script:lastBalloon = [DateTime]::MinValue
$script:exitFlag = $false
$script:notify = $null
$script:timer = $null
$script:ctx = $null
$script:itState = $null

# 本地回环调用：显式去掉代理，避免系统代理正指向本程序时把自己绕进去
function Invoke-Local([string]$path, [string]$method = 'GET') {
    try {
        $req = [System.Net.HttpWebRequest]::Create("http://127.0.0.1:$Port$path")
        $req.Method = $method
        $req.Proxy = $null
        $req.KeepAlive = $false
        $req.Timeout = 1500
        $req.ReadWriteTimeout = 1500
        if ($method -eq 'POST') { $req.ContentLength = 0 }
        $resp = $req.GetResponse()
        $sr = New-Object System.IO.StreamReader($resp.GetResponseStream(), [System.Text.Encoding]::UTF8)
        $txt = $sr.ReadToEnd()
        $sr.Dispose()
        $resp.Close()
        return $txt
    } catch {
        return $null
    }
}

function Get-PanelHwnd {
    if ($script:winPid -gt 0) {
        $h = [TrayWnd]::FindPanel($AppName, $script:winPid)
        if ($h.ToInt64() -ne 0) { return $h }
    }
    return [TrayWnd]::FindPanel($AppName, 0)
}

function Balloon([string]$title, [string]$text) {
    $now = Get-Date
    if (($now - $script:lastBalloon).TotalSeconds -lt 12) { return }
    $script:lastBalloon = $now
    try { $script:notify.ShowBalloonTip(3500, $title, $text, [System.Windows.Forms.ToolTipIcon]::Info) } catch { }
}

function Stop-Self {
    $script:exitFlag = $true
    try { if ($script:timer) { $script:timer.Stop() } } catch { }
    try { if ($script:notify) { $script:notify.Visible = $false; $script:notify.Dispose() } } catch { }
    try { if ($script:ctx) { $script:ctx.ExitThread() } } catch { }
    [System.Windows.Forms.Application]::Exit()
}

function Show-Panel {
    $h = Get-PanelHwnd
    if ($h.ToInt64() -ne 0) {
        [TrayWnd]::Show($h)
    } else {
        # 窗口已经被 × 关掉了：让主进程重开一个
        [void](Invoke-Local '/api/tray/show' 'POST')
    }
}

function Rescue-Proxy {
    [void](Invoke-Local '/api/restore' 'POST')
    Balloon '网络急救' '已清除代理残留并恢复普通上网，请重新打开网页试试。'
}

function Quit-App {
    [void](Invoke-Local '/api/tray/quit' 'POST')
    # 给主进程 0.8 秒还原系统代理与 Git 配置，再收摊
    Start-Sleep -Milliseconds 800
    Stop-Self
}

function Step {
    if ($script:exitFlag) { return }

    # 1) 主进程没了 → 立刻退出，不留孤儿图标
    if ($ParentPid -gt 0) {
        if (-not (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue)) { Stop-Self; return }
    }

    # 2) 取状态与待办命令
    $cmd = ''
    $raw = Invoke-Local '/api/tray/state'
    if ($raw) {
        try {
            $o = $raw | ConvertFrom-Json
            $cmd = [string]$o.cmd
            $script:winPid = [int]$o.winPid
            $label = [string]$o.label
            if ($label) {
                $script:notify.Text = "$AppName · $label"
                if ($script:itState) { $script:itState.Text = "状态：$label" }
            }
        } catch { }
    }

    $h = Get-PanelHwnd
    $has = $h.ToInt64() -ne 0

    # 3) 执行面板 / 托盘发来的命令
    if ($cmd -eq 'hide') {
        if ($has) { [TrayWnd]::Hide($h) }
    } elseif ($cmd -eq 'show') {
        if ($has) { [TrayWnd]::Show($h) } else { [void](Invoke-Local '/api/tray/show' 'POST') }
    } elseif ($cmd -eq 'closed') {
        Balloon '已收进托盘' '加速仍在后台运行。双击托盘图标可重新打开界面，右键可完全退出。'
    } elseif ($cmd -eq 'winfail') {
        Balloon '界面没能打开' '窗口进程还没退干净，请过几秒再双击托盘图标试一次。加速一直在运行，不受影响。'
    }

    # 4) 窗口被最小化 → 自动收进托盘（这就是「最小化进右下角」）
    if ($has -and [TrayWnd]::IsIconic($h)) {
        [TrayWnd]::Hide($h)
        Balloon '已最小化到托盘' '加速仍在后台运行。双击托盘图标可重新打开界面。'
    }
}

# ---------------- 托盘图标与菜单 ----------------
$script:notify = New-Object System.Windows.Forms.NotifyIcon
$script:notify.Text = "$AppName · 正在启动"
if ($IconPath -and (Test-Path -LiteralPath $IconPath)) {
    try { $script:notify.Icon = New-Object System.Drawing.Icon($IconPath) } catch { }
}
if (-not $script:notify.Icon) { $script:notify.Icon = [System.Drawing.SystemIcons]::Information }

$menu = New-Object System.Windows.Forms.ContextMenuStrip
$menu.ShowImageMargin = $false
$itShow = $menu.Items.Add('显示主界面')
$itShow.Font = New-Object System.Drawing.Font($itShow.Font, [System.Drawing.FontStyle]::Bold)
$script:itState = $menu.Items.Add('状态：正在读取')
$script:itState.Enabled = $false
$itRescue = $menu.Items.Add('网络急救（清除代理残留）')
[void]$menu.Items.Add((New-Object System.Windows.Forms.ToolStripSeparator))
$itQuit = $menu.Items.Add('退出程序（还原系统设置）')
$script:notify.ContextMenuStrip = $menu

$itShow.add_Click({ Show-Panel })
$itRescue.add_Click({ Rescue-Proxy })
$itQuit.add_Click({ Quit-App })
$script:notify.add_MouseDoubleClick({ Show-Panel })

[System.Windows.Forms.Application]::EnableVisualStyles()
$script:ctx = New-Object System.Windows.Forms.ApplicationContext
$script:timer = New-Object System.Windows.Forms.Timer
$script:timer.Interval = 800
$script:timer.add_Tick({ try { Step } catch { } })

$script:notify.Visible = $true
$script:timer.Start()

# 启动后立刻跑一次，让托盘提示文字尽快变准
try { Step } catch { }

[System.Windows.Forms.Application]::Run($script:ctx)

# 循环结束：确保图标被清掉
try { $script:notify.Visible = $false; $script:notify.Dispose() } catch { }
