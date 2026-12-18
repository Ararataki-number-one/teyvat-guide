"""One explicit UAC request for the packaged guide, never the game or a shell."""
from __future__ import annotations

import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess


def windows_arguments(argv):
    """Encode the original argv for Win32; this is not cmd.exe syntax."""
    args = [os.fspath(a) for a in argv]
    if any("\0" in arg for arg in args):
        raise ValueError("参数中不能含 NUL。")
    result = subprocess.list2cmdline(args)
    if len(result.encode("utf-16-le")) // 2 > 30000:
        raise ValueError("启动参数太长。")
    return result


class _ShellExecuteInfo(ctypes.Structure):
    _fields_ = [("cbSize", wintypes.DWORD), ("fMask", ctypes.c_ulong),
                ("hwnd", wintypes.HWND), ("lpVerb", wintypes.LPCWSTR),
                ("lpFile", wintypes.LPCWSTR), ("lpParameters", wintypes.LPCWSTR),
                ("lpDirectory", wintypes.LPCWSTR), ("nShow", ctypes.c_int),
                ("hInstApp", wintypes.HINSTANCE), ("lpIDList", ctypes.c_void_p),
                ("lpClass", wintypes.LPCWSTR), ("hkeyClass", wintypes.HKEY),
                ("dwHotKey", wintypes.DWORD), ("hIconOrMonitor", wintypes.HANDLE),
                ("hProcess", wintypes.HANDLE)]


class ElevatedGuide:
    def __init__(self, handle, kernel):
        self._handle, self._kernel = handle, kernel
        self.returncode = None

    def wait(self, timeout=None):
        milliseconds = 0xffffffff if timeout is None else max(0, min(0xfffffffe, int(timeout * 1000)))
        status = self._kernel.WaitForSingleObject(self._handle, milliseconds)
        if status == 258:
            raise subprocess.TimeoutExpired("TeyvatGuide.exe", timeout)
        code = wintypes.DWORD()
        if status != 0 or not self._kernel.GetExitCodeProcess(self._handle, ctypes.byref(code)):
            raise ctypes.WinError(ctypes.get_last_error())
        self.returncode = code.value
        return self.returncode

    def poll(self):
        if self.returncode is not None:
            return self.returncode
        try:
            return self.wait(0)
        except subprocess.TimeoutExpired:
            return None

    def close(self):
        if self._handle:
            self._kernel.CloseHandle(self._handle)
            self._handle = None


def launch_elevated(command, *, executable, cwd):
    if os.name != "nt":
        raise ValueError("同权限启动仅支持 Windows。")
    original = Path(executable)
    exe, root = original.resolve(strict=True), Path(cwd).resolve(strict=True)
    if (original.is_symlink() or not exe.is_file() or exe.name.lower() != "teyvatguide.exe"
            or not exe.is_relative_to(root) or exe.drive.startswith("\\\\")
            or Path(command[0]).resolve(strict=True) != exe):
        raise ValueError("只允许启动已完整解压的本机原生助手。")
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetExitCodeProcess.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
    kernel.GetExitCodeProcess.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    kernel.CloseHandle.restype = wintypes.BOOL
    shell = ctypes.WinDLL("shell32", use_last_error=True)
    shell.ShellExecuteExW.argtypes = (ctypes.POINTER(_ShellExecuteInfo),)
    shell.ShellExecuteExW.restype = wintypes.BOOL
    info = _ShellExecuteInfo()
    info.cbSize = ctypes.sizeof(info)
    info.fMask = 0x00000040 | 0x00000100 | 0x00000400  # keep process handle, synchronous, no generic error UI
    info.lpVerb = "runas"
    info.lpFile = str(exe)
    info.lpParameters = windows_arguments(command[1:])
    info.lpDirectory = str(root)
    info.nShow = 1
    # HTTP handlers live on worker threads. Shell extensions may need COM;
    # keep initialization (and uninitialization) on the calling thread.
    ole = ctypes.WinDLL("ole32", use_last_error=True)
    ole.CoInitializeEx.argtypes = (ctypes.c_void_p, wintypes.DWORD)
    ole.CoInitializeEx.restype = ctypes.c_long
    ole.CoUninitialize.argtypes = ()
    ole.CoUninitialize.restype = None
    initialized = ole.CoInitializeEx(None, 2 | 4) >= 0
    try:
        if not shell.ShellExecuteExW(ctypes.byref(info)):
            err = ctypes.get_last_error()
            if err == 1223:
                raise ValueError("已取消系统权限确认，没有启动引导。") from None
            raise ctypes.WinError(err)
    finally:
        if initialized:
            ole.CoUninitialize()
    if not info.hProcess:
        raise ValueError("无法读取本次启动状态，请检查托盘；不会重试。")
    return ElevatedGuide(info.hProcess, kernel)
