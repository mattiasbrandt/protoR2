// =============================================================================
// astropixels/src/update/dome_update.cpp
//
// The self-proving update and Go back on the device (dome_update.h).
// =============================================================================

#include "dome_update.h"

#include <Arduino.h>
#include <Update.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <freertos/FreeRTOS.h>
#include <string.h>

#include "image_identity.h"
#include "logging.h"

static const char* TAG = "Update";

// C linkage: the core's weak default is a C function (esp32-hal-misc.c), and a
// C++-mangled definition would leave it in place, so the image would mark
// itself valid before setup() without anything saying so.
extern "C" bool verifyRollbackLater() {
    return true;
}

namespace {

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

// Set once in domeUpdateBegin(), before any other task runs, except where
// noted. s_running changes once, pending to valid, on the owner loop.
const esp_partition_t* s_otherPartition = nullptr;
DomeSlotState s_running = DomeSlotState::kNone;
DomeSlotState s_other = DomeSlotState::kNone;
ImageFirmware s_otherFirmware = ImageFirmware::kUnknown;
bool s_otherVerified = false;
char s_otherVersion[STATUS_VERSION_STAMP_MAX] = "";

// Written from other tasks, under s_mux.
uint32_t s_startFaults = 0;
bool s_otherWritten = false;
// otadata was switched this start (update_rules.h): latched until the restart.
DomeSwitch s_switched = DomeSwitch::kNone;
// An otadata write is in flight: the proof's or Go back's. Claimed under s_mux
// before the write, released after it, so the two never write at once.
bool s_claimed = false;

// The owner loop's own.
bool s_proofDone = false;

DomeSlotState slotState(const esp_partition_t* partition) {
    esp_ota_img_states_t state;
    if (partition == nullptr || esp_ota_get_state_partition(partition, &state) != ESP_OK) {
        return DomeSlotState::kNone;
    }
    switch (state) {
        case ESP_OTA_IMG_NEW:
            return DomeSlotState::kNew;
        case ESP_OTA_IMG_PENDING_VERIFY:
            return DomeSlotState::kPending;
        case ESP_OTA_IMG_VALID:
            return DomeSlotState::kValid;
        case ESP_OTA_IMG_INVALID:
            return DomeSlotState::kInvalid;
        case ESP_OTA_IMG_ABORTED:
            return DomeSlotState::kAborted;
        case ESP_OTA_IMG_UNDEFINED:
        default:
            return DomeSlotState::kUndefined;
    }
}

// Called with s_mux held.
DomeRevertInputs revertInputsLocked(bool updateRunning) {
    DomeRevertInputs in = {};
    in.updateRunning = updateRunning;
    in.running = s_running;
    in.otherIntact = s_otherVerified && !s_otherWritten;
    in.other = s_other;
    in.otherFirmware = s_otherFirmware;
    in.switched = s_switched;
    in.proofWriting = s_claimed;
    return in;
}


}  // namespace

void domeUpdateBegin() {
    s_running = slotState(esp_ota_get_running_partition());
    s_otherPartition = esp_ota_get_next_update_partition(nullptr);
    s_other = slotState(s_otherPartition);

    // The other slot's version comes from its marker, never from its app
    // description (include/image_identity.h). Only the marker's prefix is read.
    uint8_t prefix[kImageIdentityPrefixBytes];
    if (s_otherPartition != nullptr &&
        esp_partition_read(s_otherPartition, 0, prefix, sizeof(prefix)) == ESP_OK) {
        const ImageIdentity other = imageIdentityRead(prefix, sizeof(prefix));
        s_otherFirmware = other.firmware;
        strncpy(s_otherVersion, other.version, sizeof(s_otherVersion) - 1);
        s_otherVersion[sizeof(s_otherVersion) - 1] = '\0';
    }

    // Verified only when the rule would offer it: a slot's state says nothing
    // about its bytes, and an upload that failed part-way leaves the old state
    // over a half-written image.
    const DomeRevertInputs asIfIntact = {false, s_running, s_other, s_otherFirmware, true,
                                         DomeSwitch::kNone, false};
    if (domeRevertDecide(asIfIntact) != DomeRevert::kNoPreviousVersion) {
        const esp_partition_pos_t position = {s_otherPartition->address, s_otherPartition->size};
        esp_image_metadata_t metadata;
        s_otherVerified = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &position, &metadata) == ESP_OK;
        if (!s_otherVerified) {
            PA_LOG_WARN(TAG, "the previous firmware %s did not verify; Go back is off", s_otherVersion);
        }
    }

    if (s_running == DomeSlotState::kPending) {
        PA_LOG_INFO(TAG, "new firmware: kept after %u s with no start-up fault",
                    (unsigned)(kDomeProofMs / 1000));
    } else if (s_running == DomeSlotState::kNew) {
        PA_LOG_WARN(TAG,
                    "the bootloader does not check new firmware: a bad update will not be undone "
                    "until the bootloader is installed over USB");
    }
}

bool domeUpdateProofPass(uint32_t loopMs) {
    if (s_proofDone) {
        return false;
    }
    DomeProofInputs in = {};
    in.loopStarted = true;
    in.loopMs = loopMs;
    bool claimedNow = false;
    taskENTER_CRITICAL(&s_mux);
    in.running = s_running;
    in.startFaults = s_startFaults;
    in.switched = s_switched;
    const DomeProof step = domeProofStep(in);
    // A Go back writing right now: wait a pass and decide again, when it has
    // either switched (the proof then does nothing) or failed.
    if (step == DomeProof::kProven && !s_claimed) {
        s_claimed = true;
        claimedNow = true;
    }
    taskEXIT_CRITICAL(&s_mux);

    switch (step) {
        case DomeProof::kWaiting:
            return false;
        case DomeProof::kNothingToProve:
            s_proofDone = true;
            return false;
        case DomeProof::kHeld:
            s_proofDone = true;
            PA_LOG_WARN(TAG,
                        "start-up fault (the web server did not start): this firmware stays "
                        "unproven, and the next restart returns the previous one");
            return false;
        case DomeProof::kProven:
            break;
    }
    if (!claimedNow) {
        return false;
    }
    s_proofDone = true;
    const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    taskENTER_CRITICAL(&s_mux);
    if (err == ESP_OK) {
        s_running = DomeSlotState::kValid;
    }
    s_claimed = false;
    taskEXIT_CRITICAL(&s_mux);
    if (err != ESP_OK) {
        PA_LOG_ERROR(TAG,
                     "could not mark this firmware proven (%s); the next restart returns the "
                     "previous one",
                     esp_err_to_name(err));
    } else {
        PA_LOG_INFO(TAG, "new firmware proven and kept");
    }
    return true;
}

void domeUpdateReportStartFault(uint32_t fault) {
    taskENTER_CRITICAL(&s_mux);
    s_startFaults |= fault;
    taskEXIT_CRITICAL(&s_mux);
}

void domeUpdateNoteOtherSlotWritten() {
    taskENTER_CRITICAL(&s_mux);
    s_otherWritten = true;
    taskEXIT_CRITICAL(&s_mux);
}

void domeUpdateNoteSlotsSwitchedByUpload() {
    taskENTER_CRITICAL(&s_mux);
    s_switched = DomeSwitch::kUpload;
    taskEXIT_CRITICAL(&s_mux);
}

bool domeUpdateUploadRefused() {
    taskENTER_CRITICAL(&s_mux);
    const bool refused = domeUploadRefused(s_running, s_switched);
    taskEXIT_CRITICAL(&s_mux);
    return refused;
}

bool domeUpdateOtaMayRun() {
    return !domeUpdateUploadRefused();
}

void domeUpdateStatusRead(DomeUpdateStatus* out) {
    if (out == nullptr) {
        return;
    }
    const bool updateRunning = Update.isRunning();
    taskENTER_CRITICAL(&s_mux);
    const DomeRevertInputs in = revertInputsLocked(updateRunning);
    taskEXIT_CRITICAL(&s_mux);
    const DomeRevert verdict = domeRevertDecide(in);
    out->canGoBack = verdict == DomeRevert::kBootOther || verdict == DomeRevert::kRollBack;
    out->state = domeUpdateStateWord(in.running);
    out->previousVersion = out->canGoBack ? s_otherVersion : "";
}

DomeRevert domeUpdateRevert() {
    const bool updateRunning = Update.isRunning();
    taskENTER_CRITICAL(&s_mux);
    const DomeRevert verdict = domeRevertDecide(revertInputsLocked(updateRunning));
    const bool writes = verdict == DomeRevert::kBootOther || verdict == DomeRevert::kRollBack;
    if (writes) {
        s_claimed = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (!writes) {
        return verdict;
    }

    const esp_err_t err = verdict == DomeRevert::kBootOther
                              ? esp_ota_set_boot_partition(s_otherPartition)
                              : esp_ota_mark_app_invalid_rollback();
    taskENTER_CRITICAL(&s_mux);
    if (err == ESP_OK) {
        s_switched = DomeSwitch::kGoBack;
    } else {
        // Released, so a failed switch blocks nothing until the next start.
        s_otherVerified = false;
    }
    s_claimed = false;
    taskEXIT_CRITICAL(&s_mux);
    if (err != ESP_OK) {
        PA_LOG_WARN(TAG, "Go back to %s refused by the flash (%s)", s_otherVersion,
                    esp_err_to_name(err));
        return DomeRevert::kNoPreviousVersion;
    }
    PA_LOG_WARN(TAG, "going back to %s at the restart", s_otherVersion);
    return verdict;
}
