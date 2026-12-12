#!/usr/bin/env python3
"""Patch stock Alisa Voice run.sh to launch and clean up gosha/detect, display, and button."""
from pathlib import Path
import sys


def patch_run_sh(src_path: Path, dst_path: Path) -> None:
    s = src_path.read_text(encoding="utf-8")

    markers = [
        "        task_child_pid=''",
        "            \"$BASE/profile.sh\" stock || true",
        "        trap 'exit 0' HUP INT TERM",
        "                echo 'Standalone runtime ready'",
    ]
    for m in markers:
        if m not in s:
            raise RuntimeError(f"Expected marker not found in {src_path}: {m!r}")

    s = s.replace(
        "        task_child_pid=''",
        "        wake_pid=''\n        display_pid=''\n        button_pid=''\n        task_child_pid=''",
        1,
    )
    s = s.replace(
        "            trap ':' HUP INT TERM",
        """            trap ':' HUP INT TERM
            if [ -n "$display_pid" ]; then
                kill "$display_pid" 2>/dev/null || true
                wait "$display_pid" 2>/dev/null || true
            fi
            if [ -n "$wake_pid" ]; then
                kill "$wake_pid" 2>/dev/null || true
                wait "$wake_pid" 2>/dev/null || true
            fi
            rm -f "$RUNTIME/gosha.sock" "$RUNTIME/gosha-enabled" "$RUNTIME/gosha-opening\"""",
        1,
    )
    s = s.replace(
        '            "$BASE/profile.sh" stock || true',
        """            if [ -n "$button_pid" ]; then
                kill "$button_pid" 2>/dev/null || true
                wait "$button_pid" 2>/dev/null || true
            fi
            "$BASE/profile.sh" stock || true""",
        1,
    )
    s = s.replace(
        "        trap 'exit 0' HUP INT TERM\n        \"$BASE/profile.sh\" bridge",
        """        trap 'exit 0' HUP INT TERM
        if [ -x "$BASE/gosha/button" ] && [ -f "$BASE/gosha/enabled" ] && [ ! -e "$BASE/gosha/off" ]; then
            (cd "$BASE/gosha" && exec ./button) >"$RUNTIME/gosha-button.log" 2>&1 &
            button_pid=$!
            sleep .4
        fi
        "$BASE/profile.sh" bridge""",
        1,
    )
    s = s.replace(
        "                echo 'Standalone runtime ready'",
        """                if [ -x "$BASE/gosha/detect" ] && [ ! -e "$BASE/gosha/off" ]; then
                    rm -f "$RUNTIME/gosha.sock" "$RUNTIME/gosha-enabled" "$RUNTIME/gosha-opening"
                    if [ -f "$BASE/gosha/enabled" ]; then touch "$RUNTIME/gosha-enabled"; fi
                    (cd "$BASE/gosha" && exec ./detect) >"$RUNTIME/gosha.log" 2>&1 &
                    wake_pid=$!
                    if [ -x "$BASE/gosha/display" ] && [ -f "$BASE/gosha/enabled" ]; then
                        (cd "$BASE/gosha" && exec ./display) >"$RUNTIME/gosha-display.log" 2>&1 &
                        display_pid=$!
                    fi
                fi
                echo 'Standalone runtime ready'""",
        1,
    )

    dst_path.write_text(s, encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(f"Usage: {sys.argv[0]} <stock_run.sh> <patched_run.sh>", file=sys.stderr)
        raise SystemExit(2)
    patch_run_sh(Path(sys.argv[1]), Path(sys.argv[2]))
