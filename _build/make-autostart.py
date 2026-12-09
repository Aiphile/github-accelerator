# -*- coding: utf-8 -*-
"""生成「开机自启模板」.lnk 到 runtime/autostart.lnk（不依赖 COM）。

模板本身不放进启动文件夹；运行时由 main.js 的「开机自启」开关决定：
开启 = 复制模板到启动文件夹，关闭 = 删除启动文件夹里的 .lnk。
模板按「前台模式」生成（双击打开软件 = 自动加速 + 弹出面板），
因此复制到启动文件夹后，开机即等同于「开机自动打开软件」。
"""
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
OUT = os.path.join(BASE, 'runtime', 'autostart.lnk')


def main():
    for p in (NODE, MAIN, ICON, CONHOST):
        if not os.path.exists(p):
            raise SystemExit('缺少文件: %s' % p)

    # 前台模式：不带 --daemon，开机自动打开软件并加速（等同于双击桌面图标）
    args = '--headless "%s" "%s"' % (NODE, MAIN)

    mklnk.build(
        target=CONHOST,
        out=OUT,
        desc='网络加速器（开机自动打开并加速）',
        workdir=BASE,
        args=args,
        icon=ICON,
    )
    print('已生成自启模板:', OUT)
    print('大小:', os.path.getsize(OUT), 'bytes')


if __name__ == '__main__':
    main()
