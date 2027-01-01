// =============================================================================
// astropixels/src/servo/boot_release.cpp
//
// The start-up release (boot_release.h). Pure apart from the log: the bus is
// the caller's, so the native tests hand it a recorder.
// =============================================================================

#include "boot_release.h"

#include "logging.h"
#include "pca9685_regs.h"

static const char* TAG = "Servos";

namespace {

bool listHas(const DomeReleaseEntry* out, size_t count, uint8_t address) {
    for (size_t i = 0; i < count; i++) {
        if (out[i].address == address) {
            return true;
        }
    }
    return false;
}

void listAdd(DomeReleaseEntry* out, size_t* count, size_t capacity, const char* name,
             uint8_t address) {
    if (*count >= capacity || !pca9685AddressUsable(address) || listHas(out, *count, address)) {
        return;
    }
    out[*count] = {name, address};
    (*count)++;
}

}  // namespace

size_t domeBootReleaseList(const DomeServoController* defaults, size_t defaultCount,
                           const DomeServoController* stored, size_t storedCount,
                           const uint8_t* everFitted, size_t everFittedCount,
                           DomeReleaseEntry* out, size_t outCapacity) {
    size_t count = 0;
    if (out == nullptr) {
        return 0;
    }
    for (size_t i = 0; defaults != nullptr && i < defaultCount; i++) {
        listAdd(out, &count, outCapacity, defaults[i].name, defaults[i].address);
    }
    for (size_t i = 0; stored != nullptr && i < storedCount; i++) {
        listAdd(out, &count, outCapacity, stored[i].name, stored[i].address);
    }
    for (size_t i = 0; everFitted != nullptr && i < everFittedCount; i++) {
        listAdd(out, &count, outCapacity, nullptr, everFitted[i]);
    }
    return count;
}

size_t domeBootRelease(const DomeReleaseEntry* list, size_t count, DomeI2cWriteRegister write) {
    size_t answered = 0;
    for (size_t i = 0; list != nullptr && write != nullptr && i < count; i++) {
        const DomeReleaseEntry& entry = list[i];
        // Checked again here, not only when the list was built: this is the
        // one write that reaches every controller, and 0x70 would reach all of
        // them at once.
        if (!pca9685AddressUsable(entry.address)) {
            continue;
        }
        const bool ack = write(entry.address, PCA9685_REG_ALL_LED_OFF_H, PCA9685_LED_FULL);
        if (ack) {
            answered++;
        }
        if (entry.name == nullptr) {
            // Known only from an earlier store: nothing may be fitted there now,
            // so silence is not news.
            if (!ack) {
                PA_LOG_DEBUG(TAG, "PCA9685 at 0x%02X: not answering", entry.address);
            }
            continue;
        }
        if (ack) {
            PA_LOG_INFO(TAG, "\"%s\" (PCA9685 at 0x%02X): outputs released", entry.name,
                        entry.address);
        } else {
            PA_LOG_WARN(TAG, "\"%s\" (PCA9685 at 0x%02X): not answering. Check its power and cable.",
                        entry.name, entry.address);
        }
    }
    return answered;
}
