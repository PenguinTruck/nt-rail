#!/usr/bin/env python3
"""
NT-Seamless Elastic VirtIO Auto-Balloon Daemon (nt_balloon.py)

Keeps the Windows KVM guest lean when idle / running small apps (Paint, Notepad, etc.)
by squeezing unused Standby File Cache back to Linux via VirtIO Balloon + freePageReporting,
while expanding instantaneously (up to maxMemory, e.g. 8 GB) whenever games or heavy apps
demand RAM.
"""

import os
import sys
import time
import signal
import subprocess

VM = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("NT_VM", "nt-dev1")
VIRSH = ["virsh", "-c", "qemu:///system"]

MIN_MB = int(os.environ.get("NT_BALLOON_MIN_MB", "1280"))
HEADROOM_LOW_MB = 384    # Expand if Windows usable/unused drops below this
HEADROOM_CRIT_MB = 160   # Emergency expand bypasses normal settle cooldown
HEADROOM_TARGET_MB = 512 # Target free headroom after expand/reclaim
HEADROOM_HIGH_MB = 700   # Begin gentle reclaim if usable exceeds this for RECLAIM_HOLD ticks
RECLAIM_HOLD = 5         # 5 ticks * 2s = 10 seconds of excess headroom before shrinking
RECLAIM_STEP_MB = 256    # Gentle shrink step (zero stutter)
EXPAND_COOLDOWN_SEC = 6.0 # Wait for Windows BalloonService to deflate & publish fresh usable stats
POLL_SEC = 2.0

running = True
def on_sig(s, f):
    global running
    running = False

signal.signal(signal.SIGINT, on_sig)
signal.signal(signal.SIGTERM, on_sig)


def get_mem_info():
    try:
        out_info = subprocess.check_output(VIRSH + ["dominfo", VM], text=True, stderr=subprocess.DEVNULL)
        max_kb = 0
        state = ""
        for line in out_info.splitlines():
            if line.startswith("State:"):
                state = line.split(":", 1)[1].strip()
            elif line.startswith("Max memory:"):
                max_kb = int(line.split(":", 1)[1].strip().split()[0])
        if state != "running":
            return None
        out_stat = subprocess.check_output(VIRSH + ["dommemstat", VM], text=True, stderr=subprocess.DEVNULL)
        st = {}
        for line in out_stat.splitlines():
            parts = line.split()
            if len(parts) == 2:
                st[parts[0]] = int(parts[1])
        st["max_kb"] = max_kb
        return st
    except Exception:
        return None


def set_mem_mb(mb):
    try:
        subprocess.check_call(
            VIRSH + ["setmem", VM, f"{mb}M", "--live"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )
        return True
    except Exception:
        return False


def main():
    print(f"[nt-balloon] Watching {VM} (min={MIN_MB}MB, headroom=[{HEADROOM_LOW_MB}..{HEADROOM_HIGH_MB}]MB)", flush=True)
    excess_ticks = 0
    last_expand_ts = 0.0
    last_expand_stat_ts = 0
    while running:
        st = get_mem_info()
        if not st:
            excess_ticks = 0
            time.sleep(3.0)
            continue

        max_mb = st.get("max_kb", 4194304) // 1024
        actual_mb = st.get("actual", 0) // 1024
        rss_mb = st.get("rss", 0) // 1024
        stat_ts = st.get("last_update", 0)
        # Prefer VirtIO 'usable' (free + reclaimable standby), fallback to 'unused'
        avail_kb = st.get("usable", st.get("unused", -1))
        if avail_kb < 0 or actual_mb <= 0:
            time.sleep(POLL_SEC)
            continue

        avail_mb = avail_kb // 1024
        now = time.monotonic()
        # Wait for guest BalloonService to deflate and publish at least one newer stat sample
        in_expand_settle = (now - last_expand_ts) < EXPAND_COOLDOWN_SEC or (
            last_expand_stat_ts > 0 and stat_ts <= last_expand_stat_ts
        )

        if avail_mb < HEADROOM_LOW_MB and actual_mb < max_mb:
            excess_ticks = 0
            if not in_expand_settle or avail_mb < HEADROOM_CRIT_MB:
                grow = max(384, HEADROOM_TARGET_MB - avail_mb)
                target = min(max_mb, ((actual_mb + grow + 127) // 128) * 128)
                if target > actual_mb and set_mem_mb(target):
                    last_expand_ts = now
                    last_expand_stat_ts = stat_ts
                    print(f"[nt-balloon] EXPAND {actual_mb}M -> {target}M (avail={avail_mb}M, host_rss={rss_mb}M)", flush=True)
        elif avail_mb > HEADROOM_HIGH_MB and actual_mb > MIN_MB and not in_expand_settle:
            excess_ticks += 1
            if excess_ticks >= RECLAIM_HOLD:
                shrink = min(RECLAIM_STEP_MB, avail_mb - HEADROOM_TARGET_MB)
                target = max(MIN_MB, ((actual_mb - shrink) // 128) * 128)
                if target < actual_mb and set_mem_mb(target):
                    print(f"[nt-balloon] RECLAIM {actual_mb}M -> {target}M (avail={avail_mb}M, host_rss={rss_mb}M)", flush=True)
                excess_ticks = RECLAIM_HOLD - 2
        else:
            excess_ticks = 0

        time.sleep(POLL_SEC)


if __name__ == "__main__":
    main()
