// End-to-end test of RpcCall timeouts (MCU calls a Python provider on the MPU).
// Results are printed on the Serial Monitor (Monitor). Run once from setup().

#include <Arduino_RouterBridge.h>

#if !BRIDGE_TIMEOUT_SUPPORT
#error "This test needs BRIDGE_TIMEOUT_SUPPORT=1 (and BRIDGE_AUTO_RESYNC=1)"
#endif

static int passed = 0;
static int failed = 0;
static volatile unsigned long pings_served = 0;

// Outcome of the last call (globals, so no custom types in function signatures).
static bool g_ok = false;
static int g_code = 0;
static unsigned long g_ms = 0;
static int g_value = -1;

// Server side: called by Python while the MCU is busy with client calls.
int mcu_ping() {
    pings_served++;
    return (int)millis();
}

// timeout_ms == 0 -> no timeout (wait forever). Fills the g_* globals.
static void slowEcho(int value, int delay_ms, uint32_t timeout_ms) {
    int res = -1;
    const unsigned long t0 = millis();
    auto c = Bridge.call("slow_echo", value, delay_ms);
    if (timeout_ms) c.timeout(timeout_ms);
    g_ok = c.result(res);
    g_ms = millis() - t0;
    g_code = c.getErrorCode();
    g_value = res;
}

static void check(const char* name, bool cond, bool details) {
    if (cond) passed++; else failed++;
    Monitor.print(cond ? "[PASS] " : "[FAIL] ");
    Monitor.print(name);
    if (details) {
        Monitor.print("  (ok=");   Monitor.print(g_ok);
        Monitor.print(" code=");   Monitor.print(g_code);
        Monitor.print(" ms=");     Monitor.print(g_ms);
        Monitor.print(" value=");  Monitor.print(g_value);
        Monitor.print(")");
    }
    Monitor.println();
}

static bool waitForPython() {
    for (int i = 0; i < 40; i++) {
        slowEcho(0, 0, 500);
        if (g_ok) return true;
        delay(500);
    }
    return false;
}

void setup() {
    Monitor.begin();
    Bridge.begin();
    Bridge.provide("mcu_ping", mcu_ping);

    Monitor.println("=== Bridge timeout end-to-end test ===");
    if (!waitForPython()) {
        Monitor.println("[FAIL] Python provider 'slow_echo' not reachable");
        return;
    }

    const unsigned long pings_start = pings_served;

    // 1. Fast call completes inside its timeout.
    slowEcho(42, 100, 1000);
    check("1. response within timeout", g_ok && g_value == 42 && g_code == NO_ERR, true);

    // 2. Slow call times out at ~timeout, with TIMEOUT_ERR.
    slowEcho(1, 1500, 300);
    check("2. timeout fires with TIMEOUT_ERR near 300 ms",
          !g_ok && g_code == TIMEOUT_ERR && g_ms >= 300 && g_ms < 600, true);

    // 3. The late response (arrives ~1.2 s later) is dropped, link is not wedged.
    delay(2500);
    slowEcho(7, 0, 1000);
    check("3. link healthy after late response was dropped", g_ok && g_value == 7, true);

    // 4. Call issued right after a timeout gets ITS OWN response (no ID mix-up),
    //    even if the stale response arrives in between.
    slowEcho(2, 1000, 200);
    check("4a. second timeout", !g_ok && g_code == TIMEOUT_ERR, true);
    slowEcho(3, 0, 5000);
    check("4b. next call matches its own response", g_ok && g_value == 3, true);
    delay(1500);

    // 5. Timed-out calls free their pending slot (more timeouts than the tracker holds).
    const int N = RPCLITE_MAX_PENDING_CALLS + 5;
    int bad = 0;
    for (int i = 0; i < N; i++) {
        slowEcho(i, 50, 10);
        if (g_ok || g_code != TIMEOUT_ERR) bad++;   // a leaked slot would fail with GENERIC_ERR
    }
    Monitor.print("5. timeouts issued: "); Monitor.print(N);
    Monitor.print(" bad: "); Monitor.println(bad);
    check("5. no pending-slot leak", bad == 0, false);
    delay((unsigned long)N * 60 + 1500);   // let Python drain the stale replies
    slowEcho(99, 0, 2000);
    check("5b. link healthy after the timeout burst", g_ok && g_value == 99, true);

    // 6. Without .timeout() the call still waits for the response (legacy behavior).
    slowEcho(5, 700, 0);
    check("6. no timeout -> waits for response", g_ok && g_value == 5 && g_ms >= 700, true);

    // 7. An RPC error is reported promptly and is not a timeout.
    {
        const unsigned long t0 = millis();
        auto c = Bridge.call("no_such_method");
        c.timeout(1000);
        g_ok = c.result();
        g_ms = millis() - t0;
        g_code = c.getErrorCode();
        g_value = 0;
        check("7. unknown method -> error, not timeout",
              !g_ok && g_code != TIMEOUT_ERR && g_ms < 1000, true);
    }

    // 8. The MCU server kept answering Python while the client side was timing out.
    const unsigned long served = pings_served - pings_start;
    Monitor.print("8. mcu_ping served during test: "); Monitor.println(served);
    check("8. server not blocked by client timeouts", served > 50, false);

    Monitor.println("=== Summary ===");
    Monitor.print("passed: "); Monitor.print(passed);
    Monitor.print("  failed: "); Monitor.println(failed);
    Monitor.println(failed == 0 ? "ALL PASS" : "SOME TESTS FAILED");
}

void loop() {
}