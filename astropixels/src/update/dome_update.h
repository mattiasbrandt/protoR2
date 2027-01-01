// =============================================================================
// astropixels/src/update/dome_update.h
//
// The self-proving update and Go back on the device (ADR 0072), over the pure
// rules in update_rules.h.
//
// The Arduino core marks a new image valid before setup() unless the sketch
// defines verifyRollbackLater() returning true (esp32-hal-misc.c, initArduino(),
// under CONFIG_APP_ROLLBACK_ENABLE). dome_update.cpp defines it, so a new image
// stays pending until the owner loop proves it: without a USB cable and an
// open dome, a crash loop in a new image costs nothing but a restart.
//
// The bootloader must be built with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE for a
// pending image to be aborted at its next start. A WiFi update never rewrites
// the bootloader; a USB install writes the one in the framework libs. A running
// image the bootloader left NEW means it has no rollback, and is logged.
// =============================================================================
#pragma once

#include <stdint.h>

#include "update_rules.h"

// What GET /api/status reports as `update`.
struct DomeUpdateStatus {
    const char* state;            // domeUpdateStateWord()
    const char* previousVersion;  // the version Go back returns to; "" when it cannot
    bool canGoBack;
};

// setup(), before the owner loop's first pass and before the network: reads
// both slots, and verifies the other slot's image once if Go back could use
// it (a read and hash of the whole image; its time is not measured yet).
void domeUpdateBegin();

// The owner loop, every pass: loopMs is its time since its first pass. Marks
// the image valid once it has proven itself; a flash write, once per update.
// True on the pass that wrote, so the loop can leave that pass out of its timing.
bool domeUpdateProofPass(uint32_t loopMs);

// A start step of the dome's own failed (kDomeStartFault* bit). Any task.
void domeUpdateReportStartFault(uint32_t fault);

// An upload has begun writing the other slot: its bytes are no longer what its
// state vouches for, so Go back is gone until the next start. Any task.
void domeUpdateNoteOtherSlotWritten();

// An upload or an OTA push completed and set the other slot to boot: the
// switch is latched until the restart. Any task.
void domeUpdateNoteSlotsSwitchedByUpload();

// Whether an HTTP upload must be refused at its first chunk, before Update is
// touched: this image is still pending, or a switch is latched
// (domeUploadRefused()). Any task.
bool domeUpdateUploadRefused();

// Whether ArduinoOTA may take a push now: the same rule. ArduinoOTA writes
// before any callback can refuse, so it is not serviced while this is false.
bool domeUpdateOtaMayRun();

void domeUpdateStatusRead(DomeUpdateStatus* out);

// POST /api/update/revert: decides, and for kBootOther or kRollBack has
// already switched the slots when it returns; the caller answers, then asks
// the owner loop for the restart. After a Go back this start, kRestartAgain:
// nothing is written, and the caller asks for the restart again. A switch the
// flash refused answers kNoPreviousVersion. Web server task.
DomeRevert domeUpdateRevert();
