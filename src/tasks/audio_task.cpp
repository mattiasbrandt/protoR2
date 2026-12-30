// =============================================================================
// src/tasks/audio_task.cpp
//
// AudioTask  --  sole writer to the audio module's serial TX (PIN_AUDIO_TX).
//
// Imperative adapter for the Audio Step Core (audio_task_step, ADR 0014):
//   - Gathers one generation of inputs per loop iteration (config, RobotState).
//   - Calls the step phases in loop order and executes their plain-data actions.
//   - Owns every side effect: driver init and playback calls, the audio UART
//     claim (audioUartClaim/audioUartRelease, which is only an arbitration on a
//     board without PA_CAP_DEDICATED_AUDIO_UART) around status queries and
//     catalog refreshes, NVS binding-cache refresh, RobotState audio-zone
//     writes. The CHIRP driver also claims inside two calls this task makes:
//     begin() for its bank summary, and playBackgroundTrack() to hear the
//     module's answer (src/drivers/audio_chirp.cpp).
// Decision logic (lifecycle transitions, '$'/command translation, playback
// policy invocation, volume and random-mode state, status/catalog gating)
// lives in the step core.
//
// Feature toggle: enable_audio is staged at reboot (ADR 0027). The task is
// only spawned when enabled at boot; the audioQueue* helpers gate on the
// boot-latched state and return true (accepted-and-discarded) when disabled.
//
// Core assignment: Core 0 (non-RT).
// Reason: begin() and every query block for hundreds of ms, and without
// PA_CAP_DEDICATED_AUDIO_UART the TX is a software bit-bang that additionally
// holds a portMUX critical section for ~1.04 ms PER BYTE, released between
// bytes (src/drivers/audio_soft_uart_tx.h). A command is that many times over,
// and how many bytes it is depends on the module: 2 for an MP3 Trigger track,
// 4 to 6 for a DY-SV5W frame, 15 for a CHIRP "PLAY:12,2,C,66" -- 22 when a
// Background Track is held and a "STOP:1" goes first. Keeping AudioTask
// on Core 0 prevents any interaction with DriveTask / ServoTask timing on
// Core 1 either way.
//
// Driver selection: the Sound Component Member, a runtime setting staged at
// reboot (ADR 0042). Every image carries a driver for every supported sound
// module; PA_AUDIO_DRIVER now only names the one a controller that has never
// been told starts with. Which instance runs it is not this task's to decide --
// setup() binds it (include/audio_sound_member.h) so the status surfaces name
// the configured module on a boot where this task is never created.
// =============================================================================

#include "audio_task.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>
#include "audio_catalog_gate.h"
#include "audio_config_map.h"
#include "audio_dollar_parser.h"
#include "audio_driver.h"
#include "audio_sound_member.h"
#include "audio_task_step.h"
#include "chirp_binding_keys.h"
#include "config.h"
#include "config_nvsio.h"
#include "config_cache.h"
#include "dome_link.h"
#include "drive_motion.h"  // driveMotionIsDriving() - idle chatter waits while driving
#include "logging.h"
#include "queue_drop_tracker.h"
#include "robot_state.h"
#include "web_server.h"
#if !PA_CAP_DEDICATED_AUDIO_UART
#include "../drivers/audio_soft_uart_rx.h"
#include "soft_uart_storm_guard.h"
#endif

static const char* TAG = "AudioTask";

// How long a refresh waits for a catalog reader to leave before giving up. A
// GET /api/audio/catalog response is bounded by one chunked send, so 1.5 s is
// far past a healthy one; giving up rather than waiting is what stops a wedged
// client from holding the catalog hostage, and the refresh reports itself
// blocked instead of replacing storage a reader is still walking (#397 item 9).
static constexpr uint32_t AUDIO_CATALOG_READER_DRAIN_MS = 1500u;
static constexpr uint32_t AUDIO_CATALOG_READER_DRAIN_STEP_MS = 10u;

// The driver the boot-resolved Sound Component Member runs on. setup() bound it
// before this task existed (include/audio_sound_member.h), so it is already
// correct here and stays correct for the Core 0 surfaces below even on a boot
// where audio output is disabled and this task is never created (#380).
static AudioDriver* driver() {
    return audioActiveSoundMember().driver;
}

const char* audioGetDriverName() {
    return driver()->driverName();
}

uint8_t audioGetCapabilities() {
    return driver()->capabilities();
}

const char* audioRxStatusToken(AudioRxStatus status) {
    switch (status) {
        case AUDIO_RX_AVAILABLE:
            return "available";
        case AUDIO_RX_BLOCKED_BY_DOME_UART:
            return "blocked_by_dome_uart";
        case AUDIO_RX_NO_RESPONSE:
            return "no_response";
        case AUDIO_RX_UNKNOWN:
        default:
            return "unknown";
    }
}

const char* audioRxStatusDetail(AudioRxStatus status) {
    switch (status) {
        case AUDIO_RX_AVAILABLE:
            return "Sound module RX is available";
        case AUDIO_RX_BLOCKED_BY_DOME_UART:
            return "Held by protoR2link";
        case AUDIO_RX_NO_RESPONSE:
            return "Sound module did not respond on RX";
        case AUDIO_RX_UNKNOWN:
        default:
            return "Sound module RX status unknown";
    }
}

static void setAudioRxStatus(AudioRxStatus status) {
    taskENTER_CRITICAL(&robotStateMux);
    robotState.audio_module_rx_status = status;
    taskEXIT_CRITICAL(&robotStateMux);
}

const AudioCatalogEntry* audioGetCatalogEntries(uint16_t* count) {
    if (count) {
        *count = driver()->getCatalogEntryCount();
    }
    return driver()->getCatalogEntries();
}

const AudioCatalogBank* audioGetCatalogBanks(uint8_t* count) {
    if (count) {
        *count = driver()->getCatalogBankCount();
    }
    return driver()->getCatalogBanks();
}

bool audioIsCatalogReady() {
    return driver()->isCatalogReady();
}

AudioBankFit audioBankFitted(uint8_t bank) {
    if ((driver()->capabilities() & AudioDriver::AUDIO_CAP_CATALOG) == 0) {
        return AudioBankFit::NotFitted;
    }
    if (!audioCatalogReaderAcquire()) {
        return AudioBankFit::CatalogBusy;
    }
    const bool found = audioCatalogBankPage(driver()->getCatalogBanks(),
                                            driver()->getCatalogBankCount(), bank, nullptr);
    audioCatalogReaderRelease();
    return found ? AudioBankFit::Fitted : AudioBankFit::NotFitted;
}

// Audio output is staged at reboot (ADR 0027); when inactive, commands are
// accepted and discarded so callers (sequence engine, web routes) see the same
// success semantics as the old drain-and-discard task.
static bool audioOutputInactive() {
    return !configCacheReadActiveAudioEnabled();
}

// -----------------------------------------------------------------------------
// Queue-send helpers (non-blocking, timeout 0)
// Queue helpers gate on audioOutputInactive(): when audio is disabled at boot,
// commands return true (accepted) but are not enqueued (staged-at-reboot per ADR 0027).
// -----------------------------------------------------------------------------

bool audioQueueDollar(const char* cmd, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    if (!cmd || cmd[0] != '$') {
        return false;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_DOLLAR;
    msg.source = src;
    strncpy(msg.dollar, cmd, sizeof(msg.dollar) - 1);
    msg.dollar[sizeof(msg.dollar) - 1] = '\0';
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        logQueueDrop(QUEUE_AUDIO_CMD, "dollar command");
        return false;
    }
    return true;
}

bool audioQueuePlayTrack(uint16_t track, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    if (track == 0) {
        return false;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_PLAY_TRACK;
    msg.source = src;
    msg.track = track;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped play track command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueuePlayTrackBanked(uint16_t index, uint8_t bank, char page, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    if (index == 0 || bank == 0) {
        return false;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_PLAY_TRACK_BANKED;
    msg.source = src;
    msg.banked.index = index;
    msg.banked.bank = bank;
    msg.banked.page = page;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped play track banked command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueuePlaySlot(AudioPlaybackSlot slot, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    if (slot == AUDIO_SLOT_NONE) {
        return false;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_PLAY_SLOT;
    msg.source = src;
    msg.slot = slot;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped play slot command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueuePlayCategory(AudioPlaybackCategory category, AudioPlaybackSlot fallbackSlot,
                            CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    if (!audioPlaybackIsValidCategory(category)) {
        return false;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_PLAY_CATEGORY;
    msg.source = src;
    msg.category.category = category;
    msg.category.fallbackSlot = fallbackSlot;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped play category command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueueTrackStop(CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_TRACK_STOP;
    msg.source = src;
    audioCatalogInterruptNoteStop();
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped track stop command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueueBackgroundTrackStart(const char* dollar, uint8_t vol, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    // Refused rather than cut short: a '$' with its tail cut off names some
    // other sound.
    if (dollar == nullptr || dollar[0] != '$' ||
        strnlen(dollar, sizeof(msg.backgroundTrack.dollar)) >= sizeof(msg.backgroundTrack.dollar)) {
        return false;
    }
    msg.type = AUDIO_CMD_BACKGROUND_TRACK_START;
    msg.source = src;
    strncpy(msg.backgroundTrack.dollar, dollar, sizeof(msg.backgroundTrack.dollar) - 1);
    msg.backgroundTrack.volume = audioClampVolume(vol);
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        logQueueDrop(QUEUE_AUDIO_CMD, "Background Track start");
        return false;
    }
    return true;
}

bool audioQueueBackgroundTrackStop(CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_BACKGROUND_TRACK_STOP;
    msg.source = src;
    // A stop, so a catalog walk in progress yields to it like it does to a
    // Track Stop rather than holding it for minutes.
    audioCatalogInterruptNoteStop();
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        logQueueDrop(QUEUE_AUDIO_CMD, "Background Track stop");
        return false;
    }
    return true;
}

bool audioQueueStepSound(int8_t step, CommandSource src) {
    if (step == 0) {
        return false;
    }
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_STEP_SOUND;
    msg.source = src;
    msg.step = step > 0 ? 1 : -1;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        logQueueDrop(QUEUE_AUDIO_CMD, step > 0 ? "next sound" : "previous sound");
        return false;
    }
    return true;
}

bool audioQueueSetVolume(uint8_t vol, CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_SET_VOLUME;
    msg.source = src;
    msg.volume = audioClampVolume(vol);
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped set volume command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueueQueryStatus(CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_QUERY_STATUS;
    msg.source = src;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped query status command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueueRefreshCatalog(CommandSource src) {
    if (audioOutputInactive()) {
        // Accepted and discarded (ADR 0027): audio output was off at boot, so
        // this task does not exist and nothing will ever run the refresh.
        // Settling it here is what stops a caller polling for a completion that
        // was never going to arrive.
        audioCatalogRefreshSettleOutstanding(AudioCatalogRefreshState::Blocked);
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_REFRESH_CATALOG;
    msg.source = src;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped refresh catalog command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

bool audioQueueRefreshBindings(CommandSource src) {
    if (audioOutputInactive()) {
        return true;
    }
    AudioCommand msg{};
    msg.type = AUDIO_CMD_REFRESH_BINDINGS;
    msg.source = src;
    if (xQueueSend(audioCmdQueue, &msg, 0) != pdTRUE) {
        static uint32_t lastWarnMs = 0;
        uint32_t nowMs = millis();
        if ((uint32_t)(nowMs - lastWarnMs) > 5000) {  // Rate-limit to once per 5s
            PA_LOG_WARN(TAG, "audioCmdQueue full, dropped refresh bindings command");
            lastWarnMs = nowMs;
        }
        taskENTER_CRITICAL(&robotStateMux);
        robotState.queueOverflowCount++;
        taskEXIT_CRITICAL(&robotStateMux);
        return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Playback policy adapters.
// -----------------------------------------------------------------------------
static AudioBindingCache s_audioBindings = {};

static bool refreshChirpBindingCacheFromNvs() {
    const bool catalogCapable = (driver()->capabilities() & AudioDriver::AUDIO_CAP_CATALOG) != 0;
    if (!catalogCapable) {
        s_audioBindings = AudioBindingCache{};
        return false;
    }

    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, true)) {
        s_audioBindings = AudioBindingCache{};
        return false;
    }

    PrefsReader reader(prefs);
    bool ok = audioBindingsRefresh(reader, catalogCapable, &s_audioBindings);
    prefs.end();
    return ok;
}

static const char* noneReasonToString(AudioPlaybackNoneReason reason) {
    switch (reason) {
        case AUDIO_PLAYBACK_NONE_UNKNOWN_SLOT: return "unknown slot";
        case AUDIO_PLAYBACK_NONE_TRACK_ZERO: return "track=0";
        case AUDIO_PLAYBACK_NONE_INVALID_BANKED: return "invalid banked tuple";
        case AUDIO_PLAYBACK_NONE_UNKNOWN_CATEGORY: return "unknown category";
        case AUDIO_PLAYBACK_NONE_CATEGORY_EMPTY: return "category empty";
        case AUDIO_PLAYBACK_NONE_ANTI_SPAM: return "anti-spam";
        case AUDIO_PLAYBACK_NONE_INTERVAL_NOT_READY: return "interval not ready";
        case AUDIO_PLAYBACK_NONE_INTERVAL_ZERO: return "interval zero";
        case AUDIO_PLAYBACK_NONE_DOME_SEQUENCE_ACTIVE: return "dome sequence active";
        case AUDIO_PLAYBACK_NONE_DRIVING: return "driving";
        case AUDIO_PLAYBACK_NONE_RANDOM_DISABLED: return "random disabled";
        case AUDIO_PLAYBACK_NONE_OK:
        default:
            return "none";
    }
}

static void applyAudioActiveFlags(const AudioPlaybackIntent& intent) {
    if (!intent.markAudioActive && !intent.clearAudioActive) {
        return;
    }
    taskENTER_CRITICAL(&robotStateMux);
    if (intent.clearAudioActive) {
        robotState.audioActive = false;
    }
    if (intent.markAudioActive) {
        robotState.audioActive = true;
    }
    taskEXIT_CRITICAL(&robotStateMux);
}

// Executes a resolved intent on the driver and applies its RobotState flags.
// State effects (randomMode, currentVol, cadence timestamps) are owned by the
// Audio Step Core and already applied by the phase that produced the intent.
static void executePlaybackIntent(const AudioPlaybackIntent& intent, CommandSource source) {
    switch (intent.kind) {
        case AUDIO_PLAYBACK_INTENT_PLAY_FLAT:
            if (intent.track == 0) {
                PA_LOG_WARN(TAG, "[%s] invalid PLAY_FLAT skipped (track=0)",
                            commandSourceToString(source));
                return;
            }
            driver()->playTrack(intent.track);
            if (intent.requestKind == AUDIO_PLAYBACK_REQ_RANDOM_TICK) {
                PA_LOG_DEBUG(TAG, "random track %u%s", (unsigned)intent.track,
                             intent.flatFallbackUsed ? " (flat fallback)" : "");
            } else if (intent.slot != AUDIO_SLOT_NONE) {
                PA_LOG_INFO(TAG, "[%s] play slot=%u track=%u", commandSourceToString(source),
                            (unsigned)intent.slot, (unsigned)intent.track);
            } else if (intent.category != AUDIO_CATEGORY_NONE) {
                PA_LOG_INFO(TAG, "[%s] play category=%s track=%u", commandSourceToString(source),
                            audioCategoryToString(intent.category), (unsigned)intent.track);
            } else {
                if (source == SRC_SBUS) {
                    PA_LOG_DEBUG(TAG, "[%s] play track %u", commandSourceToString(source),
                                 (unsigned)intent.track);
                } else {
                    PA_LOG_INFO(TAG, "[%s] play track %u", commandSourceToString(source),
                                (unsigned)intent.track);
                }
            }
            break;

        case AUDIO_PLAYBACK_INTENT_PLAY_BANKED:
            if (intent.index == 0 || intent.bank == 0 || intent.page < 'A' || intent.page > 'Z') {
                PA_LOG_WARN(TAG, "[%s] invalid PLAY_BANKED skipped bank=%u page=%c index=%u",
                            commandSourceToString(source), (unsigned)intent.bank, intent.page,
                            (unsigned)intent.index);
                return;
            }
            driver()->playTrackBanked(intent.index, intent.bank, intent.page);
            if (intent.slot != AUDIO_SLOT_NONE) {
                PA_LOG_INFO(TAG, "[%s] play slot=%u bank=%u page=%c index=%u",
                            commandSourceToString(source), (unsigned)intent.slot,
                            (unsigned)intent.bank, intent.page, (unsigned)intent.index);
            } else if (intent.category != AUDIO_CATEGORY_NONE) {
                // RANDOM_TICK = automatic background sound scheduler; log human-readable.
                // Other category plays (e.g. dome cue) keep the raw bank/page/index format.
                if (intent.requestKind == AUDIO_PLAYBACK_REQ_RANDOM_TICK) {
                    PA_LOG_INFO(TAG, "[%s] sound random %s -> bank=%u page=%c index=%u",
                                commandSourceToString(source), audioCategoryToString(intent.category),
                                (unsigned)intent.bank, intent.page, (unsigned)intent.index);
                } else {
                    PA_LOG_INFO(TAG, "[%s] play category=%s bank=%u page=%c index=%u",
                                commandSourceToString(source), audioCategoryToString(intent.category),
                                (unsigned)intent.bank, intent.page, (unsigned)intent.index);
                }
            } else {
                PA_LOG_INFO(TAG, "[%s] play bank=%u page=%c index=%u",
                            commandSourceToString(source), (unsigned)intent.bank, intent.page,
                            (unsigned)intent.index);
            }
            break;

        case AUDIO_PLAYBACK_INTENT_STOP:
            driver()->stop();
            PA_LOG_INFO(TAG, "[%s] stop", commandSourceToString(source));
            break;

        case AUDIO_PLAYBACK_INTENT_TRACK_STOP:
            // The vocals only: a Background Track under them plays on (ADR
            // 0054).
            driver()->stopVocals();
            PA_LOG_INFO(TAG, "[%s] track stop", commandSourceToString(source));
            break;

        case AUDIO_PLAYBACK_INTENT_BACKGROUND_TRACK_START:
            // A refusal is the driver's to log: it alone read the module's answer.
            if (!driver()->playBackgroundTrack(intent.index, intent.bank, intent.page,
                                               intent.volume)) {
                return;
            }
            PA_LOG_INFO(TAG, "[%s] Background Track bank=%u page=%c index=%u vol=%u",
                        commandSourceToString(source), (unsigned)intent.bank, intent.page,
                        (unsigned)intent.index, (unsigned)intent.volume);
            break;

        case AUDIO_PLAYBACK_INTENT_BACKGROUND_TRACK_STOP:
            driver()->stopBackgroundTrack();
            PA_LOG_INFO(TAG, "[%s] Background Track stop", commandSourceToString(source));
            break;

        case AUDIO_PLAYBACK_INTENT_SET_VOLUME:
            driver()->setVolume(intent.volume);
            PA_LOG_INFO(TAG, "[%s] volume %u", commandSourceToString(source),
                        (unsigned)intent.volume);
            break;

        case AUDIO_PLAYBACK_INTENT_RANDOM_ON:
            PA_LOG_INFO(TAG, "[%s] random mode on", commandSourceToString(source));
            break;

        case AUDIO_PLAYBACK_INTENT_RANDOM_OFF:
            PA_LOG_INFO(TAG, "[%s] random mode off", commandSourceToString(source));
            break;

        case AUDIO_PLAYBACK_INTENT_NONE:
        default:
            // An authored Background Track that resolves to nothing - its Named
            // Track set to nothing - is a WARN, as include/audio_task.h promises;
            // skipped chatter stays at DEBUG.
            if (intent.requestKind == AUDIO_PLAYBACK_REQ_BACKGROUND_TRACK_START) {
                PA_LOG_WARN(TAG, "[%s] Background Track not played (%s)",
                            commandSourceToString(source), noneReasonToString(intent.reason));
            } else {
                PA_LOG_DEBUG(TAG, "[%s] playback skipped (%s)", commandSourceToString(source),
                             noneReasonToString(intent.reason));
            }
            break;
    }

    applyAudioActiveFlags(intent);
}

// One writer for the module-state RobotState block (Audio zone, ADR 0012).
static void writeModuleState(const AudioModuleState& ms, AudioRxStatus rxStatus) {
    taskENTER_CRITICAL(&robotStateMux);
    robotState.audio_module_link_ok = ms.linkOk;
    robotState.audio_module_play_state = ms.playState;
    robotState.audio_module_device = ms.device;
    robotState.audio_module_total_tracks = ms.totalTracks;
    robotState.audio_module_current_track = ms.currentTrack;
    robotState.audio_module_missing_track = ms.missingTrack;
    robotState.audio_module_rx_status = rxStatus;
    taskEXIT_CRITICAL(&robotStateMux);
}

// -----------------------------------------------------------------------------
// Catalog refresh, and everything that has to happen around one.
// -----------------------------------------------------------------------------

// The sound-list baseline the builder last saved beside the bindings. Absent is
// a distinct answer from zero -- zero is a checksum the module can really send
// -- so this probes for the key rather than reading through a default (#397 D4).
static AudioSoundListIdentity readSavedSoundListBaseline() {
    AudioSoundListIdentity saved{};
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, true)) {
        return saved;
    }
    if (prefs.isKey(CHIRP_SOUND_LIST_CHECKSUM_KEY)) {
        saved.observed = true;
        saved.checksum = prefs.getUInt(CHIRP_SOUND_LIST_CHECKSUM_KEY, 0);
    }
    prefs.end();
    return saved;
}

// What the driver observed about the card at its last manifest read, published
// where the web handlers can see it and compared against that baseline. Called
// at boot and after every refresh, which is the comparison timing #397 D4 sets.
static void publishCatalogObservation() {
    AudioCatalogObservation observation{};
    driver()->getCatalogCompleteness(observation.completeness);
    uint32_t checksum = 0;
    observation.identity.observed = driver()->getSoundListChecksum(&checksum);
    observation.identity.checksum = checksum;
    audioCatalogObservationPublish(observation);
    audioBindingWarningEvaluate(readSavedSoundListBaseline(), observation.identity);
}

// Captured when a walk starts; the predicate below compares against it. A stop
// is counted by the enqueue helpers rather than looked for at the queue head,
// because a stop queued behind a play is exactly the case a head peek misses.
static uint32_t s_catalogWalkStopCount = 0;

static bool catalogWalkShouldStop(void* /*ctx*/) {
    bool sleeping;
    taskENTER_CRITICAL(&robotStateMux);
    sleeping = robotState.sleepMode;
    taskEXIT_CRITICAL(&robotStateMux);
    return audioCatalogInterruptFired(s_catalogWalkStopCount, sleeping);
}

static void runCatalogRefresh(CommandSource source) {
    const uint32_t requestId = audioCatalogRefreshBegin();

    // Shut the gate first, then wait for readers already inside: a
    // GET /api/audio/catalog response walks the driver's arrays once per HTTP
    // chunk, and refreshCatalog() deletes and replaces the entry allocation.
    audioCatalogGateClose();
    uint32_t waitedMs = 0;
    while (audioCatalogReadersInside() > 0 && waitedMs < AUDIO_CATALOG_READER_DRAIN_MS) {
        vTaskDelay(pdMS_TO_TICKS(AUDIO_CATALOG_READER_DRAIN_STEP_MS));
        waitedMs += AUDIO_CATALOG_READER_DRAIN_STEP_MS;
    }
    if (audioCatalogReadersInside() > 0) {
        audioCatalogGateOpen();
        audioCatalogRefreshSettled(requestId, AudioCatalogRefreshState::Blocked);
        PA_LOG_WARN(TAG, "[%s] catalog refresh skipped: a catalog read is still in flight",
                    commandSourceToString(source));
        return;
    }

    if (!audioUartClaim()) {
        audioCatalogGateOpen();
        setAudioRxStatus(AUDIO_RX_BLOCKED_BY_DOME_UART);
        audioCatalogRefreshSettled(requestId, AudioCatalogRefreshState::Blocked);
        PA_LOG_INFO(TAG, "[%s] catalog refresh skipped: DomeLink using UART",
                    commandSourceToString(source));
        return;
    }

    s_catalogWalkStopCount = audioCatalogInterruptStopCount();
    driver()->setCatalogInterrupt(catalogWalkShouldStop, nullptr);
    // The bool says only "did it work"; the outcome below says why it did not,
    // which is the difference between reporting failed and reporting interrupted.
    (void)driver()->refreshCatalog();
    const AudioCatalogRefreshOutcome outcome = driver()->lastCatalogRefreshOutcome();
    driver()->setCatalogInterrupt(nullptr, nullptr);
    audioUartRelease();
    publishCatalogObservation();
    audioCatalogGateOpen();

    AudioCatalogRefreshState settled = AudioCatalogRefreshState::Failed;
    const char* what = "FAILED";
    switch (outcome) {
        case AudioCatalogRefreshOutcome::Complete:
            settled = AudioCatalogRefreshState::Completed;
            what = "OK";
            setAudioRxStatus(AUDIO_RX_AVAILABLE);
            break;
        case AudioCatalogRefreshOutcome::Interrupted:
            settled = AudioCatalogRefreshState::Interrupted;
            what = "interrupted";
            // The module answered its manifest and the walk stopped because we
            // asked it to, which says nothing about RX -- leave that status as
            // whatever last actually measured it.
            break;
        case AudioCatalogRefreshOutcome::Failed:
        default:
            setAudioRxStatus(AUDIO_RX_NO_RESPONSE);
            break;
    }
    audioCatalogRefreshSettled(requestId, settled);
    PA_LOG_INFO(TAG, "[%s] catalog refresh %s (request=%lu)", commandSourceToString(source), what,
                (unsigned long)requestId);
}

// Play-state from unsolicited finish bytes. Does not take the dome UART (#396).
static void pumpUnsolicitedRx() {
    driver()->serviceRx();
    AudioModuleState ms{};
    driver()->getCachedState(ms);
    taskENTER_CRITICAL(&robotStateMux);
    robotState.audio_module_play_state = ms.playState;
    robotState.audio_module_current_track = ms.currentTrack;
    robotState.audio_module_missing_track = ms.missingTrack;
    taskEXIT_CRITICAL(&robotStateMux);
}

#if !PA_CAP_DEDICATED_AUDIO_UART
// Soft-UART RX storm guard, AudioTask's half (#417 F15). The ISR switches its
// own interrupt off when PIN_AUDIO_RX re-enters past what the MP3 Trigger ever
// sends; this logs it and switches it back on after the backoff. The backoff
// holds a storm to one ~50 ms burst of ISR time per period on Core 0.
static constexpr uint32_t SOFT_UART_RX_STORM_BACKOFF_MS = 5000u;

static void serviceSoftUartRxStorm(uint32_t nowMs) {
    static bool s_backingOff = false;
    static uint32_t s_offSinceMs = 0;
    if (!s_backingOff) {
        uint32_t spanUs = 0;
        if (!softUartRxStormTripped(&spanUs)) {
            return;
        }
        s_backingOff = true;
        s_offSinceMs = nowMs;
        PA_LOG_WARN(TAG,
                    "sound RX noise on GPIO %u: %u edges in %lu us - RX off for %lu ms "
                    "(an unplugged MP3 Trigger needs a pull-up on this pin)",
                    (unsigned)PIN_AUDIO_RX, (unsigned)(SOFT_UART_STORM_MAX_ENTRIES + 1u),
                    (unsigned long)spanUs, (unsigned long)SOFT_UART_RX_STORM_BACKOFF_MS);
        return;
    }
    if ((uint32_t)(nowMs - s_offSinceMs) < SOFT_UART_RX_STORM_BACKOFF_MS) {
        return;
    }
    s_backingOff = false;
    if (softUartRxRearm()) {
        PA_LOG_INFO(TAG, "sound RX re-armed on GPIO %u", (unsigned)PIN_AUDIO_RX);
    } else {
        PA_LOG_ERROR(TAG, "sound RX re-arm refused on GPIO %u - RX stays off",
                     (unsigned)PIN_AUDIO_RX);
    }
}
#endif

// Human-readable command names for the step core's ignore-reason logs.
static const char* playCommandName(AudioCommandType type) {
    switch (type) {
        case AUDIO_CMD_DOLLAR:            return "dollar command";
        case AUDIO_CMD_PLAY_TRACK:        return "play track";
        case AUDIO_CMD_PLAY_SLOT:         return "slot play";
        case AUDIO_CMD_PLAY_TRACK_BANKED: return "banked play";
        case AUDIO_CMD_PLAY_CATEGORY:     return "category play";
        case AUDIO_CMD_REFRESH_CATALOG:   return "catalog refresh";
        case AUDIO_CMD_REFRESH_BINDINGS:  return "binding cache refresh";
        case AUDIO_CMD_BACKGROUND_TRACK_START: return "Background Track start";
        case AUDIO_CMD_STEP_SOUND:        return "next/previous sound";
        default:                          return "command";
    }
}

// -----------------------------------------------------------------------------
// audioTask()
//
// Imperative adapter for the Audio Step Core (ADR 0014): gathers one
// generation of inputs per iteration, calls the step phases in loop order,
// and executes the returned plain-data actions on the driver, the dome-UART
// arbitration, and the RobotState audio zone.
//
// Feature toggle: task is only spawned when audio output is enabled at boot
// (staged at reboot per ADR 0027). When disabled at boot, this task does not run.
// -----------------------------------------------------------------------------
void audioTask(void* pvParameters) {
    (void)pvParameters;

    const bool audioEnabledAtBoot = configCacheReadActiveAudioEnabled();

    AudioStepState step{};
    AudioNamedTracks named{};
    AudioPlaybackConfig playback{};
    AudioCommand cmd{};
    bool hwmLogged = false;

    for (;;) {
        if (!hwmLogged) {
            PA_LOG_DEBUG("AudioTask", "stack HWM: %u bytes free",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
            hwmLogged = true;
        }

        // ----------------------------------------------------------------
        // Gather this iteration's inputs. Config is read fresh so a Setup
        // page toggle (tracks, moods, volume) takes effect without a reboot;
        // S2 Sound toggle is staged at reboot (ADR 0027). Every step phase
        // sees one generation of inputs.
        // ----------------------------------------------------------------
        ConfigSnapshot cfg = {};
        configCacheRead(&cfg);
        audioConfigMapBuild(cfg, &playback);
        audioConfigMapNamedTracks(playback, &named);
        bool sleepMode;
        taskENTER_CRITICAL(&robotStateMux);
        sleepMode = robotState.sleepMode;
        taskEXIT_CRITICAL(&robotStateMux);
        const uint8_t caps = driver()->capabilities();
        const bool catalogCapable = (caps & AudioDriver::AUDIO_CAP_CATALOG) != 0;

        AudioStepTickInputs tickIn{};
        tickIn.audioEnabled = audioEnabledAtBoot;
        tickIn.sleepMode = sleepMode;
        tickIn.configVolume = cfg.audio.audioVolume;
        const AudioStepTickActions tick = audioStepTick(step, tickIn);

        if (tick.stopDriver) {
            driver()->stop();
            if (tick.stopReason == AUDIO_STEP_STOP_DISABLED) {
                PA_LOG_INFO(TAG, "audio disabled - stopping active playback");
            }
        }
        if (tick.stopReason == AUDIO_STEP_STOP_SLEEP_ENTRY) {
            PA_LOG_INFO(TAG, "sleep mode active - audio playback suppressed");
        }
        if (tick.clearAudioActive) {
            taskENTER_CRITICAL(&robotStateMux);
            robotState.audioActive = false;
            taskEXIT_CRITICAL(&robotStateMux);
            if (tick.drainQueue) {
                PA_LOG_INFO(TAG, "audio disabled - random mode cleared");
            }
        }
        if (tick.drainQueue) {
            xQueueReceive(audioCmdQueue, &cmd, pdMS_TO_TICKS(500));
            continue;
        }

        if (tick.initDriver) {
            // Driver begin() blocks for seconds, and a soft-UART TX additionally holds
            // a critical section per byte; AudioTask must run on Core 0.
            configASSERT(xPortGetCoreID() == 0);
            const bool initOk = driver()->begin(step.currentVol);
            const AudioStepInitResultActions ir =
                audioStepInitResult(step, initOk, catalogCapable);
            if (ir.giveUp) {
                PA_LOG_WARN(TAG,
                            "audio driver begin() failed %u times - giving up; driver inoperative",
                            (unsigned)AUDIO_STEP_INIT_MAX_RETRIES);
                setAudioRxStatus(AUDIO_RX_NO_RESPONSE);
            }
            if (ir.skipRestOfTick) {
                if (!ir.giveUp) {
                    PA_LOG_DEBUG(TAG, "audio driver begin incomplete (%u/%u) - will retry",
                                 (unsigned)step.beginRetryCount,
                                 (unsigned)AUDIO_STEP_INIT_MAX_RETRIES);
                }
                vTaskDelay(pdMS_TO_TICKS(AUDIO_STEP_INIT_RETRY_DELAY_MS));
                continue;
            }
            if (ir.refreshBindings) {
                bool cacheLoaded = refreshChirpBindingCacheFromNvs();
                PA_LOG_INFO(TAG, "CHIRP binding cache %s", cacheLoaded ? "loaded" : "load failed");
            }
            const ComponentPartEntry* member = audioActiveSoundMember().part;
            PA_LOG_INFO(TAG, "audio driver init - member=%s driver=%s vol=%u",
                        member != nullptr ? member->id : "?", driver()->driverName(),
                        (unsigned)step.currentVol);
            if (ir.seedModuleState) {
                // Seed RobotState from getCachedState()  --  begin() runs pre-init
                // queries so m_device and m_totalTracks may already be populated
                // (non-0xFF/0) if the module responded.
                AudioModuleState ms{};
                driver()->getCachedState(ms);
                writeModuleState(ms, driver()->classifyRxStatus(ms.linkOk));
                PA_LOG_INFO(TAG, "module init cached: link=%s device=0x%02X tracks=%u",
                            ms.linkOk ? "OK" : "NO_DEVICE", (unsigned)ms.device,
                            (unsigned)ms.totalTracks);
                if (catalogCapable) {
                    // begin() already read the manifest, so the boot half of
                    // "compare at boot and refresh" happens here.
                    publishCatalogObservation();
                }
            }
        }

        // ----------------------------------------------------------------
        // Process one command from the queue (500 ms timeout so the idle
        // phase below can run even when the queue is quiet).
        // ----------------------------------------------------------------
        if (xQueueReceive(audioCmdQueue, &cmd, pdMS_TO_TICKS(500)) == pdTRUE) {
            AudioStepCommandInputs cmdIn{};
            cmdIn.nowMs = millis();
            cmdIn.sleepMode = sleepMode;
            cmdIn.catalogCapable = catalogCapable;
            cmdIn.mixCapable = (caps & AudioDriver::AUDIO_CAP_MIXES) != 0;
            cmdIn.backgroundTrackHeld = driver()->backgroundTrackHeld();
            cmdIn.vocalHeld = driver()->vocalHeld();
            cmdIn.playback = &playback;
            cmdIn.named = &named;
            cmdIn.bindings = &s_audioBindings;
            cmdIn.randomValue = esp_random();
            audioCatalogBankPage(driver()->getCatalogBanks(), driver()->getCatalogBankCount(),
                                 AUDIO_DOLLAR_BANK, &cmdIn.dollarBankPage);
            if (cmd.type == AUDIO_CMD_STEP_SOUND) {
                cmdIn.currentPageCount = audioCatalogPageCount(
                    driver()->getCatalogBanks(), driver()->getCatalogBankCount(),
                    step.currentBank, step.currentPage);
            }
            const AudioStepCommandActions ca = audioStepCommand(step, cmdIn, cmd);

            if (ca.ignored == AUDIO_STEP_IGNORE_SLEEP) {
                PA_LOG_INFO(TAG, "[%s] %s ignored - sleep mode active",
                            commandSourceToString(cmd.source), playCommandName(cmd.type));
            } else if (ca.ignored == AUDIO_STEP_IGNORE_UNSUPPORTED_BACKEND) {
                PA_LOG_DEBUG(TAG, "[%s] %s ignored (unsupported backend)",
                             commandSourceToString(cmd.source), playCommandName(cmd.type));
            } else if (ca.ignored == AUDIO_STEP_IGNORE_BANK_NOT_FITTED) {
                // A vocal's $8nn or a Background Track's: the same refusal.
                const char* said = (cmd.type == AUDIO_CMD_BACKGROUND_TRACK_START)
                                       ? cmd.backgroundTrack.dollar
                                       : cmd.dollar;
                PA_LOG_WARN(TAG, "[%s] %s is bank %u, sound %s (ShadowMD numbering) - the fitted "
                                 "sound module has no bank %u, not played",
                            commandSourceToString(cmd.source), said, (unsigned)AUDIO_DOLLAR_BANK,
                            said + 2, (unsigned)AUDIO_DOLLAR_BANK);
            } else if (ca.ignored == AUDIO_STEP_IGNORE_CANNOT_MIX) {
                PA_LOG_WARN(TAG, "[%s] Background Track %s not played: %s plays one sound at a time",
                            commandSourceToString(cmd.source), cmd.backgroundTrack.dollar,
                            driver()->driverName());
            } else if (ca.ignored == AUDIO_STEP_IGNORE_NOT_A_SOUND) {
                PA_LOG_WARN(TAG, "[%s] Background Track %s not played: it names no sound",
                            commandSourceToString(cmd.source), cmd.backgroundTrack.dollar);
            }
            if (ca.hasIntent) {
                executePlaybackIntent(ca.intent, cmd.source);
                pumpUnsolicitedRx();
            }
            if (ca.refreshCatalog) {
                runCatalogRefresh(cmd.source);
            }
            if (ca.refreshBindings) {
                bool ok = refreshChirpBindingCacheFromNvs();
                PA_LOG_INFO(TAG, "[%s] binding cache refresh %s",
                            commandSourceToString(cmd.source), ok ? "OK" : "FAILED");
            }
            if (ca.queryStatus) {
                // On-demand query triggered by the web UI poll button. The 3-query
                // sequence takes up to ~900 ms; acceptable because it is
                // user-initiated and not in a real-time loop.
                AudioModuleState ms{};
                bool acquired = audioUartClaim();
                if (acquired) {
                    bool ok = driver()->queryModuleState(ms);
                    audioUartRelease();
                    writeModuleState(ms, ok ? AUDIO_RX_AVAILABLE : AUDIO_RX_NO_RESPONSE);
                    PA_LOG_INFO(TAG, "[%s] status poll: link=%s device=0x%02X play=0x%02X",
                                commandSourceToString(cmd.source), ok ? "OK" : "NO_RSP",
                                (unsigned)ms.device, (unsigned)ms.playState);
                } else {
                    setAudioRxStatus(AUDIO_RX_BLOCKED_BY_DOME_UART);
                    PA_LOG_INFO(TAG, "[%s] status poll skipped (UART2 owned by dome)",
                                commandSourceToString(cmd.source));
                }
            }
        }

        // ----------------------------------------------------------------
        // Idle phase: random playback tick + periodic status auto-query.
        // Random interval semantics are unchanged (per-mood, NVS-configurable;
        // mood 0 falls back to the Full-Awake interval, 0 s suppresses).
        // Background polling can corrupt some module RX state machines, so
        // the auto-query still runs only for AUDIO_CAP_QUERY_SAFE_PLAYING.
        // ----------------------------------------------------------------
        uint8_t activeMood;
        bool domeSeqActive;
        // This task's reading of "driving" (include/drive_motion.h). Static:
        // the settle after a stop is measured across ticks.
        static DriveMotion driveMotion = {};
        DriveMotionReading drive;
        taskENTER_CRITICAL(&robotStateMux);
        activeMood = robotState.activeMood;
        domeSeqActive = robotState.domeSeqActive;
        drive.driveSpeed = robotState.driveOutputSpeed;
        drive.driveSteer = robotState.driveOutputSteer;
        drive.feedbackValid = robotState.driveFeedbackValid;
        drive.wheelSpeedL = robotState.driveFeedbackSpeedL;
        drive.wheelSpeedR = robotState.driveFeedbackSpeedR;
        drive.commandHeld = robotState.driveCommandHeld;
        taskEXIT_CRITICAL(&robotStateMux);

        AudioStepIdleInputs idleIn{};
        idleIn.nowMs = millis();
        idleIn.sleepMode = sleepMode;
        idleIn.catalogCapable = catalogCapable;
        idleIn.querySafePlayingCapable = (caps & AudioDriver::AUDIO_CAP_QUERY_SAFE_PLAYING) != 0;
        idleIn.webOtaActive = webOtaActive();
        idleIn.activeMood = activeMood;
        idleIn.domeSeqActive = domeSeqActive;
        idleIn.driving = driveMotionIsDriving(&driveMotion, drive, idleIn.nowMs);
        idleIn.randomValue = esp_random();
        idleIn.playback = &playback;
        idleIn.bindings = &s_audioBindings;
        const AudioStepIdleActions idle = audioStepIdle(step, idleIn);

        if (idle.hasIntent) {
            executePlaybackIntent(idle.intent, SRC_INTERNAL);
        }
        pumpUnsolicitedRx();
#if !PA_CAP_DEDICATED_AUDIO_UART
        serviceSoftUartRxStorm(millis());
#endif
        if (idle.autoQuery) {
            AudioModuleState ms{};
            bool acquired = audioUartClaim();
            if (acquired) {
                bool ok = driver()->queryModuleState(ms);
                audioUartRelease();
                writeModuleState(ms, ok ? AUDIO_RX_AVAILABLE : AUDIO_RX_NO_RESPONSE);
                PA_LOG_DEBUG(TAG, "auto-query: link=%s play=0x%02X", ok ? "OK" : "no-rsp",
                             (unsigned)ms.playState);
            } else {
                setAudioRxStatus(AUDIO_RX_BLOCKED_BY_DOME_UART);
                PA_LOG_DEBUG(TAG, "auto-query skipped (UART2 owned by dome)");
            }
        }
    }
}

