# -*- coding: utf-8 -*-
"""生成启动器（VBS，UTF-16LE+BOM，Windows 脚本宿主原生支持中文）"""
import io, os

VBS = r'''Option Explicit
' ============================================================
'  GitHub 加速器 —— 启动器
'  双击桌面快捷方式调用本脚本：无窗口启动主程序
'  关闭程序界面窗口 = 自动停止加速并还原所有系统设置
' ============================================================
Dim fso, sh, baseDir, mainJs, nodeExe, cmd
Set fso = CreateObject("Scripting.FileSystemObject")
Set sh  = CreateObject("WScript.Shell")

baseDir = fso.GetParentFolderName(WScript.ScriptFullName)
mainJs  = baseDir & "\src\main.js"

If Not fso.FileExists(mainJs) Then
  MsgBox "程序文件缺失：" & vbCrLf & mainJs & vbCrLf & vbCrLf & _
         "请确认程序目录完整，或重新下载。", 16, "GitHub 加速器"
  WScript.Quit 1
End If

nodeExe = FindNode()
If nodeExe = "" Then
  MsgBox "未找到 Node.js 运行环境。" & vbCrLf & vbCrLf & _
         "本程序需要 Node.js 16 或更高版本。" & vbCrLf & _
         "请访问 https://nodejs.org 下载安装后，重新双击快捷方式。" & vbCrLf & vbCrLf & _
         "若已安装但仍提示此消息，请在程序目录下新建 node-path.txt，" & vbCrLf & _
         "把 node.exe 的完整路径写进去后保存。", 16, "GitHub 加速器"
  WScript.Quit 1
End If

sh.CurrentDirectory = baseDir
cmd = """" & nodeExe & """ """ & mainJs & """"
On Error Resume Next
sh.Run cmd, 0, False
If Err.Number <> 0 Then
  MsgBox "启动失败：" & Err.Description, 16, "GitHub 加速器"
End If
WScript.Quit 0

' ------------------------------------------------------------
' 查找 node.exe：手动指定 > 常规安装位置 > 便携目录 > 系统 PATH
' ------------------------------------------------------------
Function FindNode()
  Dim cands, i, txt, p, root, verDir, exe, newest, newestTime, execObj
  FindNode = ""

  ' 1) 用户手动指定（node-path.txt 写入 node.exe 完整路径）
  If fso.FileExists(baseDir & "\node-path.txt") Then
    On Error Resume Next
    txt = Trim(fso.OpenTextFile(baseDir & "\node-path.txt", 1).ReadAll)
    If Err.Number = 0 Then
      If Len(txt) > 0 Then
        If fso.FileExists(txt) Then
          FindNode = txt
          On Error GoTo 0
          Exit Function
        End If
      End If
    End If
    Err.Clear
    On Error GoTo 0
  End If

  ' 2) 常规安装位置
  cands = Array( _
    sh.ExpandEnvironmentStrings("%ProgramFiles%") & "\nodejs\node.exe", _
    sh.ExpandEnvironmentStrings("%ProgramFiles(x86)%") & "\nodejs\node.exe", _
    sh.ExpandEnvironmentStrings("%LOCALAPPDATA%") & "\Programs\nodejs\node.exe", _
    sh.ExpandEnvironmentStrings("%APPDATA%") & "\nvm\node.exe", _
    sh.ExpandEnvironmentStrings("%USERPROFILE%") & "\scoop\apps\nodejs\current\node.exe")
  For i = 0 To UBound(cands)
    If fso.FileExists(cands(i)) Then
      FindNode = cands(i)
      Exit Function
    End If
  Next

  ' 3) 便携版 / WorkBuddy 自带：按版本目录取最新
  root = sh.ExpandEnvironmentStrings("%USERPROFILE%") & "\.workbuddy\binaries\node\versions"
  If fso.FolderExists(root) Then
    newest = ""
    For Each verDir In fso.GetFolder(root).SubFolders
      exe = verDir.Path & "\node.exe"
      If fso.FileExists(exe) Then
        If newest = "" Then
          newest = exe
          newestTime = fso.GetFile(exe).DateLastModified
        ElseIf fso.GetFile(exe).DateLastModified > newestTime Then
          newest = exe
          newestTime = fso.GetFile(exe).DateLastModified
        End If
      End If
    Next
    If newest <> "" Then
      FindNode = newest
      Exit Function
    End If
  End If

  ' 4) 系统 PATH 兜底
  On Error Resume Next
  Set execObj = sh.Exec("cmd /c where node.exe")
  If Err.Number = 0 Then
    txt = Trim(execObj.StdOut.ReadAll)
    If Len(txt) > 0 Then
      Dim arrLines
      arrLines = Split(txt, vbCrLf)
      p = Trim(arrLines(0))
      If fso.FileExists(p) Then FindNode = p
    End If
  End If
  Err.Clear
  On Error GoTo 0
End Function
'''

out = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), '启动器.vbs')
with io.open(out, 'w', encoding='utf-16', newline='\r\n') as f:
    f.write(VBS)
print('written:', out)
print('size:', os.path.getsize(out), 'bytes')
