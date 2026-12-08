"""Headless injection harness for FMV subtitle diagnosis.

Starts vanillatd.exe suspended, injects vc_i18n_inject.dll via LoadLibraryW,
lets the intro play for a few seconds, then terminates it. Environment vars
are inherited by the child so the DLL's diagnostic switches take effect.

The caller reads %TEMP%\\vc_i18n_*.log afterwards for `VQCB trace` lines.
"""
import ctypes
from ctypes import wintypes
import os
import subprocess
import sys
import time

# Deployment moved off Steam on 2026-12-07. The DLL is no longer deployed as a
# standalone file -- it is embedded in td_launcher.exe. For this headless
# harness we inject the freshly built DLL from the project's build directory
# directly into the game exe, bypassing the launcher.
GAME = r"D:\Games\RTS\WestWood\C&C95"
EXE = os.path.join(GAME, "vanillatd.exe")
DLL = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "build", "vc_i18n_inject.dll")

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

CREATE_SUSPENDED = 0x00000004
MEM_COMMIT = 0x1000
MEM_RESERVE = 0x2000
PAGE_READWRITE = 0x04

LPCVOID = ctypes.c_void_p
LPVOID = ctypes.c_void_p
SIZE_T = ctypes.c_size_t

class STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD), ("lpReserved", wintypes.LPWSTR),
        ("lpDesktop", wintypes.LPWSTR), ("lpTitle", wintypes.LPWSTR),
        ("dwX", wintypes.DWORD), ("dwY", wintypes.DWORD),
        ("dwXSize", wintypes.DWORD), ("dwYSize", wintypes.DWORD),
        ("dwXCountChars", wintypes.DWORD), ("dwYCountChars", wintypes.DWORD),
        ("dwFillAttribute", wintypes.DWORD), ("dwFlags", wintypes.DWORD),
        ("wShowWindow", wintypes.WORD), ("cbReserved2", wintypes.WORD),
        ("lpReserved2", LPCVOID), ("hStdInput", wintypes.HANDLE),
        ("hStdOutput", wintypes.HANDLE), ("hStdError", wintypes.HANDLE),
    ]

class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [
        ("hProcess", wintypes.HANDLE), ("hThread", wintypes.HANDLE),
        ("dwProcessId", wintypes.DWORD), ("dwThreadId", wintypes.DWORD),
    ]

k32.CreateProcessW.argtypes = [
    wintypes.LPCWSTR, wintypes.LPWSTR, LPCVOID, LPCVOID,
    wintypes.BOOL, wintypes.DWORD, LPCVOID, wintypes.LPCWSTR,
    ctypes.POINTER(STARTUPINFOW), ctypes.POINTER(PROCESS_INFORMATION),
]
k32.CreateProcessW.restype = wintypes.BOOL
k32.VirtualAllocEx.argtypes = [wintypes.HANDLE, LPVOID, SIZE_T, wintypes.DWORD, wintypes.DWORD]
k32.VirtualAllocEx.restype = LPVOID
k32.WriteProcessMemory.argtypes = [wintypes.HANDLE, LPVOID, LPCVOID, SIZE_T, ctypes.POINTER(SIZE_T)]
k32.WriteProcessMemory.restype = wintypes.BOOL
k32.GetModuleHandleW.argtypes = [wintypes.LPCWSTR]
k32.GetModuleHandleW.restype = wintypes.HMODULE
k32.GetProcAddress.argtypes = [wintypes.HMODULE, wintypes.LPCSTR]
k32.GetProcAddress.restype = LPVOID
k32.CreateRemoteThread.argtypes = [wintypes.HANDLE, LPCVOID, SIZE_T, LPVOID, LPVOID, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
k32.CreateRemoteThread.restype = wintypes.HANDLE
k32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
k32.WaitForSingleObject.restype = wintypes.DWORD
k32.ResumeThread.argtypes = [wintypes.HANDLE]
k32.ResumeThread.restype = wintypes.DWORD
k32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
k32.TerminateProcess.restype = wintypes.BOOL
k32.CloseHandle.argtypes = [wintypes.HANDLE]
k32.CloseHandle.restype = wintypes.BOOL
k32.GetExitCodeThread.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
k32.GetExitCodeThread.restype = wintypes.BOOL

def main():
    wait = int(sys.argv[1]) if len(sys.argv) > 1 else 14
    os.environ["VC_I18N_DIR"] = os.path.join(GAME, "i18n", "zh-cn")
    os.environ["VC_I18N_LOG"] = "DEBUG"
    if "--test" in sys.argv:
        os.environ["VC_I18N_FMV_TEST"] = "1"

    si = STARTUPINFOW()
    si.cb = ctypes.sizeof(si)
    pi = PROCESS_INFORMATION()
    cmd = ctypes.create_unicode_buffer(EXE)
    ok = k32.CreateProcessW(EXE, cmd, None, None, False, CREATE_SUSPENDED, None, GAME,
                            ctypes.byref(si), ctypes.byref(pi))
    if not ok:
        raise OSError(ctypes.get_last_error())
    print("PID", pi.dwProcessId)

    dll_bytes = (DLL + "\0").encode("utf-16-le")
    remote = k32.VirtualAllocEx(pi.hProcess, None, len(dll_bytes), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)
    print("REMOTE", hex(remote or 0))
    if not remote:
        raise OSError(ctypes.get_last_error())
    written = SIZE_T(0)
    ok = k32.WriteProcessMemory(pi.hProcess, remote, dll_bytes, len(dll_bytes), ctypes.byref(written))
    print("WROTE", written.value, "OK", bool(ok))
    if not ok:
        raise OSError(ctypes.get_last_error())

    km = k32.GetModuleHandleW("kernel32.dll")
    loadlib = k32.GetProcAddress(km, b"LoadLibraryW")
    print("LOADLIB", hex(loadlib or 0))
    thread = k32.CreateRemoteThread(pi.hProcess, None, 0, loadlib, remote, 0, None)
    print("THREAD", hex(thread or 0))
    if not thread:
        raise OSError(ctypes.get_last_error())
    k32.WaitForSingleObject(thread, 10000)
    code = wintypes.DWORD(0)
    k32.GetExitCodeThread(thread, ctypes.byref(code))
    print("LOADLIB_RET", hex(code.value))
    if code.value == 0:
        print("LOADLIB_FAILED GetLastError-of-remote not available; check DLL deps")
        k32.TerminateProcess(pi.hProcess, 0)
        return
    k32.ResumeThread(pi.hThread)

    print("WAIT", wait)
    # Grab a screenshot at the midpoint so the caption can be visually verified.
    shot = os.path.join(os.path.dirname(__file__), "fmv_selftest.png")
    half = max(2, wait // 2)
    time.sleep(half)
    try:
        subprocess.run([
            "ffmpeg", "-y", "-v", "error", "-f", "gdigrab", "-i", "desktop",
            "-frames:v", "1", shot,
        ], timeout=20)
        print("SHOT", shot, os.path.getsize(shot) if os.path.exists(shot) else 0)
    except Exception as exc:
        print("SHOT_FAIL", exc)
    time.sleep(max(1, wait - half))
    k32.TerminateProcess(pi.hProcess, 0)
    print("DONE")

if __name__ == "__main__":
    main()
