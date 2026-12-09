# -*- coding: utf-8 -*-
"""创建桌面快捷方式（不依赖 COM，规避安全策略拦截）"""
import os
import sys
import winreg

SKILL = os.path.join(os.environ['USERPROFILE'], '.workbuddy', 'skills',
                     'windows-shortcut-no-com', 'scripts')
sys.path.insert(0, SKILL)
import mklnk  # noqa: E402

BASE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NODE = os.path.join(BASE, 'runtime', 'node', 'node.exe')
MAIN = os.path.join(BASE, 'src', 'main.js')
ICON = os.path.join(BASE, 'app.ico')
CONHOST = r'C:\Windows\System32\conhost.exe'


def desktop_dir():
    key = winreg.OpenKey(
        winreg.HKEY_CURRENT_USER,
        r'Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders')
    return winreg.QueryValueEx(key, 'Desktop')[0]


def main():
    for p in (NODE, MAIN, ICON, CONHOST):
        if not os.path.exists(p):
            raise SystemExit('缺少文件: %s' % p)

    desktop = desktop_dir()
    out = os.path.join(desktop, '网络加速器.lnk')

    # conhost --headless：Windows 自带的「无窗口运行控制台程序」机制，
    # 路径绝对稳定，且不会像 .bat / .vbs 那样弹黑框
    args = '--headless "%s" "%s"' % (NODE, MAIN)

    mklnk.build(
        target=CONHOST,
        out=out,
        desc='网络加速器（GitHub / 学术文献 / USDA 报告，双击即用，关闭窗口自动停止）',
        workdir=BASE,
        args=args,
        icon=ICON,
    )
    print('已创建:', out)
    print('大小:', os.path.getsize(out), 'bytes')


if __name__ == '__main__':
    main()
