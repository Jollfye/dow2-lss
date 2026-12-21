#!/usr/bin/env python3
"""Background Win32 PostMessage wheel/drag & window probe helper (DPI-unaware)."""

from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import os
import struct
import sys
import time
from typing import Any

# NOTE: Intentionally do NOT call SetProcessDPIAware() so GetWindowRect / GetClientRect
# stay in the same DPI-unaware coordinate space as DOW2.exe's client lParam.

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

WM_MOUSEMOVE = 0x0200
WM_LBUTTONDOWN = 0x0201
WM_LBUTTONUP = 0x0202
WM_RBUTTONDOWN = 0x0204
WM_RBUTTONUP = 0x0205
WM_MOUSEWHEEL = 0x020A
MK_LBUTTON = 0x0001
MK_RBUTTON = 0x0002
SWP_NOSIZE = 0x0001
SWP_NOZORDER = 0x0004
SWP_NOACTIVATE = 0x0010
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000

WNDENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

user32.GetForegroundWindow.argtypes = []
user32.GetForegroundWindow.restype = wt.HWND

user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetWindowThreadProcessId.restype = wt.DWORD

user32.GetCursorPos.argtypes = [ctypes.POINTER(wt.POINT)]
user32.GetCursorPos.restype = wt.BOOL

user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetWindowRect.restype = wt.BOOL

user32.GetClientRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetClientRect.restype = wt.BOOL

user32.ClientToScreen.argtypes = [wt.HWND, ctypes.POINTER(wt.POINT)]
user32.ClientToScreen.restype = wt.BOOL

user32.IsIconic.argtypes = [wt.HWND]
user32.IsIconic.restype = wt.BOOL

user32.IsWindow.argtypes = [wt.HWND]
user32.IsWindow.restype = wt.BOOL

user32.IsWindowVisible.argtypes = [wt.HWND]
user32.IsWindowVisible.restype = wt.BOOL

user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.restype = ctypes.c_int

user32.EnumWindows.argtypes = [WNDENUMPROC, wt.LPARAM]
user32.EnumWindows.restype = wt.BOOL

user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.PostMessageW.restype = wt.BOOL

user32.SetWindowPos.argtypes = [
    wt.HWND,
    wt.HWND,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    ctypes.c_int,
    wt.UINT,
]
user32.SetWindowPos.restype = wt.BOOL

kernel32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
kernel32.OpenProcess.restype = wt.HANDLE

kernel32.CloseHandle.argtypes = [wt.HANDLE]
kernel32.CloseHandle.restype = wt.BOOL

kernel32.QueryFullProcessImageNameW.argtypes = [
    wt.HANDLE,
    wt.DWORD,
    wt.LPWSTR,
    ctypes.POINTER(wt.DWORD),
]
kernel32.QueryFullProcessImageNameW.restype = wt.BOOL


def get_process_exe_name(pid: int) -> str | None:
    if not pid:
        return None
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return None
    try:
        buf = ctypes.create_unicode_buffer(512)
        size = wt.DWORD(len(buf))
        if kernel32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
            return os.path.basename(buf.value)
        return None
    finally:
        kernel32.CloseHandle(handle)


def find_target_hwnd(expected_title: str = "Dawn of War II", expected_exe: str = "dow2.exe") -> int:
    matches: list[int] = []
    exe_lower = expected_exe.strip().lower()

    @WNDENUMPROC
    def _cb(hwnd: int, _lparam: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        buf = ctypes.create_unicode_buffer(256)
        length = user32.GetWindowTextW(hwnd, buf, len(buf))
        title = buf.value if length > 0 else ""
        if not expected_title or title == expected_title:
            pid = wt.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            exe = get_process_exe_name(pid.value)
            if not exe_lower or exe is None or exe.lower() == exe_lower:
                matches.append(int(hwnd))
        return True

    user32.EnumWindows(_cb, 0)
    return matches[0] if matches else 0


def resolve_hwnd(
    explicit_hwnd: int, require: bool, expected_title: str, expected_exe: str
) -> int:
    if explicit_hwnd:
        if not user32.IsWindow(explicit_hwnd):
            raise RuntimeError(f"Provided HWND {explicit_hwnd} is not a valid window.")
        return explicit_hwnd
    hwnd = find_target_hwnd(expected_title=expected_title, expected_exe=expected_exe)
    if not hwnd and require:
        raise RuntimeError(
            f"No running target window found (title={expected_title!r}, exe={expected_exe!r})."
        )
    return hwnd


def probe_snapshot(target_hwnd: int) -> dict[str, Any]:
    fg_hwnd = int(user32.GetForegroundWindow() or 0)
    fg_pid = wt.DWORD()
    if fg_hwnd:
        user32.GetWindowThreadProcessId(fg_hwnd, ctypes.byref(fg_pid))

    cur = wt.POINT()
    user32.GetCursorPos(ctypes.byref(cur))

    win_rect_obj = None
    client_origin = None
    client_size = None
    iconic = False
    target_pid = 0

    if target_hwnd and user32.IsWindow(target_hwnd):
        pid_val = wt.DWORD()
        user32.GetWindowThreadProcessId(target_hwnd, ctypes.byref(pid_val))
        target_pid = int(pid_val.value)
        iconic = bool(user32.IsIconic(target_hwnd))

        wr = wt.RECT()
        user32.GetWindowRect(target_hwnd, ctypes.byref(wr))
        win_rect_obj = {
            "left": int(wr.left),
            "top": int(wr.top),
            "right": int(wr.right),
            "bottom": int(wr.bottom),
            "width": int(wr.right - wr.left),
            "height": int(wr.bottom - wr.top),
        }

        co = wt.POINT(0, 0)
        user32.ClientToScreen(target_hwnd, ctypes.byref(co))
        client_origin = {"x": int(co.x), "y": int(co.y)}

        cr = wt.RECT()
        user32.GetClientRect(target_hwnd, ctypes.byref(cr))
        client_size = {
            "width": int(cr.right - cr.left),
            "height": int(cr.bottom - cr.top),
        }

    return {
        "hwnd": int(target_hwnd),
        "pid": target_pid,
        "foreground_hwnd": fg_hwnd,
        "foreground_pid": int(fg_pid.value),
        "foreground_exe": get_process_exe_name(int(fg_pid.value)),
        "cursor_x": int(cur.x),
        "cursor_y": int(cur.y),
        "win_rect": win_rect_obj,
        "client_origin_screen": client_origin,
        "client_size": client_size,
        "iconic": iconic,
    }


def read_png_size(png_path: str) -> tuple[int, int]:
    with open(png_path, "rb") as f:
        hdr = f.read(24)
    if len(hdr) < 24 or hdr[:8] != b"\x89PNG\r\n\x1a\n" or hdr[12:16] != b"IHDR":
        raise RuntimeError(f"Invalid PNG header: {png_path}")
    w, h = struct.unpack(">II", hdr[16:24])
    return int(w), int(h)


def to_client_coords(
    snap: dict[str, Any],
    x: float,
    y: float,
    coord_space: str,
    png_size: tuple[int, int] | None,
) -> tuple[int, int]:
    csize = snap.get("client_size")
    if not csize:
        raise RuntimeError("Target window client_size unavailable.")
    cw = int(csize["width"])
    ch = int(csize["height"])

    if coord_space == "client":
        cx = round(x)
        cy = round(y)
    else:
        if png_size is None:
            raise RuntimeError("--png or (--png-w and --png-h) is required for --coord-space png.")
        png_w, png_h = png_size
        wrect = snap["win_rect"]
        co = snap["client_origin_screen"]
        win_w = wrect["width"]
        win_h = wrect["height"]
        client_off_x = co["x"] - wrect["left"]
        client_off_y = co["y"] - wrect["top"]
        cx = round((x / float(png_w)) * win_w) - client_off_x
        cy = round((y / float(png_h)) * win_h) - client_off_y

    cx = max(0, min(cw - 1, cx))
    cy = max(0, min(ch - 1, cy))
    return cx, cy


def make_lparam(cx: int, cy: int) -> int:
    return ((cy & 0xFFFF) << 16) | (cx & 0xFFFF)


def make_wheel_wparam(delta_notches: int) -> int:
    wheel_delta = (delta_notches * 120) & 0xFFFF
    return wheel_delta << 16


def checked_post(hwnd: int, msg: int, wparam: int, lparam: int) -> None:
    ctypes.set_last_error(0)
    ok = user32.PostMessageW(hwnd, msg, wt.WPARAM(wparam), wt.LPARAM(lparam))
    if not ok:
        err = ctypes.get_last_error()
        raise RuntimeError(f"PostMessageW(msg=0x{msg:04X}) failed with Win32 error {err}")


def compute_sha256(paths: list[str]) -> dict[str, str]:
    out: dict[str, str] = {}
    for p in paths:
        h = hashlib.sha256()
        with open(p, "rb") as f:
            for chunk in iter(lambda: f.read(65536), b""):
                h.update(chunk)
        out[p] = h.hexdigest().upper()
    return out


def build_action_result(
    action: str, before: dict[str, Any], after: dict[str, Any], **extra: Any
) -> dict[str, Any]:
    """Assemble standardized probe comparison fields for background window actions."""
    result: dict[str, Any] = {
        "action": action,
        **extra,
        "before": before,
        "after": after,
        "focus_preserved": (
            before["foreground_hwnd"] == after["foreground_hwnd"]
            and after["foreground_hwnd"] != after["hwnd"]
        ),
        "cursor_preserved": (
            before["cursor_x"] == after["cursor_x"]
            and before["cursor_y"] == after["cursor_y"]
        ),
    }
    return result


def post_click(hwnd: int, cx: int, cy: int, right_button: bool) -> None:
    """Post hover + button down/up messages without activating or moving the OS cursor."""
    lp = make_lparam(cx, cy)
    down_msg = WM_RBUTTONDOWN if right_button else WM_LBUTTONDOWN
    down_flag = MK_RBUTTON if right_button else MK_LBUTTON
    up_msg = WM_RBUTTONUP if right_button else WM_LBUTTONUP

    checked_post(hwnd, WM_MOUSEMOVE, 0, lp)
    time.sleep(0.03)
    checked_post(hwnd, down_msg, down_flag, lp)
    time.sleep(0.03)
    checked_post(hwnd, up_msg, 0, lp)
    time.sleep(0.04)


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="Background Win32 PostMessage helper for DOW2.")
    p.add_argument(
        "--action",
        choices=["probe", "wheel", "drag", "click", "right-click", "move"],
        default="probe",
    )
    p.add_argument("--hwnd", type=int, default=0)
    p.add_argument("--title", default="Dawn of War II")
    p.add_argument("--exe", default="dow2.exe")
    p.add_argument("--x", type=float, default=0.0)
    p.add_argument("--y", type=float, default=0.0)
    p.add_argument("--to-x", type=float, default=0.0)
    p.add_argument("--to-y", type=float, default=0.0)
    p.add_argument("--coord-space", choices=["png", "client"], default="png")
    p.add_argument("--png", default=None)
    p.add_argument("--png-w", type=int, default=0)
    p.add_argument("--png-h", type=int, default=0)
    p.add_argument("--delta", type=int, default=-1)
    p.add_argument("--ticks", type=int, default=5)
    p.add_argument("--steps", type=int, default=20)
    p.add_argument("--duration-ms", type=int, default=450)
    p.add_argument("--hash-files", nargs="*", default=[])
    return p.parse_args()


def main() -> int:
    args = parse_args()
    hwnd = resolve_hwnd(
        args.hwnd,
        require=(args.action != "probe"),
        expected_title=args.title,
        expected_exe=args.exe,
    )

    if args.action == "probe":
        snap = probe_snapshot(hwnd)
        if args.hash_files:
            snap["sha256"] = compute_sha256(args.hash_files)
        print(json.dumps(snap, indent=2))
        return 0

    before = probe_snapshot(hwnd)
    if before["iconic"]:
        raise RuntimeError(f"Target HWND {hwnd} is minimized (iconic=true).")

    if args.action == "move":
        tx = round(args.x)
        ty = round(args.y)
        ctypes.set_last_error(0)
        ok = user32.SetWindowPos(
            hwnd,
            0,
            tx,
            ty,
            0,
            0,
            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE,
        )
        if not ok:
            err = ctypes.get_last_error()
            raise RuntimeError(f"SetWindowPos failed with Win32 error {err}")
        time.sleep(0.03)
        after = probe_snapshot(hwnd)
        print(json.dumps(build_action_result("move", before, after, target_pos={"x": tx, "y": ty}), indent=2))
        return 0

    png_size: tuple[int, int] | None = None
    if args.coord_space == "png":
        if args.png:
            png_size = read_png_size(args.png)
        elif args.png_w > 0 and args.png_h > 0:
            png_size = (args.png_w, args.png_h)
        else:
            raise RuntimeError("Provide --png or both --png-w and --png-h when using --coord-space png.")

    if args.action in ("click", "right-click"):
        cx, cy = to_client_coords(before, args.x, args.y, args.coord_space, png_size)
        post_click(hwnd, cx, cy, right_button=(args.action == "right-click"))
        after = probe_snapshot(hwnd)
        result = build_action_result(
            args.action,
            before,
            after,
            coord_space=args.coord_space,
            png_size=list(png_size) if png_size else None,
            input_point={"x": args.x, "y": args.y},
            client_point={"x": cx, "y": cy},
        )
        print(json.dumps(result, indent=2))
        return 0

    if args.action == "wheel":
        if args.ticks < 1:
            raise RuntimeError("--ticks must be >= 1.")
        cx, cy = to_client_coords(before, args.x, args.y, args.coord_space, png_size)
        move_lp = make_lparam(cx, cy)
        checked_post(hwnd, WM_MOUSEMOVE, 0, move_lp)
        time.sleep(0.04)

        wp_wheel = make_wheel_wparam(args.delta)
        for _ in range(args.ticks):
            checked_post(hwnd, WM_MOUSEWHEEL, wp_wheel, 0)
            time.sleep(0.04)

        time.sleep(0.04)
        after = probe_snapshot(hwnd)
        result = build_action_result(
            "wheel",
            before,
            after,
            coord_space=args.coord_space,
            png_size=list(png_size) if png_size else None,
            input_point={"x": args.x, "y": args.y},
            client_point={"x": cx, "y": cy},
            delta_notches=args.delta,
            wheel_delta=args.delta * 120,
            ticks=args.ticks,
        )
        print(json.dumps(result, indent=2))
        return 0

    if args.action == "drag":
        if args.steps < 1:
            raise RuntimeError("--steps must be >= 1.")
        sx, sy = to_client_coords(before, args.x, args.y, args.coord_space, png_size)
        ex, ey = to_client_coords(before, args.to_x, args.to_y, args.coord_space, png_size)
        start_lp = make_lparam(sx, sy)
        end_lp = make_lparam(ex, ey)

        checked_post(hwnd, WM_MOUSEMOVE, 0, start_lp)
        time.sleep(0.04)
        checked_post(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, start_lp)
        time.sleep(0.04)

        step_sleep = max(0.005, (args.duration_ms / 1000.0) / float(args.steps))
        for s in range(1, args.steps + 1):
            t = s / float(args.steps)
            cx = round(sx + (ex - sx) * t)
            cy = round(sy + (ey - sy) * t)
            checked_post(hwnd, WM_MOUSEMOVE, MK_LBUTTON, make_lparam(cx, cy))
            time.sleep(step_sleep)

        time.sleep(0.04)
        checked_post(hwnd, WM_LBUTTONUP, 0, end_lp)
        time.sleep(0.04)

        after = probe_snapshot(hwnd)
        result = build_action_result(
            "drag",
            before,
            after,
            coord_space=args.coord_space,
            png_size=list(png_size) if png_size else None,
            input_from={"x": args.x, "y": args.y},
            input_to={"x": args.to_x, "y": args.to_y},
            client_from={"x": sx, "y": sy},
            client_to={"x": ex, "y": ey},
            steps=args.steps,
            duration_ms=args.duration_ms,
        )
        print(json.dumps(result, indent=2))
        return 0

    return 1


if __name__ == "__main__":
    sys.exit(main())
