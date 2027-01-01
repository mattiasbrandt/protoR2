// =============================================================================
// test/stubs/include/ota_bootloader_model.h
//
// A host stand-in for the two otadata entries and what ESP-IDF 5.5.6 does with
// them, so a dome update test can restart and see which image the next start
// boots. Read from the framework source, not assumed:
//
//   - boot(): bootloader_utility.c get_selected_boot_partition(), lines
//     393-447: every PENDING_VERIFY entry is marked ABORTED, then the valid
//     entry with the highest sequence is booted, NEW becoming PENDING_VERIFY;
//     with no valid entry and no factory app, ota_0 boots.
//   - valid: bootloader_common_ota_select_valid(): a sequence that is not
//     0xFFFFFFFF, a state that is neither INVALID nor ABORTED, a good CRC.
//   - setBoot(): esp_ota_ops.c esp_rewrite_ota_data(): the entry that is not
//     the active one gets the first sequence at or above the active one's that
//     maps to the slot, state NEW.
//   - markValid() / markInvalid(): esp_ota_current_ota_is_workable().
//   - usbInstall(): what a USB install leaves, boot_app0.bin at 0xe000 (the
//     Arduino builder's FLASH_EXTRA_IMAGES): ota_0 at sequence 1 with state
//     0xFFFFFFFF (UNDEFINED) and a good CRC, and the second entry blank.
//
// Sequence 0 here stands for the erased 0xFFFFFFFF; slot = (seq - 1) % 2.
// =============================================================================
#pragma once

#include <stdint.h>

#include "../../../astropixels/src/update/update_rules.h"

struct OtaEntryModel {
    uint32_t seq;
    DomeSlotState state;
};

struct OtaBootloaderModel {
    OtaEntryModel entry[2];
    int running;  // the slot this start booted

    static int slotOf(const OtaEntryModel& e) { return (int)((e.seq - 1) % 2); }

    static bool valid(const OtaEntryModel& e) {
        return e.seq != 0 && e.state != DomeSlotState::kInvalid &&
               e.state != DomeSlotState::kAborted;
    }

    int active() const {
        if (valid(entry[0]) && valid(entry[1])) {
            return entry[0].seq >= entry[1].seq ? 0 : 1;
        }
        if (valid(entry[0])) return 0;
        if (valid(entry[1])) return 1;
        return -1;
    }

    void usbInstall() {
        entry[0] = {1, DomeSlotState::kUndefined};
        entry[1] = {0, DomeSlotState::kNone};
        boot();
    }

    void boot() {
        for (OtaEntryModel& e : entry) {
            if (e.seq != 0 && e.state == DomeSlotState::kPending) {
                e.state = DomeSlotState::kAborted;
            }
        }
        const int a = active();
        if (a < 0) {
            running = 0;
            return;
        }
        running = slotOf(entry[a]);
        if (entry[a].state == DomeSlotState::kNew) {
            entry[a].state = DomeSlotState::kPending;
        }
    }

    // esp_ota_get_state_partition(): the entry that maps to the slot, else
    // ESP_ERR_NOT_FOUND (kNone).
    DomeSlotState stateOf(int slot) const {
        for (const OtaEntryModel& e : entry) {
            if (e.seq != 0 && slotOf(e) == slot) {
                return e.state;
            }
        }
        return DomeSlotState::kNone;
    }

    DomeSlotState runningState() const { return stateOf(running); }
    int other() const { return running == 0 ? 1 : 0; }
    DomeSlotState otherState() const { return stateOf(other()); }

    void setBoot(int slot) {
        const int a = active();
        if (a < 0) {
            entry[0] = {(uint32_t)slot + 1, DomeSlotState::kNew};
            return;
        }
        uint32_t seq = ((uint32_t)slot + 1) % 2;
        while (entry[a].seq > seq) {
            seq += 2;
        }
        entry[a == 0 ? 1 : 0] = {seq, DomeSlotState::kNew};
    }

    // An upload into the other slot, finished: Update.end() sets it to boot.
    void upload() { setBoot(other()); }

    void markValid() {
        const int a = active();
        if (a >= 0) entry[a].state = DomeSlotState::kValid;
    }

    void markInvalid() {
        const int a = active();
        if (a >= 0) entry[a].state = DomeSlotState::kInvalid;
    }
};
