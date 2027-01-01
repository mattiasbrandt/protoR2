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
//   - stateOf(): esp_ota_get_state_partition(): the entry whose sequence maps
//     to the slot and whose CRC is good, else ESP_ERR_NOT_FOUND.
//   - setBoot(): esp_ota_set_boot_partition(): image_validate() of the slot,
//     then esp_rewrite_ota_data(): the entry that is not the active one gets
//     the first sequence at or above the active one's that maps to the slot,
//     state NEW.
//   - markValid() / markInvalid(): esp_ota_current_ota_is_workable(); marking
//     invalid first asks esp_ota_check_rollback_is_possible(): the entry that
//     is not active must be valid and its slot's image must validate.
//   - usbInstall(): boot_app0.bin at 0xe000 (the Arduino builder's
//     FLASH_EXTRA_IMAGES): entry 0 is sequence 1, state 0xFFFFFFFF (UNDEFINED),
//     a good CRC; entry 1 is sequence 0, state and CRC 0xFFFFFFFF, so its CRC
//     does not match.
//
// slot = (seq - 1) % 2.
// =============================================================================
#pragma once

#include <stdint.h>

#include "../../../astropixels/src/update/update_rules.h"

constexpr uint32_t kOtaSeqErased = 0xFFFFFFFFu;

struct OtaEntryModel {
    uint32_t seq;
    DomeSlotState state;
    bool crcOk;
};

struct OtaBootloaderModel {
    OtaEntryModel entry[2] = {{kOtaSeqErased, DomeSlotState::kUndefined, false},
                              {kOtaSeqErased, DomeSlotState::kUndefined, false}};
    bool imageOk[2] = {true, true};  // whether each slot's image validates
    int running = 0;                 // the slot this start booted

    static int slotOf(const OtaEntryModel& e) { return (int)((e.seq - 1) % 2); }

    static bool valid(const OtaEntryModel& e) {
        return e.seq != kOtaSeqErased && e.crcOk && e.state != DomeSlotState::kInvalid &&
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
        entry[0] = {1, DomeSlotState::kUndefined, true};
        entry[1] = {0, DomeSlotState::kUndefined, false};
        boot();
    }

    void boot() {
        for (OtaEntryModel& e : entry) {
            if (e.crcOk && e.state == DomeSlotState::kPending) {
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

    DomeSlotState stateOf(int slot) const {
        for (const OtaEntryModel& e : entry) {
            if (e.crcOk && slotOf(e) == slot) {
                return e.state;
            }
        }
        return DomeSlotState::kNone;
    }

    DomeSlotState runningState() const { return stateOf(running); }
    int other() const { return running == 0 ? 1 : 0; }
    DomeSlotState otherState() const { return stateOf(other()); }

    bool setBoot(int slot) {
        if (!imageOk[slot]) {
            return false;
        }
        const int a = active();
        if (a < 0) {
            entry[0] = {(uint32_t)slot + 1, DomeSlotState::kNew, true};
            return true;
        }
        uint32_t seq = ((uint32_t)slot + 1) % 2;
        while (entry[a].seq > seq) {
            seq += 2;
        }
        entry[a == 0 ? 1 : 0] = {seq, DomeSlotState::kNew, true};
        return true;
    }

    // An upload into the other slot, finished: Update.end() sets it to boot.
    bool upload() {
        imageOk[other()] = true;
        return setBoot(other());
    }

    void markValid() {
        const int a = active();
        if (a >= 0) entry[a].state = DomeSlotState::kValid;
    }

    bool markInvalid() {
        const int a = active();
        if (a < 0) return false;
        const OtaEntryModel& last = entry[a == 0 ? 1 : 0];
        if (!valid(last) || !imageOk[slotOf(last)]) {
            return false;  // ESP_ERR_OTA_ROLLBACK_FAILED
        }
        entry[a].state = DomeSlotState::kInvalid;
        return true;
    }
};
