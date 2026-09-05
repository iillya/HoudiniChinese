"""Explicit diagnostics for the already-loaded plugin, inside Houdini Python.

This module never loads the hook into a new process, changes UI, or drives input.
Reports are queued on the GUI thread; a True result means queued, not written.
"""

import ctypes
import os
from pathlib import Path


def _plugin():
    if os.name != "nt":
        raise RuntimeError("Hook diagnostics require the Windows Houdini host")
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetModuleHandleW.argtypes = [ctypes.c_wchar_p]
    kernel.GetModuleHandleW.restype = ctypes.c_void_p
    handle = kernel.GetModuleHandleW("HoudiniChineseHook.dll")
    if not handle:
        raise RuntimeError("HoudiniChineseHook.dll is not loaded in this process")
    plugin = ctypes.WinDLL("HoudiniChineseHook.dll", handle=handle)
    plugin.HoudiniChineseEnableHookDiagnostics.argtypes = [ctypes.c_int]
    plugin.HoudiniChineseEnableHookDiagnostics.restype = None
    plugin.HoudiniChineseRequestHookReport.argtypes = [ctypes.c_wchar_p]
    plugin.HoudiniChineseRequestHookReport.restype = ctypes.c_int
    return plugin


def start():
    """Enable cumulative counters; the caller manually exercises their UI."""
    _plugin().HoudiniChineseEnableHookDiagnostics(True)


def stop():
    """Disable new observations; already-running calls may finish their counts."""
    _plugin().HoudiniChineseEnableHookDiagnostics(False)


def report(path):
    """Queue an atomic JSON write. The destination's parent must exist."""
    destination = Path(path).expanduser().resolve()
    if not destination.parent.is_dir():
        raise ValueError("The report's parent directory must already exist")
    return bool(_plugin().HoudiniChineseRequestHookReport(str(destination)))
