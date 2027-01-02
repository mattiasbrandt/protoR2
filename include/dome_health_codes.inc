// =============================================================================
// include/dome_health_codes.inc
//
// The Dome Controller's health codes (include/dome_health.h): one X(name) per
// code a judge can give a Health Signal, beside `ok` and `not_read`, which every
// signal shares and dome_health.h names itself. The name is the code's wire
// text in /api/status healthCodes and /api/health/detail signals, so it is
// snake_case and never renamed; at most kDomeHealthCodeNameMax characters.
//
// A source that reports its own signals appends its codes here (#640), in its
// own block. No other list of codes exists on the firmware side.
// =============================================================================

// memory: the Internal Data Heap's largest free block, and failed allocations.
X(heap_low)
X(heap_critical)
X(alloc_failed)

// loop: the owner loop's start-to-start gap over the last two minutes.
X(loop_slow)
X(loop_stalled)

// stacks: the least free stack of any dome task.
X(stack_low)
X(stack_critical)

// web: the web server turned requests or connections away.
X(web_refused)
