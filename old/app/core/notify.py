"""Всплывающие уведомления Windows («Готово», «Ошибка»), когда окно Transbik не перед глазами."""
from __future__ import annotations

import base64
import os
import subprocess
from xml.sax.saxutils import escape

APP_ID = "ByLaserbik.Transbik"

_PS = r"""
[Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime] | Out-Null
[Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom.XmlDocument, ContentType = WindowsRuntime] | Out-Null
$x = New-Object Windows.Data.Xml.Dom.XmlDocument
$x.LoadXml($env:TB_TOAST)
$t = New-Object Windows.UI.Notifications.ToastNotification $x
[Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($env:TB_APPID).Show($t)
"""


def register(icon: str | None = None) -> None:
    """Имя и значок, которые Windows показывает в уведомлении (без этого уведомление не появится)."""
    if os.name != "nt":
        return
    try:
        import winreg
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, rf"Software\Classes\AppUserModelId\{APP_ID}") as k:
            winreg.SetValueEx(k, "DisplayName", 0, winreg.REG_SZ, "Transbik")
            if icon and os.path.isfile(icon):
                winreg.SetValueEx(k, "IconUri", 0, winreg.REG_SZ, icon)
            winreg.SetValueEx(k, "ShowInSettings", 0, winreg.REG_DWORD, 1)
    except OSError:
        pass


def window_in_front() -> bool:
    """Окно, которое сейчас перед глазами, принадлежит Transbik?"""
    if os.name != "nt":
        return False
    try:
        import ctypes
        from ctypes import wintypes
        u = ctypes.windll.user32
        h = u.GetForegroundWindow()
        if not h or u.IsIconic(h):
            return False
        pid = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(pid))
        return pid.value == os.getpid()
    except Exception:
        return False


def toast(title: str, text: str, sound: bool = True) -> bool:
    if os.name != "nt":
        return False
    xml = ('<toast><visual><binding template="ToastGeneric">'
           f"<text>{escape(title[:120])}</text><text>{escape(text[:300])}</text>"
           "</binding></visual>"
           + ('<audio src="ms-winsoundevent:Notification.Default"/>' if sound else '<audio silent="true"/>')
           + "</toast>")
    try:
        env = dict(os.environ, TB_TOAST=xml, TB_APPID=APP_ID)
        cmd = base64.b64encode(_PS.encode("utf-16-le")).decode("ascii")
        subprocess.Popen(["powershell", "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden",
                          "-EncodedCommand", cmd], env=env, creationflags=0x08000000,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return True
    except Exception:
        return False
