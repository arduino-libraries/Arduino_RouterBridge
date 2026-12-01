import threading
import time

from arduino.app_utils import App, Bridge


# --- Provider called by the MCU sketch -------------------------------------
def slow_echo(value: int, delay_ms: int) -> int:
    """Replies with `value` after `delay_ms` (lets the MCU force timeouts)."""
    time.sleep(delay_ms / 1000.0)
    return value


Bridge.provide("slow_echo", slow_echo)


# --- Pinger: calls the MCU server while the MCU is busy with client calls ---
# Checks that a client waiting on / timing out a call never blocks the MCU server.
stats = {"ok": 0, "fail": 0, "max_ms": 0.0, "seen": False}


def pinger():
    while True:
        t0 = time.monotonic()
        try:
            Bridge.call("mcu_ping")
            stats["seen"] = True
            stats["ok"] += 1
            stats["max_ms"] = max(stats["max_ms"], (time.monotonic() - t0) * 1000.0)
        except Exception:
            if stats["seen"]:  # ignore failures before the MCU registered mcu_ping
                stats["fail"] += 1
        time.sleep(0.1)


threading.Thread(target=pinger, daemon=True).start()


def loop():
    time.sleep(5)
    print(f"[mcu_ping] ok={stats['ok']} fail={stats['fail']} max_latency_ms={stats['max_ms']:.0f}")


App.run(user_loop=loop)
