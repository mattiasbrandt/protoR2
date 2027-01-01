// =============================================================================
// astropixels/src/update/update_rules.h
//
// The rules of a self-proving update and of Go back, pure: the device side
// (dome_update.h) reads the slots and the clock and hands them in.
//
// A new image is kept only once it has proven itself: kDomeProofMs of owner-loop
// time, counted from the loop's first pass, with no start-up fault in the
// dome's own parts. Until then it is pending, and a restart returns the
// previous image: the bootloader marks a pending image aborted on the next
// start and boots the valid one behind it (bootloader_utility.c,
// get_selected_boot_partition()). Nothing here marks an image invalid, and no
// fault is a network's: a dome still waiting for its network is an ordinary
// state, and a wrong WiFi password never undoes a good update (ADR 0032).
//
// Go back boots the image in the other slot, and only one something vouches
// for (domeRevertDecide()).
// =============================================================================
#pragma once

#include <stdint.h>

#include "image_identity.h"

// An app slot's otadata state, as esp_ota_get_state_partition() reports it;
// kNone when no entry names the slot (ESP_ERR_NOT_FOUND).
enum class DomeSlotState : uint8_t { kNone, kNew, kPending, kValid, kInvalid, kAborted, kUndefined };

constexpr uint32_t kDomeProofMs = 30000;

// A start-up fault: one bit per start step of the dome's own that can fail.
// The web server was asked to start and could not. One that was never asked,
// because there is no network yet, sets nothing.
constexpr uint32_t kDomeStartFaultWebServer = 1u << 0;
constexpr uint32_t kDomeStartFaultsAll = kDomeStartFaultWebServer;

struct DomeProofInputs {
    DomeSlotState running;  // this image's slot
    bool loopStarted;       // the owner loop has made its first pass
    uint32_t loopMs;        // owner-loop time since that first pass
    uint32_t startFaults;   // kDomeStartFault* bits
};

enum class DomeProof : uint8_t {
    kNothingToProve,  // this image is not pending: proven, or installed over USB
    kWaiting,         // pending, and not yet kDomeProofMs of loop time
    kHeld,            // pending, and a start-up fault keeps it so
    kProven,          // mark it valid now, once
};

DomeProof domeProofStep(const DomeProofInputs& in);

// GET /api/status update.state for the running image: `pending` while it
// proves itself, `proven` once marked valid, `unknown` otherwise - installed
// over USB (UNDEFINED), or NEW, which only a bootloader without rollback leaves
// for a running image.
const char* domeUpdateStateWord(DomeSlotState running);

struct DomeRevertInputs {
    bool updateRunning;            // an upload or an OTA push is writing the other slot now
    DomeSlotState running;
    DomeSlotState other;
    ImageFirmware otherFirmware;   // the other slot's marker
    bool otherIntact;              // it verified at boot, and no upload has written it since
};

enum class DomeRevert : uint8_t {
    kBusy,               // an upload is writing; ask again
    kNoPreviousVersion,  // nothing vouches for the other slot
    kBootOther,          // esp_ota_set_boot_partition(other): it starts as new and proves itself again
    kRollBack,           // this image is pending: mark it invalid, and the valid one behind it boots as it is
};

// Only an other slot something vouches for is booted, so going back cannot
// loop: VALID (it proved itself here) or UNDEFINED (a USB install's boot_app0.bin
// gives ota_0 that state, and the bootloader boots it as good), holding a
// protoR2astropixels image that verified and that no upload has touched since.
// A slot with no entry, or NEW, pending, invalid or aborted, is never offered.
//
// From a pending image, Go back marks it invalid rather than setting the other
// slot to boot: set that way, the other image would start as new, and the
// bootloader aborts every pending entry on the next start - if it then failed
// to prove itself, no valid entry would be left and ota_0 would boot unguarded.
DomeRevert domeRevertDecide(const DomeRevertInputs& in);
