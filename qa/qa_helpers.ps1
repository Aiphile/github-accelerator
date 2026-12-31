#requires -Version 5.1
# 原生版真机 QA 辅助函数：统一 DPI aware + 物理像素坐标，EnumWindows 按 PID/类名定位主窗口与悬浮球
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Text;
public class QaNative {
  [DllImport("user32.dll")] public static extern bool SetThreadDpiAwarenessContext(IntPtr ctx);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr l);
  public delegate bool EnumWindowsProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder sb, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h, StringBuilder sb, int n);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  public static void SetDpiAware() { SetThreadDpiAwarenessContext(new IntPtr(-4)); }
  public static string Cls(IntPtr h) { var sb = new StringBuilder(256); GetClassName(h, sb, 256); return sb.ToString(); }
  public static string Txt(IntPtr h) { var sb = new StringBuilder(512); GetWindowText(h, sb, 512); return sb.ToString(); }
}
'@
[void][QaNative]::SetDpiAware()

function Get-WindowsByPid([int]$ProcessId) {
  $list = New-Object System.Collections.ArrayList
  [void][QaNative]::EnumWindows({ param($h,$l)
      $p = 0; [void][QaNative]::GetWindowThreadProcessId($h, [ref]$p)
      if ($p -eq $ProcessId) {
        $r = New-Object QaNative+RECT
        [void][QaNative]::GetWindowRect($h, [ref]$r)
        [void]$list.Add([pscustomobject]@{
          Hwnd = $h; Class = [QaNative]::Cls($h); Title = [QaNative]::Txt($h); Visible = [QaNative]::IsWindowVisible($h);
          X = $r.Left; Y = $r.Top; W = $r.Right - $r.Left; H = $r.Bottom - $r.Top
        })
      }
      return $true }, [IntPtr]::Zero) | Out-Null
  return $list
}

function Get-NativeWindow([int]$ProcessId, [string]$ClassName) {
  $w = Get-WindowsByPid $ProcessId | Where-Object { $_.Class -eq $ClassName } | Select-Object -First 1
  if (-not $w) { throw "找不到窗口 class=$ClassName pid=$ProcessId" }
  return $w
}

function Send-ClientClick([IntPtr]$Hwnd, [int]$X, [int]$Y, [string]$Button = 'left') {
  $lp = [IntPtr](($Y -shl 16) -bor ($X -band 0xFFFF))
  if ($Button -eq 'right') {
    [void][QaNative]::PostMessage($Hwnd, 0x0204, [IntPtr]2, $lp)
  } else {
    $wp = [IntPtr]1
    [void][QaNative]::SendMessage($Hwnd, 0x0200, [IntPtr]0, $lp)
    [void][QaNative]::SendMessage($Hwnd, 0x0201, $wp, $lp)
    [void][QaNative]::SendMessage($Hwnd, 0x0202, [IntPtr]0, $lp)
  }
}

function Save-WindowPng([IntPtr]$Hwnd, [string]$Path) {
  $r = New-Object QaNative+RECT
  [void][QaNative]::GetWindowRect($Hwnd, [ref]$r)
  $w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
  $bmp = New-Object System.Drawing.Bitmap $w, $h
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $hdc = $g.GetHdc()
  [void][QaNative]::PrintWindow($Hwnd, $hdc, 2)
  $g.ReleaseHdc($hdc); $g.Dispose()
  $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}

function Save-ScreenRegion([int]$X, [int]$Y, [int]$W, [int]$H, [string]$Path) {
  $bmp = New-Object System.Drawing.Bitmap $W, $H
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($X, $Y, 0, 0, (New-Object System.Drawing.Size $W, $H))
  $g.Dispose()
  $bmp.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}

function Wait-AppReady([int]$ProcessId, [int]$TimeoutSec = 25) {
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  while ((Get-Date) -lt $deadline) {
    try {
      $w = Get-NativeWindow $ProcessId 'GitHubAcceleratorNativeMainWnd'
      if ($w.Visible) { return $w }
    } catch {}
    Start-Sleep -Milliseconds 500
  }
  throw "等待主窗口超时 pid=$ProcessId"
}
