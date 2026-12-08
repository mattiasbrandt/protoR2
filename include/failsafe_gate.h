// =============================================================================
// include/failsafe_gate.h
//
// FailsafeGate  --  unified failsafe state machine.
// All failsafe state is owned by this module; external code routes through it.
// Thread-safe: all methods acquire an internal spinlock.
//
// Layers:
//   SBUS_HW: SBUS receiver hardware failsafe bit
//   SBUS_WATCHDOG: software SBUS frame timeout
//   WEB_TIMEOUT: web drive API command stale
//   WATCHDOG_RESET: watchdog-reset boot recovery
//   ESTOP: explicit operator estop (latching)
//
// Design invariants:
//   - ESTOP is latching: failsafeClear(ESTOP) is a no-op.
//   - Only failsafeClearEstop() can clear ESTOP (explicit-intent path).
//   - failsafeTrigger() updates robotState mirror fields for status reporting.
//   - recordFailsafeTriggerLocked() is called internally for diagnostics.
//   - Every EDGE of the mask asks the event stream to publish, so a layer that
//     latches with no web request behind it still reaches the browser. Rising
//     and falling both; a re-trigger of a held layer does not (#346). The ask
//     posts a flag and does no work inline, which is what keeps it callable
//     from the real-time path - see the header of src/failsafe_gate.cpp.
// =============================================================================
#pragma once

#include <cstdint>

#ifdef ARDUINO
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#else
// Native test stubs
typedef int portMUX_TYPE;
#endif

enum class FailsafeLayer : uint8_t {
    SBUS_HW       = 0,   // receiver hardware failsafe bit
    SBUS_WATCHDOG = 1,   // software SBUS timeout
    WEB_TIMEOUT   = 2,   // web drive API stale
    WATCHDOG_RESET = 3,  // watchdog-reset boot recovery
    ESTOP         = 4,   // explicit operator estop
};

// Thread-safe initialization: must be called once from main.cpp before task creation.
// Passes the robotState mutex for spinlock-based critical sections.
void failsafeInit(portMUX_TYPE* mux);

// Trigger a failsafe layer: set its bit and update robotState mirrors.
// If not already active, calls recordFailsafeTriggerLocked() for diagnostics.
void failsafeTrigger(FailsafeLayer layer);

// Clear a failsafe layer: unset its bit and update robotState mirrors.
// No-op for ESTOP (latching); use failsafeClearEstop() for explicit ESTOP clear.
void failsafeClear(FailsafeLayer layer);

// Check if any failsafe layer is active.
bool failsafeIsActive();

// Check if any failsafe layer other than WEB_TIMEOUT is active: the Latching
// Estop (ESTOP, WATCHDOG_RESET) or lost radio contact (SBUS_HW,
// SBUS_WATCHDOG, raised at boot until the first radio frame). Same lock as
// failsafeIsActive(), no heap.
//
// For the Foot Kill Line while a SyRen shares the Sabertooth's drive wire
// (include/foot_kill_line.h, #599): there the web drive timeout leaves the
// line, and so the dome's S2, alone. Call it outside any robotStateMux
// section: it takes that lock itself.
bool failsafeIsActiveExceptWebTimeout();

// Explicit ESTOP clear: only this function can clear the ESTOP layer.
// Called from api_estop.cpp when operator requests estop/clear.
void failsafeClearEstop();

// Latch hook: called by failsafeTrigger() for the two Latching Estop layers
// (ESTOP and WATCHDOG_RESET) and the two lost-radio-contact layers (SBUS_HW,
// SBUS_WATCHDOG), on every trigger of any of them, from inside the gate's
// critical section, after the robotState mirrors have been set. So a writer
// that reads robotState.estop under the same lock can never act on the old
// value after the hook has run. Never for WEB_TIMEOUT, never on a clear.
//
// It exists for actions that must follow a latch or a radio loss even when
// the task that normally acts on them is not running: the Foot Kill Line
// (include/foot_kill_line.h) drops its pin from here, so a latch or a radio
// loss reaches the feet while DriveTask is stalled. The hook may only stop
// things: DriveTask is what lets them go again once contact returns. The hook
// must therefore be callable with a spinlock held and interrupts off, from any
// task: no heap, no lock, no log, no blocking -- a register write.
//
// Set once from setup(), before any task is created (it is then read without
// a lock); nullptr, the default, means no hook.
using FailsafeLatchHook = void (*)();
void failsafeSetLatchHook(FailsafeLatchHook hook);

// Edge-detect web-drive timeout state and sync into WEB_TIMEOUT layer.
// Call once per DriveTask tick with the resolved webTimedOut bool from DriveArbiter.
// Triggers WEB_TIMEOUT on first true; clears on first false. No-op on repeated same state.
void failsafeUpdateWebTimeout(bool webTimedOut);
