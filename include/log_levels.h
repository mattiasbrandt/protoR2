// =============================================================================
// include/log_levels.h
//
// The log levels every PA_LOG_* line is checked against, and the boot default
// each env must declare. Role-free: both firmwares read it (ADR 0072).
// config.h includes it, so the body reads the same text it always did.
// =============================================================================
#pragma once

#include <stdint.h>

constexpr uint8_t PA_LOG_LEVEL_ERROR = 1;
constexpr uint8_t PA_LOG_LEVEL_WARN = 2;
constexpr uint8_t PA_LOG_LEVEL_INFO = 3;
constexpr uint8_t PA_LOG_LEVEL_DEBUG = 4;

// PA_LOG_LEVEL controls USB debug serial verbosity on UART0.
// - PA_LOG_LEVEL_ERROR (1): loss of function only  --  init/mount failures, failed
//   allocations, unrecoverable driver errors, watchdog-reset detection
// - PA_LOG_LEVEL_WARN  (2): errors plus safety warnings  --  failsafe layer triggers,
//   SBUS watchdog fired, hardware failsafe asserted, estop events, rejected unsafe
//   commands. The recommended minimum: "faults only" means this tier, so a quiet log
//   still reports failsafe activity.
// - PA_LOG_LEVEL_INFO  (3): normal boot health, service bring-up, state transitions
// - PA_LOG_LEVEL_DEBUG (4): verbose development logging, including lower-priority events
// Set via -DPA_LOG_LEVEL=N in platformio.ini build_flags, per environment.
// This is only the boot default until NVS config loads; the runtime level is the
// operator's saved logLevel (Setup page).
//
// Required, not defaulted (#244). This used to fall back to DEBUG when unset, so an
// environment that forgot to declare it shipped verbose logging silently -- extra
// serial output, timing cost and flash, with nothing to say why. Every environment
// now declares its own value, and a missing one is a build error rather than a quiet
// wrong image, the same reasoning as config.h's PA_BOARD guard.
#if !defined(PA_LOG_LEVEL)
  #error "PA_LOG_LEVEL must be defined by platformio.ini build_flags for this environment"
#endif
