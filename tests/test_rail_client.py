#!/usr/bin/env python3
"""Regression test suite for the modularized linux-client/nt-rail-client."""

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LC_DIR = ROOT / "src"
TEST_C = ROOT / "tests" / "test_rail_unit.c"


def _pkg_flags() -> list[str]:
    out = subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "freerdp3", "freerdp-client3", "winpr3", "libpng", "xfixes", "xi"],
        text=True,
    )
    return out.strip().split()


def test_build_zero_project_warnings():
    """Verify modular nt-rail-client builds cleanly with 0 warnings in linux-client/."""
    r = subprocess.run(
        ["make", "-B", "nt-rail-client"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=True,
    )
    combined = r.stdout + "\n" + r.stderr
    bad = [
        line for line in combined.splitlines()
        if line.startswith("src/") and "warning:" in line
    ]
    assert not bad, f"Compiler warnings in linux-client/: {bad}"
    print("[PASS] test_build_zero_project_warnings")


def test_lock_key_guard_present():
    """Guard against regression of NumLock/CapsLock/ScrollLock double-toggle bug."""
    src = (LC_DIR / "rail_input.c").read_text(encoding="utf-8")
    m = re.search(r"if\s*\(evdev\s*==\s*58\s*\|\|\s*evdev\s*==\s*69\s*\|\|\s*evdev\s*==\s*70\)\s*\{([^}]+)\}", src)
    assert m, "Lock-key early-return guard missing in rail_input.c"
    body = m.group(1)
    assert "sync_kbd_locks" in body and "break;" in body, f"Unexpected lock-key handler body: {body}"
    print("[PASS] test_lock_key_guard_present")


def test_icon_premap_cache_present():
    """Guard against regression of QEVT_WIN_ICON dropping icons before rw->xwin creation."""
    src = (LC_DIR / "rail_win.c").read_text(encoding="utf-8")
    m = re.search(r"case\s+QEVT_WIN_ICON:\s*\{(.*?)break;\s*\}", src, re.S)
    assert m, "QEVT_WIN_ICON handler missing in rail_win.c"
    body = m.group(1)
    assert "if (rw->xwin)" in body, "QEVT_WIN_ICON should cache icon before checking rw->xwin"
    assert "new_w >= old_w" in body, "QEVT_WIN_ICON should preserve highest-resolution icon"
    print("[PASS] test_icon_premap_cache_present")


def test_c_unit_suite():
    """Compile and execute test_rail_unit.c linked against the real modular C sources."""
    srcs = [
        str(LC_DIR / "nt_rail_client.c"),
        str(LC_DIR / "rail_shm.c"),
        str(LC_DIR / "rail_win.c"),
        str(LC_DIR / "rail_paint.c"),
        str(LC_DIR / "rail_icon.c"),
        str(LC_DIR / "rail_embed.c"),
        str(LC_DIR / "rail_geom_cache.c"),
        str(LC_DIR / "rail_input.c"),
        str(LC_DIR / "rail_rdp.c"),
        str(LC_DIR / "nt_clip.c"),
        str(LC_DIR / "nt_clip_files.c"),
        str(LC_DIR / "rail_xdnd.c"),
        str(TEST_C),
    ]
    with tempfile.TemporaryDirectory(prefix="nt-rail-test-") as td:
        bin_path = Path(td) / "test_rail_unit"
        cmd = [
            "gcc", "-O2", "-Wall", "-Wextra", "-DRAIL_UNIT_TEST",
            "-o", str(bin_path),
            *srcs,
            *_pkg_flags(),
            "-lX11", "-lXext", "-lXrandr", "-lXcursor", "-pthread",
        ]
        subprocess.run(cmd, cwd=ROOT, check=True)
        r = subprocess.run([str(bin_path)], capture_output=True, text=True, check=True)
        print(r.stdout.strip())
    print("[PASS] test_c_unit_suite")


def test_ewmh_drag_no_stale_grab_or_double_up():
    """Guard against stale btn1_down grab anchor and double MOUSE_UP on drag end."""
    win_src = (LC_DIR / "rail_win.c").read_text(encoding="utf-8")
    m = re.search(r"void start_ewmh_moveresize\(.*?\n\}", win_src, re.S)
    assert m, "start_ewmh_moveresize missing in rail_win.c"
    assert "rw->btn1_down_rx" not in m.group(0), "start_ewmh_moveresize must use live (rx, ry), not stale rw->btn1_down_rx"
    inp_src = (LC_DIR / "rail_input.c").read_text(encoding="utf-8")
    m2 = re.search(r"void finish_local_move\(.*?\n\}", inp_src, re.S)
    assert m2, "finish_local_move missing in rail_input.c"
    assert "if (g_held_btns[1])" in m2.group(0), "finish_local_move must guard NT_SHM_MOUSE_UP_NOMOVE with g_held_btns[1]"
    assert "!rw->in_local_move && !in_flight && show_changed" in win_src, (
        "show_changed maximize sync must not be gated by btn1_is_down (breaks titlebar double-click)"
    )
    print("[PASS] test_ewmh_drag_no_stale_grab_or_double_up")


def test_app_class_never_downgrades_or_writes_fallback_desktop():
    """Guard against agent-restart race downgrading WM_CLASS or writing nt-win-nt-rail.desktop."""
    src = (LC_DIR / "rail_icon.c").read_text(encoding="utf-8")
    assert 'strcmp(rw->app_class, "nt-rail") != 0) return;' in src, (
        "apply_win_app_class must never downgrade a known app_class back to nt-rail"
    )
    assert 'strcmp(app_id, "nt-win-nt-rail") == 0) return;' in src, (
        "dispatch_penguin_window_hint must never create a .desktop file for fallback nt-win-nt-rail"
    )
    print("[PASS] test_app_class_never_downgrades_or_writes_fallback_desktop")


def main() -> int:
    test_build_zero_project_warnings()
    test_lock_key_guard_present()
    test_icon_premap_cache_present()
    test_ewmh_drag_no_stale_grab_or_double_up()
    test_app_class_never_downgrades_or_writes_fallback_desktop()
    test_c_unit_suite()
    print("\nALL RAIL REGRESSION TESTS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
