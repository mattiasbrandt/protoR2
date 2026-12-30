// =============================================================================
// src/config_settings.cpp
//
// Each Setting, declared once (ADR 0068, amended 2026-09-26). See
// include/config_settings.h for who reads these and why they are the one home.
// =============================================================================

#include "config_settings.h"
#include "config_settings_test_hooks.h"  // audioSettingCount/At(), defined below for tests only

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "api_helpers.h"          // parseDriveValue(), parseUint32Value(), parseBoolValue()
#include "audio_dollar_parser.h"  // AUDIO_TRACK_*, AUDIO_RAND_* - the audio defaults
#include "board_outputs.h"
#include "component_registry.h"
#include "config.h"               // SPEED_*, SBUS_TIMEOUT_MS, WEB_DRIVE_TIMEOUT_MS, PA_LOG_LEVEL*
#include "dome_bearing.h"         // DomeTurnDirection - the dome's calibration words
#include "dome_math.h"            // kDomePulseSetting*Us, DOME_REVERSE_PAUSE_MAX_MS - Dome Rotation bounds
#include "dome_rotation_member.h" // DomeRotationProtocol - the Dome Rotation wiring words
#include "drive_foot_member.h"    // FootDriveProtocol - the Foot Drive's protocol words
#include "vesc_uart_link.h"       // kVescEsc2CanIdFind, kVescPolePairs*, kVescMaxDutyPct* - the VESC UART Settings' bounds
#include "mood_sound_mapping.h"   // MOOD_CATEGORY_MASK_MAX - a mood mask's bits
#include "pca9685.h"              // PCA9685_ADDRESS_* - where one expander board may answer
#include "protocol_check.h"       // PC_SM_MOVE_MIN/MAX - what bounds the Cadence Floor
#include "sabertooth_baud.h"      // the Sabertooth baud words
#include "sequence_bulk_centre.h" // SEQ_CADENCE_FLOOR_* - the Cadence Floor's default and bounds
#include "servo_component_helpers.h"

namespace {

// -----------------------------------------------------------------------------
// The word lists. Each names its words through the vocabulary's own function,
// so a Setting takes and reports exactly the words the rest of the firmware
// uses for the same thing.
// -----------------------------------------------------------------------------
const char* logLevelName(uint8_t level) {
    switch (level) {
        case PA_LOG_LEVEL_ERROR:
            return "error";
        case PA_LOG_LEVEL_WARN:
            return "warning";
        case PA_LOG_LEVEL_INFO:
            return "info";
        case PA_LOG_LEVEL_DEBUG:
            return "debug";
        default:
            return nullptr;
    }
}

const char* componentName(uint8_t value) {
    return servoCompTypeToString((ServoComponentType)value);
}
const char* easingName(uint8_t value) { return servoEasingToString((ServoEasing)value); }
const char* bootName(uint8_t value) { return servoBootBehaviourToString((ServoBootBehaviour)value); }

constexpr SettingWords kRcInputModeWords = {RC_INPUT_STANDARD_PWM, 5, rcInputModeName};
constexpr SettingWords kLogLevelWords = {PA_LOG_LEVEL_ERROR, 4, logLevelName};
constexpr SettingWords kComponentWords = {SERVO_COMP_NONE, 4, componentName};
constexpr SettingWords kEasingWords = {SERVO_EASE_NONE, SERVO_EASE_COUNT, easingName};
constexpr SettingWords kBootWords = {SERVO_BOOT_LIMP, SERVO_BOOT_COUNT, bootName};
constexpr SettingWords kDomeTurnDirectionWords = {DOME_TURN_DIR_UNSET, DOME_TURN_DIR_COUNT,
                                               domeTurnDirectionName};
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
constexpr SettingWords kFootDriveProtocolWords = {(uint8_t)FootDriveProtocol::RcPwm,
                                                  kFootDriveProtocolCount, footDriveProtocolName};
#endif
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
constexpr SettingWords kSabertoothBaudWords = {0, kSabertoothBaudCount, sabertoothBaudName};
constexpr SettingWords kDomeRotationProtocolWords = {(uint8_t)DomeRotationProtocol::DePacketSerial,
                                                     kDomeRotationProtocolCount,
                                                     domeRotationProtocolName};
#endif

// -----------------------------------------------------------------------------
// Settings of the droid
//
// One line each. The helpers below only spell the fields a rule does not use as
// zero; what a Setting IS is the line.
// -----------------------------------------------------------------------------
#define PA_SETTING_FIELD(Section, Type, member)                                    \
    SettingSection::Section, (uint16_t)offsetof(Type, member),                     \
        settingStorageOf<decltype(Type::member)>(), (uint8_t)sizeof(Type::member)

#define PA_RANGE(form, path, key, timing, Section, Type, member, lo, hi, def) \
    {form, path, key, ApplyTiming::timing, PA_SETTING_FIELD(Section, Type, member), SettingRule::Range, lo, hi, def, nullptr, 0, nullptr}
#define PA_BOOL(form, path, key, timing, Section, Type, member, def) \
    {form, path, key, ApplyTiming::timing, PA_SETTING_FIELD(Section, Type, member), SettingRule::Bool, 0, 1, def, nullptr, 0, nullptr}
#define PA_WORDS(form, path, key, timing, Section, Type, member, words, def) \
    {form, path, key, ApplyTiming::timing, PA_SETTING_FIELD(Section, Type, member), SettingRule::Words, 0, 0, def, &words, 0, nullptr}
#define PA_MEMBER(form, path, key, timing, Section, Type, member, family, says) \
    {form, path, key, ApplyTiming::timing, PA_SETTING_FIELD(Section, Type, member), SettingRule::Member, 0, 0, 0, nullptr, family, says}

const ConfigSetting kConfigSettings[] = {
    // Foot Drive. The three presets must differ and speedLimitMax picks the
    // active one: both are rules across Settings, in configApply(). DriveTask
    // reads the limit and the timeout from the cache every frame
    // (src/tasks/drive.cpp), so each is Immediate.
    PA_RANGE("speedLimitMax", "drive.speedLimitMax", "spd_max", Immediate, Drive, DriveConfig, speedLimitMax,
             0, SPEED_LIMIT_MAX, SPEED_LIMIT_MAX),
    PA_RANGE("speedPresetSlow", "drive.speedPresetSlow", "spd_pre_s", Immediate, Drive, DriveConfig,
             speedPresetSlow, 0, SPEED_LIMIT_MAX, SPEED_PRESET_SLOW),
    PA_RANGE("speedPresetNormal", "drive.speedPresetNormal", "spd_pre_n", Immediate, Drive, DriveConfig,
             speedPresetNormal, 0, SPEED_LIMIT_MAX, SPEED_PRESET_NORMAL),
    PA_RANGE("speedPresetTurbo", "drive.speedPresetTurbo", "spd_pre_t", Immediate, Drive, DriveConfig,
             speedPresetTurbo, 0, SPEED_LIMIT_MAX, SPEED_PRESET_TURBO),
    PA_RANGE("webDriveTimeoutMs", "drive.webDriveTimeoutMs", "web_tmo", Immediate, Drive, DriveConfig,
             webDriveTimeoutMs, 100, 5000, WEB_DRIVE_TIMEOUT_MS),
    // Smooth Drive (include/drive_shaper.h): how long the Drive Shaper takes
    // from stop to the limit, from the limit to stop, and from straight ahead
    // to full steering. 0 is off, so a droid updated to them drives as it did
    // before. Every Foot Drive takes them: the shaper sits above the backend.
    // Time to stop has the shortest range on purpose: it is how long the droid
    // rolls on after the stick is let go.
    PA_RANGE("timeToSpeedMs", "drive.timeToSpeedMs", "time_to_speed", Immediate, Drive, DriveConfig,
             timeToSpeedMs, 0, 5000, 0),
    PA_RANGE("timeToStopMs", "drive.timeToStopMs", "time_to_stop", Immediate, Drive, DriveConfig,
             timeToStopMs, 0, 2000, 0),
    PA_RANGE("timeToFullTurnMs", "drive.timeToFullTurnMs", "time_to_turn", Immediate, Drive, DriveConfig,
             timeToFullTurnMs, 0, 3000, 0),
    // And how far it lets the droid steer, as a percentage of the live speed
    // limit, and how soft it makes the stick around its centre. 100 and 0 are
    // off, so a droid updated to them steers as it did before; a restore from
    // a backup without them keeps the droid's values. The steering limit
    // stops at 10 so a droid cannot be set to not steer at all.
    PA_RANGE("steeringLimitPct", "drive.steeringLimitPct", "steer_limit", Immediate, Drive, DriveConfig,
             steeringLimitPct, 10, 100, 100),
    PA_RANGE("responseCurvePct", "drive.responseCurvePct", "resp_curve", Immediate, Drive, DriveConfig,
             responseCurvePct, 0, 100, 0),
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC || PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The Foot Mixer's Settings (include/foot_mixer.h): which way each foot
    // turns and which side is which, for a Foot Drive that cannot mix speed and
    // steer itself. The Flipsky Mini V6 MK5 and Sabertooth backends read them
    // from the cache every tick (configCacheReadFootMix(), #543, #571); a
    // hoverboard ignores them. Declared only where one of those backends is
    // built: on an image whose only Foot Drive is the hoverboard they would
    // change nothing, and a POST naming one is refused as a Setting this droid
    // does not take. The DriveConfig fields stay on every image, so the stored
    // layout does not move with the gate.
    PA_BOOL("footReverseLeft", "drive.footReverseLeft", "ft_rev_l", Immediate, Drive, DriveConfig,
            footReverseLeft, false),
    PA_BOOL("footReverseRight", "drive.footReverseRight", "ft_rev_r", Immediate, Drive, DriveConfig,
            footReverseRight, false),
    PA_BOOL("footSwap", "drive.footSwap", "ft_swap", Immediate, Drive, DriveConfig, footSwap, false),
#endif
    PA_BOOL("stationary", "drive.stationary", "op_mode", Immediate, System, SystemConfig, stationary, false),

    // The radio. The receiver and the channels it reads are projected once at
    // start into the settings the droid is driven on
    // (rcInputActiveConfigFromSystem()), so a change waits for a restart the
    // builder makes. The radio itself drives nothing on the controller.
    PA_WORDS("rcInputMode", "rc.inputMode", "rc_mode", RestartRequired, System, SystemConfig, rc_input_mode,
             kRcInputModeWords, RC_INPUT_DUAL_SBUS),
    // At most a second (operator, 2026-10-09 on #389): longer lets a droid
    // run on a dead radio. A stored value above it loads as 1000.
    PA_RANGE("sbusTimeoutMs", "rc.sbusTimeoutMs", "sbus_tmo", Immediate, Drive, DriveConfig, sbusTimeoutMs,
             50, 1000, SBUS_TIMEOUT_MS),
    PA_MEMBER("rcMember", "rc.member", "rc_member", Immediate, System, SystemConfig, rc_member,
              COMPONENT_CATEGORY_RADIO_CONTROLLER, "is not a radio this firmware lists"),
    PA_BOOL("sbusRecvCh2", "rc.sbus.recvCh2", "sbus_recv_ch2", RestartRequired, System, SystemConfig,
            single_sbus_use_ch2, false),

    // The Component Toggles that are not an Output, and the Sound member: each
    // read once at start (ADR 0027, ADR 0042). The RC channel ticks are part of
    // the radio's start-up projection above, so they are a restart.
    PA_BOOL("enableDomeRotation", "components.domeRotation.enabled", "en_dome_rot", AtReboot, System,
            SystemConfig, enable_dome_esc, false),
    PA_BOOL("enableRcCh1", "components.rcCh1.enabled", "en_rc_ch1", RestartRequired, System, SystemConfig,
            enable_rc_ch1, false),
    PA_BOOL("enableRcCh2", "components.rcCh2.enabled", "en_rc_ch2", RestartRequired, System, SystemConfig,
            enable_rc_ch2, false),
    PA_BOOL("enableRcCh3", "components.rcCh3.enabled", "en_rc_ch3", RestartRequired, System, SystemConfig,
            enable_rc_ch3, false),
    PA_BOOL("enableRcCh4", "components.rcCh4.enabled", "en_rc_ch4", RestartRequired, System, SystemConfig,
            enable_rc_ch4, false),
    PA_BOOL("enableRcCh5", "components.rcCh5.enabled", "en_rc_ch5", RestartRequired, System, SystemConfig,
            enable_rc_ch5, false),
    PA_BOOL("enableRcCh6", "components.rcCh6.enabled", "en_rc_ch6", RestartRequired, System, SystemConfig,
            enable_rc_ch6, false),
    PA_BOOL("enableDrive", "components.drive.enabled", "en_drive", AtReboot, System, SystemConfig,
            enable_drive, false),
    PA_BOOL("enableAudio", "components.audio.enabled", "en_audio", AtReboot, System, SystemConfig,
            enable_audio, false),
    PA_MEMBER("soundMember", "components.audio.member", "snd_member", AtReboot, System, SystemConfig,
              sound_member, COMPONENT_CATEGORY_SOUND,
              "is not a sound module this firmware can drive"),
    PA_BOOL("enableProtoR2link", "components.protoR2link.enabled", "en_r2link", AtReboot, System,
            SystemConfig, enable_protor2link, false),
    // The body servo controller (#444): the board's GPIO alone, or a PCA9685
    // beside it. Bound once at start, as the sound module is (ADR 0042), and
    // the expander's address with it. The address's range is every address a
    // board may be strapped to (include/pca9685.h); 0x70-0x73 inside it are
    // refused by configApply() - All Call, and the sub-addresses kept clear -
    // a rule this declaration cannot state.
    PA_MEMBER("bodyServoMember", "components.bodyServo.member", "srv_member", AtReboot, System,
              SystemConfig, body_servo_member, COMPONENT_CATEGORY_BODY_SERVO_CONTROLLER,
              "is not a body servo controller this firmware can drive"),
    PA_RANGE("pcaAddress", "components.bodyServo.pcaAddress", "pca_addr", AtReboot, System,
             SystemConfig, pca_address, PCA9685_ADDRESS_FIRST, PCA9685_ADDRESS_LAST,
             PCA9685_ADDRESS_DEFAULT),
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC || PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The Foot Drive (#543, #571): the hoverboard, a Flipsky Mini V6 MK5 or a
    // Sabertooth, whichever of them the image carries. Bound once at start, as
    // the sound module is (ADR 0042), so DriveTask runs one backend for the
    // whole boot. Declared only where a Foot Drive beside the hoverboard is
    // built: elsewhere the hoverboard is the only Foot Drive, so there is
    // nothing to choose and no Setting (GLOSSARY.md "Component Member"), and a
    // POST naming it is refused as a Setting this droid does not take.
    PA_MEMBER("footDriveMember", "components.footDrive.member", "ftd_member", AtReboot, System,
              SystemConfig, foot_drive_member, COMPONENT_CATEGORY_FOOT_DRIVE,
              "is not a foot drive this firmware can drive"),
#endif
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    // Which wire the Flipsky Mini V6 MK5 is driven over (#544): an R/C pulse
    // per foot, or VESC UART to ESC 1 with ESC 2 behind it on CAN. A protocol,
    // not a second member (include/drive_foot_member.h), bound with the member
    // at start; the hoverboard ignores it. And ESC 2's CAN id over VESC UART,
    // read when DriveTask starts: 255 finds it with COMM_PING_CAN, any other
    // value is the builder's override (include/vesc_uart_link.h).
    PA_WORDS("footDriveProtocol", "components.footDrive.protocol", "ftd_proto", AtReboot, System,
             SystemConfig, foot_drive_protocol, kFootDriveProtocolWords,
             (uint8_t)FootDriveProtocol::RcPwm),
    PA_RANGE("footDriveEsc2CanId", "components.footDrive.esc2CanId", "ftd_esc2_id", AtReboot, System,
             SystemConfig, vesc_esc2_can_id, 0, kVescEsc2CanIdFind, kVescEsc2CanIdFind),
    // The motors' pole pairs over VESC UART (#547), which turn the ESCs'
    // electrical RPM into wheel RPM. 15 is the usual hoverboard hub motor
    // count (expected, unverified), the motor a droid moving from a hoverboard
    // Foot Drive may keep; any other motor's count is the builder's to enter,
    // as in VESC Tool.
    // Immediate: the backend reads it with each telemetry reading.
    PA_RANGE("footDrivePolePairs", "components.footDrive.polePairs", "ftd_poles", Immediate, System,
             SystemConfig, vesc_pole_pairs, kVescPolePairsMin, kVescPolePairsMax, kVescPolePairsDefault),
    // The Maximum duty over VESC UART (#629), the same number as the ESC's
    // own in VESC Tool, which each foot's duty is scaled by. 100, the
    // default, sends the duty as it was before the Setting existed.
    // Immediate: the backend reads it every tick.
    PA_RANGE("footDriveMaxDutyPct", "components.footDrive.maxDutyPct", "ftd_max_duty", Immediate, System,
             SystemConfig, vesc_max_duty_pct, kVescMaxDutyPctMin, kVescMaxDutyPctMax,
             kVescMaxDutyPctDefault),
#endif
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The rate the Sabertooth's UART opens at (#578), for a builder whose
    // Sabertooth was set to another one: 9600 (the default), 19200, 38400 or
    // 115200 (2x32 only), stored as an index (include/sabertooth_baud.h). It
    // only matches the droid to the controller: the droid never sends command
    // 15 and never writes the controller's own baud (#562). Not 2400 (operator,
    // 2026-12-07): it cannot carry a 50 Hz tick, so a Sabertooth at 2400 is set
    // to 9600 in DEScribe or with its DIP switches or tool, and a 2400 here is
    // refused like any value off the list. Read when DriveTask opens the UART,
    // and by the boot's SyRen 10 pair rule (#612); the other Foot Drives
    // ignore it. Declared only where the Sabertooth is
    // built, and a POST naming it elsewhere is refused as a Setting this droid
    // does not take.
    PA_WORDS("footDriveBaud", "components.footDrive.baud", "ftd_baud", AtReboot, System,
             SystemConfig, sabertooth_baud, kSabertoothBaudWords, kSabertoothBaudDefault),
#endif
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The Dome Rotation product (#579, #572): the ISDT ESC70 or the SyRen 10
    // on packet serial, on an image that carries both. Bound once at start, as
    // the Foot Drive's is (include/dome_rotation_member.h), so the Dome
    // Rotation task runs one product for the whole boot. Declared only where
    // the SyRen 10 is built, which is where the Sabertooth is: elsewhere the
    // ISDT ESC70 is the only Dome Rotation product, so there is nothing to
    // choose and no Setting (GLOSSARY.md "Component Member"), and a POST
    // naming it is refused as a Setting this droid does not take. The SyRen
    // sharing the Sabertooth's wire beside another Foot Drive is a rule across
    // Settings, in configApply().
    PA_MEMBER("domeRotationMember", "components.domeRotation.member", "drot_member", AtReboot,
              System, SystemConfig, dome_rotation_member, COMPONENT_CATEGORY_DOME_ROTATION,
              "is not a dome rotation product this firmware can drive"),
    // How the SyRen 10 is wired (#607): sharing the Sabertooth's wire (the
    // default, which every droid that stored the SyRen before this Setting was
    // on) or on the dome pin. A way of wiring, not a second member
    // (include/dome_rotation_member.h), bound with the member at start; the
    // ISDT ESC70 ignores it.
    PA_WORDS("domeRotationProtocol", "components.domeRotation.protocol", "drot_proto", AtReboot,
             System, SystemConfig, dome_rotation_protocol, kDomeRotationProtocolWords,
             (uint8_t)DomeRotationProtocol::DePacketSerial),
#endif

    // Each board Output's wired tick. GET reads it on the Output's row and POST
    // takes it back there (`wired`), so it has no path here; the form name is
    // what the Console writes it by (BOARD_OUTPUTS' `enabledField`). Latched
    // once at start (servoTaskInit(), ADR 0027).
    PA_BOOL("enableArm1", nullptr, "en_arm1", AtReboot, System, SystemConfig, enable_arm1, false),
    PA_BOOL("enableArm2", nullptr, "en_arm2", AtReboot, System, SystemConfig, enable_arm2, false),
    PA_BOOL("enableAux1", nullptr, "en_aux1", AtReboot, System, SystemConfig, enable_aux1, false),
    PA_BOOL("enableAux2", nullptr, "en_aux2", AtReboot, System, SystemConfig, enable_aux2, false),
    PA_BOOL("enableAux3", nullptr, "en_aux3", AtReboot, System, SystemConfig, enable_aux3, false),

    // Dome Rotation. The first three are the Dome ESC's pulses, which must stay
    // in order: a rule across them, in configApply() and on load. The Dome
    // Rotation task reads them from the cache on every command and every loop.
    PA_RANGE("domeRotationNeutralUs", "domeRotation.neutralUs", "drot_neu", Immediate,
             Dome, DomeConfig, dome_neutral_us, kDomePulseSettingMinUs,
             kDomePulseSettingMaxUs, 1500),
    PA_RANGE("domeRotationMinPulseUs", "domeRotation.minPulseUs", "drot_minp", Immediate,
             Dome, DomeConfig, dome_min_pulse_us, kDomePulseSettingMinUs,
             kDomePulseSettingMaxUs, 1000),
    PA_RANGE("domeRotationMaxPulseUs", "domeRotation.maxPulseUs", "drot_maxp", Immediate,
             Dome, DomeConfig, dome_max_pulse_us, kDomePulseSettingMinUs,
             kDomePulseSettingMaxUs, 2000),
    PA_RANGE("domeRotationSpeedLimitPct", "domeRotation.speedLimitPct", "drot_pct", Immediate,
             Dome, DomeConfig, dome_speed_limit_pct, 0, 100, 100),
    // Smallest turn and Pause before reversing (#504), both 0 = off. Smallest
    // turn's bound is the widest half-range a pulse set can have; the mapping
    // clamps it to the half-range a turn actually has (domeSpeedToPulseUs()).
    PA_RANGE("domeRotationSmallestTurnUs", "domeRotation.smallestTurnUs", "drot_small_us",
             Immediate, Dome, DomeConfig, dome_smallest_turn_us, 0,
             kDomePulseSettingMaxUs - kDomePulseSettingMinUs, 0),
    PA_RANGE("domeRotationReversePauseMs", "domeRotation.reversePauseMs", "drot_rev_ms",
             Immediate, Dome, DomeConfig, dome_reverse_pause_ms, 0, DOME_REVERSE_PAUSE_MAX_MS, 0),
    PA_BOOL("domeRotationRndEnable", "domeRotation.rndEnable", "drot_rnd_en", Immediate,
            Dome, DomeConfig, dome_rnd_enable, false),
    PA_RANGE("domeRotationRndSpeedPct", "domeRotation.rndSpeedPct", "drot_rnd_spd", Immediate,
             Dome, DomeConfig, dome_rnd_speed_pct, 5, 100, 30),
    PA_RANGE("domeRotationRndPauseMin", "domeRotation.rndPauseMin", "drot_rnd_pmin", Immediate,
             Dome, DomeConfig, dome_rnd_pause_min, 1, 120, 6),
    PA_RANGE("domeRotationRndPauseMax", "domeRotation.rndPauseMax", "drot_rnd_pmax", Immediate,
             Dome, DomeConfig, dome_rnd_pause_max, 1, 120, 12),
    PA_RANGE("domeRotationRndMoveMs", "domeRotation.rndMoveMs", "drot_rnd_ms", Immediate,
             Dome, DomeConfig, dome_rnd_move_ms, 500, 10000, 2500),
    // The Dome Bearing's calibration (include/dome_bearing.h, #445). 0 - and
    // `unset` for the direction - is "never recorded", which is why each range
    // starts there: the bearing cannot be believed until all three are set.
    // The Dome Rotation task reads them from the cache on every tick, so each is
    // Immediate.
    PA_RANGE("domeRotationFullTurnMs", "domeRotation.fullTurnMs", "drot_turn_ms", Immediate,
             Dome, DomeConfig, dome_full_turn_ms, 0, DOME_FULL_TURN_MS_MAX, 0),
    PA_RANGE("domeRotationFullTurnPct", "domeRotation.fullTurnPct", "drot_turn_pct", Immediate,
             Dome, DomeConfig, dome_full_turn_pct, 0, 100, 0),
    PA_WORDS("domeRotationPositiveTurn", "domeRotation.positiveTurn", "drot_turn_dir", Immediate,
             Dome, DomeConfig, dome_positive_turn, kDomeTurnDirectionWords, DOME_TURN_DIR_UNSET),
    {"protoR2linkWifiPeerIp", "protoR2link.wifiPeerIp", "dome_wip", ApplyTiming::Immediate,
     PA_SETTING_FIELD(Dome, DomeConfig, dome_wifi_peer_ip), SettingRule::Ipv4, 0, 0, 0, nullptr, 0,
     "must be empty or a valid IPv4 address"},

    // The Cadence Floor (GLOSSARY.md, #453): the pace the Sequence Coordinator
    // holds between body Outputs it starts itself. It reads it from the cache
    // each time it paces something, so a saved value is Immediate. The default
    // is the dome's figure and the body's own is unmeasured; the bounds are the
    // model's (include/sequence_bulk_centre.h), and the low one is why the
    // floor can never be zero.
    PA_RANGE("cadenceFloorMs", "servo.cadenceFloorMs", "cad_floor_ms", Immediate, System, SystemConfig,
             cadence_floor_ms, SEQ_CADENCE_FLOOR_MIN_MS, SEQ_CADENCE_FLOOR_MAX_MS, SEQ_CADENCE_FLOOR_MS),

    // The Stand Down Sequence (GLOSSARY.md, #451): one name, droid-wide. Empty
    // until a builder chooses one, and the Dashboard's Stand Down runs
    // DM:RESET until then. Only its form is checked: a Sequence deleted since
    // it was chosen stays chosen, and the page says it will do nothing. Nothing
    // on the controller reads it, so it is Immediate.
    {"standDownSequence", "seq.standDown", "seq_standdown", ApplyTiming::Immediate,
     PA_SETTING_FIELD(System, SystemConfig, stand_down_sequence), SettingRule::SequenceName, 0, 0, 0, nullptr, 0,
     "must be empty or a sequence name like DM:RESET"},

    // The log level takes its words as well as its number, at every door, and
    // GET reads the number (#423's round trip).
    {"logLevel", "system.logLevel", "log_level", ApplyTiming::Immediate,
     PA_SETTING_FIELD(System, SystemConfig, logLevel), SettingRule::Range, PA_LOG_LEVEL_ERROR, PA_LOG_LEVEL_DEBUG, PA_LOG_LEVEL, &kLogLevelWords, 0,
     nullptr},
};

// The floor's bounds are the shortest and the longest servo move a sequence may
// ask for; held equal here so neither moves without the other.
static_assert(SEQ_CADENCE_FLOOR_MIN_MS == PC_SM_MOVE_MIN && SEQ_CADENCE_FLOOR_MAX_MS == PC_SM_MOVE_MAX,
              "the Cadence Floor is bounded by the servo moves Protocol Check accepts");

// The Stand Down Sequence's field holds the longest name Protocol Check
// accepts, "DM:" and PC_NAME_BODY_MAX characters, and its terminator.
static_assert(STAND_DOWN_SEQUENCE_SIZE == 3 + PC_NAME_BODY_MAX + 1,
              "the Stand Down Sequence holds exactly one sequence name");

#undef PA_RANGE
#undef PA_BOOL
#undef PA_WORDS
#undef PA_MEMBER

// -----------------------------------------------------------------------------
// The audio Settings (#431 addendum)
//
// A track a sound action plays is 1..999; one marked optional here takes 0 for
// "no sound for this". A random-chatter interval is seconds, 0 for never. A
// category's track range bound is 0..999, and the pair rule (0/0 or lo <= hi,
// both set) spans two Settings, so it stays in the category-range core. A CHIRP
// catalog binding (bank, page and index) is the track binding's catalog form,
// stored by the tracks write path on its own keys and checked there.
// -----------------------------------------------------------------------------
#define PA_AUDIO_AT(name, key, timing, member, lo, hi, def, door, repair) \
    {name, nullptr, key, ApplyTiming::timing, PA_SETTING_FIELD(Audio, AudioConfig, member), SettingRule::Range, lo, hi, def, \
     nullptr, 0, nullptr, SettingDoor::door, repair}
// A track field is read back as stored: it may hold a banked CHIRP index.
#define PA_AUDIO(name, key, timing, member, lo, hi, def, door) \
    PA_AUDIO_AT(name, key, timing, member, lo, hi, def, door, false)
#define PA_TRACK(name, key, timing, member, def) \
    PA_AUDIO(name, key, timing, member, 1, 999, def, AudioTracks)
#define PA_OPTIONAL_TRACK(name, key, timing, member) \
    PA_AUDIO(name, key, timing, member, 0, 999, 0, AudioTracks)
#define PA_INTERVAL(name, timing, member, def) \
    PA_AUDIO(name, name, timing, member, 0, 3600, def, AudioTracks)
#define PA_CATEGORY_BOUND(name, key, timing, member) \
    PA_AUDIO(name, key, timing, member, 0, 999, 0, AudioTracks)
#define PA_MOOD_MASK(name, key, timing, member, def) \
    {name, nullptr, key, ApplyTiming::timing, PA_SETTING_FIELD(Audio, AudioConfig, member), SettingRule::Mask, 0, \
     MOOD_CATEGORY_MASK_MAX, def, nullptr, 0, nullptr, SettingDoor::AudioMoodMap}

// Every audio Setting is Immediate: AudioTask reads the tracks, intervals,
// ranges and masks from the cache every pass (audio_config_map.cpp), and the
// volume is pushed to the running module by its Commit Step.
const ConfigSetting kAudioSettings[] = {
    // The DFPlayer Mini's 0..30, and repaired on load as it always was.
    PA_AUDIO_AT("volume", "aud_vol", Immediate, audioVolume, 0, 30, 20, AudioVolume, true),

    PA_TRACK("scream", "snd_scream", Immediate, snd_scream, AUDIO_TRACK_SCREAM),
    PA_TRACK("faint", "snd_faint", Immediate, snd_faint, AUDIO_TRACK_FAINT),
    PA_TRACK("leia", "snd_leia", Immediate, snd_leia, AUDIO_TRACK_LEIA),
    PA_TRACK("cantina_s", "snd_cantina_s", Immediate, snd_cantina_s, AUDIO_TRACK_CANTINA_S),
    PA_TRACK("sw_theme", "snd_sw", Immediate, snd_sw_theme, AUDIO_TRACK_SW_THEME),
    PA_TRACK("imp_march", "snd_march", Immediate, snd_imp_march, AUDIO_TRACK_IMP_MARCH),
    PA_TRACK("cantina_l", "snd_cantina_l", Immediate, snd_cantina_l, AUDIO_TRACK_CANTINA_L),
    PA_TRACK("startup", "snd_startup", Immediate, snd_startup, AUDIO_TRACK_STARTUP),
    PA_TRACK("happy", "snd_happy", Immediate, snd_happy, AUDIO_TRACK_HAPPY),
    PA_OPTIONAL_TRACK("doodoo", "snd_doodoo", Immediate, snd_doodoo),
    PA_OPTIONAL_TRACK("failure", "snd_failure", Immediate, snd_failure),
    PA_OPTIONAL_TRACK("disco", "snd_disco", Immediate, snd_disco),
    PA_OPTIONAL_TRACK("mahna", "snd_mahna", Immediate, snd_mahna),
    PA_OPTIONAL_TRACK("inlove", "snd_inlove", Immediate, snd_inlove),
    PA_OPTIONAL_TRACK("macho", "snd_macho", Immediate, snd_macho),
    PA_OPTIONAL_TRACK("gangnam", "snd_gangnam", Immediate, snd_gangnam),
    PA_OPTIONAL_TRACK("uptown", "snd_uptown", Immediate, snd_uptown),
    PA_OPTIONAL_TRACK("celebr", "snd_celebr", Immediate, snd_celebr),
    PA_OPTIONAL_TRACK("stayin", "snd_stayin", Immediate, snd_stayin),
    PA_OPTIONAL_TRACK("harlem", "snd_harlem", Immediate, snd_harlem),
    PA_OPTIONAL_TRACK("pbjtime", "snd_pbjtime", Immediate, snd_pbjtime),
    PA_OPTIONAL_TRACK("sys_boot", "snd_sys_boot", Immediate, snd_sys_boot),
    PA_OPTIONAL_TRACK("sys_mode_n", "snd_sys_mode_n", Immediate, snd_sys_mode_n),
    PA_OPTIONAL_TRACK("sys_mode_s", "snd_sys_mode_s", Immediate, snd_sys_mode_s),
    PA_OPTIONAL_TRACK("sys_mode_t", "snd_sys_mode_t", Immediate, snd_sys_mode_t),
    PA_OPTIONAL_TRACK("sys_drv_on", "snd_sys_drv_on", Immediate, snd_sys_drv_on),
    PA_OPTIONAL_TRACK("sys_dome_on", "snd_sys_dome_on", Immediate, snd_sys_dome_on),
    // "snd_sys_netdown": 15 characters, the ESP-IDF Preferences key ceiling (#189).
    PA_OPTIONAL_TRACK("sys_net_down", "snd_sys_netdown", Immediate, snd_sys_net_down),
    PA_TRACK("rand_min", "snd_rand_min", Immediate, snd_rand_min, AUDIO_RAND_TRACK_MIN),
    PA_TRACK("rand_max", "snd_rand_max", Immediate, snd_rand_max, AUDIO_RAND_TRACK_MAX),

    PA_INTERVAL("snd_int_quiet", Immediate, snd_int_quiet, AUDIO_RAND_INT_QUIET),
    PA_INTERVAL("snd_int_mid", Immediate, snd_int_mid, AUDIO_RAND_INT_MID),
    PA_INTERVAL("snd_int_full", Immediate, snd_int_full, AUDIO_RAND_INT_FULL),
    PA_INTERVAL("snd_int_awake", Immediate, snd_int_awake, AUDIO_RAND_INT_AWAKE),

    PA_CATEGORY_BOUND("snd_cat_gen_lo", "snd_cat_gen_lo", Immediate, snd_cat_gen_lo),
    PA_CATEGORY_BOUND("snd_cat_gen_hi", "snd_cat_gen_hi", Immediate, snd_cat_gen_hi),
    PA_CATEGORY_BOUND("snd_cat_chat_lo", "snd_cat_chat_lo", Immediate, snd_cat_chat_lo),
    PA_CATEGORY_BOUND("snd_cat_chat_hi", "snd_cat_chat_hi", Immediate, snd_cat_chat_hi),
    PA_CATEGORY_BOUND("snd_cat_hap_lo", "snd_cat_hap_lo", Immediate, snd_cat_hap_lo),
    PA_CATEGORY_BOUND("snd_cat_hap_hi", "snd_cat_hap_hi", Immediate, snd_cat_hap_hi),
    PA_CATEGORY_BOUND("snd_cat_proc_lo", "snd_cat_proc_lo", Immediate, snd_cat_proc_lo),
    PA_CATEGORY_BOUND("snd_cat_proc_hi", "snd_cat_proc_hi", Immediate, snd_cat_proc_hi),
    PA_CATEGORY_BOUND("snd_cat_sad_lo", "snd_cat_sad_lo", Immediate, snd_cat_sad_lo),
    PA_CATEGORY_BOUND("snd_cat_sad_hi", "snd_cat_sad_hi", Immediate, snd_cat_sad_hi),
    PA_CATEGORY_BOUND("snd_cat_sent_lo", "snd_cat_sent_lo", Immediate, snd_cat_sent_lo),
    PA_CATEGORY_BOUND("snd_cat_sent_hi", "snd_cat_sent_hi", Immediate, snd_cat_sent_hi),
    PA_CATEGORY_BOUND("snd_cat_hum_lo", "snd_cat_hum_lo", Immediate, snd_cat_hum_lo),
    PA_CATEGORY_BOUND("snd_cat_hum_hi", "snd_cat_hum_hi", Immediate, snd_cat_hum_hi),
    PA_CATEGORY_BOUND("snd_cat_scrm_lo", "snd_cat_scrm_lo", Immediate, snd_cat_scrm_lo),
    PA_CATEGORY_BOUND("snd_cat_scrm_hi", "snd_cat_scrm_hi", Immediate, snd_cat_scrm_hi),
    PA_CATEGORY_BOUND("snd_cat_ooh_lo", "snd_cat_ooh_lo", Immediate, snd_cat_ooh_lo),
    PA_CATEGORY_BOUND("snd_cat_ooh_hi", "snd_cat_ooh_hi", Immediate, snd_cat_ooh_hi),
    PA_CATEGORY_BOUND("snd_cat_alrm_lo", "snd_cat_alrm_lo", Immediate, snd_cat_alrm_lo),
    PA_CATEGORY_BOUND("snd_cat_alrm_hi", "snd_cat_alrm_hi", Immediate, snd_cat_alrm_hi),
    PA_CATEGORY_BOUND("snd_cat_snrk_lo", "snd_cat_snrk_lo", Immediate, snd_cat_snarky_lo),
    PA_CATEGORY_BOUND("snd_cat_snrk_hi", "snd_cat_snrk_hi", Immediate, snd_cat_snarky_hi),
    PA_CATEGORY_BOUND("snd_cat_whis_lo", "snd_cat_whis_lo", Immediate, snd_cat_whis_lo),
    PA_CATEGORY_BOUND("snd_cat_whis_hi", "snd_cat_whis_hi", Immediate, snd_cat_whis_hi),

    PA_MOOD_MASK("quiet", "snd_moodcat_q", Immediate, snd_moodcat_quiet, 0x0048),
    PA_MOOD_MASK("mid", "snd_moodcat_m", Immediate, snd_moodcat_mid, 0x004F),
    PA_MOOD_MASK("full", "snd_moodcat_f", Immediate, snd_moodcat_full, 0x090F),
    PA_MOOD_MASK("awakeplus", "snd_moodcat_a", Immediate, snd_moodcat_awakeplus, 0x0F8F),
};

#undef PA_AUDIO_AT
#undef PA_AUDIO
#undef PA_TRACK
#undef PA_OPTIONAL_TRACK
#undef PA_INTERVAL
#undef PA_CATEGORY_BOUND
#undef PA_MOOD_MASK

constexpr size_t kAudioSettingCount = sizeof(kAudioSettings) / sizeof(kAudioSettings[0]);

// The CHIRP catalog binding's parts: checks only, stored by the binding's own
// writer on the action's keys (include/config_settings.h), so no section field
// or NVS key is named here and no loop over the stored Settings reaches them.
const ConfigSetting kCatalogBindingSettings[] = {
    {"bank", nullptr, nullptr, ApplyTiming::Immediate, SettingSection::Audio, 0, SettingStorage::U8, 1, SettingRule::Range, 1,
     6, 1, nullptr, 0, nullptr, SettingDoor::AudioTracks, false},
    {"page", nullptr, nullptr, ApplyTiming::Immediate, SettingSection::Audio, 0, SettingStorage::U8, 1, SettingRule::Letter,
     'A', 'Z', 'A', nullptr, 0, nullptr, SettingDoor::AudioTracks, false},
    {"index", nullptr, nullptr, ApplyTiming::Immediate, SettingSection::Audio, 0, SettingStorage::U16, 2, SettingRule::Range,
     1, 65535, 1, nullptr, 0, nullptr, SettingDoor::AudioTracks, false},
};

// Every Setting, the droid's and the audio ones, for the loops that treat them
// alike: the defaults and the NVS save and load.
template <typename Fn>
void forEachSetting(Fn fn) {
    for (const ConfigSetting& setting : kConfigSettings) {
        fn(setting);
    }
    for (const ConfigSetting& setting : kAudioSettings) {
        fn(setting);
    }
}


constexpr size_t kConfigSettingCount = sizeof(kConfigSettings) / sizeof(kConfigSettings[0]);

// The Dome Rotation rename (#504, operator 2026-11-09): every name these
// Settings answered to as the Dome ESC's. Input only, until the next release
// (include/config_settings.h, "Renamed Settings").
const RenamedSetting kRenamedSettings[] = {
    {"enableDomeEsc", "components.domeEsc.enabled", "enableDomeRotation"},
    {"domeEscNeutralUs", "domeEsc.neutralUs", "domeRotationNeutralUs"},
    {"domeEscMinPulseUs", "domeEsc.minPulseUs", "domeRotationMinPulseUs"},
    {"domeEscMaxPulseUs", "domeEsc.maxPulseUs", "domeRotationMaxPulseUs"},
    {"domeEscSpeedLimitPct", "domeEsc.speedLimitPct", "domeRotationSpeedLimitPct"},
    {"domeEscRndEnable", "domeEsc.rndEnable", "domeRotationRndEnable"},
    {"domeEscRndSpeedPct", "domeEsc.rndSpeedPct", "domeRotationRndSpeedPct"},
    {"domeEscRndPauseMin", "domeEsc.rndPauseMin", "domeRotationRndPauseMin"},
    {"domeEscRndPauseMax", "domeEsc.rndPauseMax", "domeRotationRndPauseMax"},
    {"domeEscRndMoveMs", "domeEsc.rndMoveMs", "domeRotationRndMoveMs"},
    {"domeEscFullTurnMs", "domeEsc.fullTurnMs", "domeRotationFullTurnMs"},
    {"domeEscFullTurnPct", "domeEsc.fullTurnPct", "domeRotationFullTurnPct"},
    {"domeEscPositiveTurn", "domeEsc.positiveTurn", "domeRotationPositiveTurn"},
};
constexpr size_t kRenamedSettingCount = sizeof(kRenamedSettings) / sizeof(kRenamedSettings[0]);
static_assert(kRenamedSettingCount <= RENAMED_SETTING_MAX,
              "a request's renamed inputs are one bit each (ConfigApplyResult)");

// -----------------------------------------------------------------------------
// Settings of an Output
//
// The Motion Profile's bounds are the stored row's own
// (servoOutputRowNormalise()), so a number the row door takes is exactly one the
// row keeps. The ends and the centre are checked against what any servo takes,
// SERVO_PULSE_MIN_US..SERVO_PULSE_MAX_US, and nothing narrower: the fitted
// component's band is applied on the row by the Commit Step, which CLAMPS into
// it and names what it moved, because the band can narrow after the ends were
// recorded and refusing would throw a calibration away (ADR 0068).
// -----------------------------------------------------------------------------
// A row Setting's storage, row offset, edit offset and edit bit, read off the
// row's own field table (kServoOutputRowFields, include/servo_output_row.h) by
// the bit, so none of them is restated here. That table already holds each
// member to the edit member that carries it.
constexpr SettingStorage rowStorageOf(ServoOutputRowFieldKind kind) {
    switch (kind) {
        case SERVO_ROW_FIELD_U16:
            return SettingStorage::U16;
        case SERVO_ROW_FIELD_BOOL:
            return SettingStorage::Bool;
        case SERVO_ROW_FIELD_PARTS:
            return SettingStorage::Text;
        case SERVO_ROW_FIELD_DRIVER:
        case SERVO_ROW_FIELD_U8:
        case SERVO_ROW_FIELD_EASING:
        case SERVO_ROW_FIELD_BOOT:
        case SERVO_ROW_FIELD_COMPONENT:
        default:
            return SettingStorage::U8;  // a byte, or an enum stored in one
    }
}

#define PA_ROW_FIELD(bit)                                                                   \
    rowStorageOf(servoOutputRowFieldOf(bit).kind), servoOutputRowFieldOf(bit).rowOffset,    \
        servoOutputRowFieldOf(bit).editOffset, (uint16_t)(bit)

// When each takes effect: the Motion Profile, the ends, the calibrated bit and
// the Parts are read off the live row on every move, the release time at every
// arrival (0 is never, and a light never releases), and so is the servo model
// `component` names, which bounds the very next move. Whether an Output is
// wired, its LED count and its power-up setting are read once at start
// (servoTaskInit(), auxLedTask(), the boot pass). A `component` change between
// a servo and a light is read at start too (servoTaskInit()'s lit mask); the
// Lights page, the one door that makes it, says so itself (data/lights.js).
constexpr OutputRowSetting kOutputRowSettings[] = {
    {"wired", ApplyTiming::AtReboot, RowSettingStore::Wired, RowSettingOn::Every, SettingStorage::Bool, 0, 0, 0,
     SettingRule::Bool, 0, 1, nullptr},
    {"component", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_COMPONENT),
     SettingRule::Words, 0, 0, &kComponentWords},
    {"ledCount", ApplyTiming::AtReboot, RowSettingStore::Row, RowSettingOn::LightCapable, PA_ROW_FIELD(SERVO_FIELD_LED_COUNT),
     SettingRule::Range, SERVO_LIGHT_LEDS_MIN, SERVO_LIGHT_LEDS_MAX, nullptr},
    {"throwMs", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_THROW_MS),
     SettingRule::Range, SERVO_THROW_MS_MIN, SERVO_THROW_MS_MAX, nullptr},
    {"accelMs", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_ACCEL_MS),
     SettingRule::Range, SERVO_ACCEL_MS_MIN, SERVO_ACCEL_MS_MAX, nullptr},
    {"ease", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_EASING),
     SettingRule::Words, 0, 0, &kEasingWords},
    {"release", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_RELEASE_MS),
     SettingRule::Range, SERVO_RELEASE_MS_NEVER, SERVO_RELEASE_MS_MAX, nullptr},
    {"boot", ApplyTiming::AtReboot, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_BOOT),
     SettingRule::Words, 0, 0, &kBootWords},
    {"openUs", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_OPEN),
     SettingRule::Range, SERVO_PULSE_MIN_US, SERVO_PULSE_MAX_US, nullptr},
    {"centreUs", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_CENTRE),
     SettingRule::Range, SERVO_PULSE_MIN_US, SERVO_PULSE_MAX_US, nullptr},
    {"closeUs", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_CLOSE),
     SettingRule::Range, SERVO_PULSE_MIN_US, SERVO_PULSE_MAX_US, nullptr},
    {"calibrated", ApplyTiming::Immediate, RowSettingStore::Row, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_CALIBRATED),
     SettingRule::Bool, 0, 1, nullptr},
    {"parts", ApplyTiming::Immediate, RowSettingStore::Parts, RowSettingOn::Every, PA_ROW_FIELD(SERVO_FIELD_PARTS),
     SettingRule::Range, 0, SERVO_OUTPUT_PART_SLOTS, nullptr},
};

#undef PA_ROW_FIELD
#undef PA_SETTING_FIELD

constexpr size_t kOutputRowSettingCount = sizeof(kOutputRowSettings) / sizeof(kOutputRowSettings[0]);

constexpr bool sameText(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// A row Setting stored on the row is named by its field's one name, and an
// edit can carry it: the key GET writes and POST reads is the row field's name
// (kServoOutputRowFields), not a second spelling of it. The key is still
// written out in the declaration, where tools/setting_declarations.py reads it
// for the words check; this holds the two to one spelling.
constexpr bool rowSettingsNameTheirFields() {
    for (const OutputRowSetting& setting : kOutputRowSettings) {
        if (setting.store == RowSettingStore::Wired) {
            continue;
        }
        const ServoOutputRowField& field = servoOutputRowFieldOf(setting.fieldBit);
        if (!sameText(setting.key, field.name) ||
            (setting.store == RowSettingStore::Row && field.editOffset == SERVO_ROW_FIELD_NO_EDIT)) {
            return false;
        }
    }
    return true;
}
static_assert(rowSettingsNameTheirFields(),
              "each Output row Setting's key is its row field's name, and an edit carries it");

// -----------------------------------------------------------------------------
// Storage
// -----------------------------------------------------------------------------
int32_t loadNumber(SettingStorage storage, const uint8_t* at) {
    switch (storage) {
        case SettingStorage::Bool: {
            bool v;
            memcpy(&v, at, sizeof(v));
            return v ? 1 : 0;
        }
        case SettingStorage::U8:
            return *at;
        case SettingStorage::U16: {
            uint16_t v;
            memcpy(&v, at, sizeof(v));
            return v;
        }
        case SettingStorage::I16: {
            int16_t v;
            memcpy(&v, at, sizeof(v));
            return v;
        }
        case SettingStorage::U32: {
            uint32_t v;
            memcpy(&v, at, sizeof(v));
            return (int32_t)v;
        }
        case SettingStorage::Text:
        default:
            return 0;
    }
}

void storeNumber(SettingStorage storage, uint8_t* at, int32_t value) {
    switch (storage) {
        case SettingStorage::Bool: {
            const bool v = value != 0;
            memcpy(at, &v, sizeof(v));
            break;
        }
        case SettingStorage::U8:
            *at = (uint8_t)value;
            break;
        case SettingStorage::U16: {
            const uint16_t v = (uint16_t)value;
            memcpy(at, &v, sizeof(v));
            break;
        }
        case SettingStorage::I16: {
            const int16_t v = (int16_t)value;
            memcpy(at, &v, sizeof(v));
            break;
        }
        case SettingStorage::U32: {
            const uint32_t v = (uint32_t)value;
            memcpy(at, &v, sizeof(v));
            break;
        }
        case SettingStorage::Text:
        default:
            break;
    }
}

uint8_t* sectionOf(ConfigSnapshot* snap, SettingSection section) {
    switch (section) {
        case SettingSection::Drive:
            return reinterpret_cast<uint8_t*>(&snap->drive);
        case SettingSection::Dome:
            return reinterpret_cast<uint8_t*>(&snap->dome);
        case SettingSection::Audio:
            return reinterpret_cast<uint8_t*>(&snap->audio);
        case SettingSection::System:
        default:
            return reinterpret_cast<uint8_t*>(&snap->system);
    }
}

const uint8_t* sectionOf(const ConfigSnapshot& snap, SettingSection section) {
    return sectionOf(const_cast<ConfigSnapshot*>(&snap), section);
}

// -----------------------------------------------------------------------------
// Words
// -----------------------------------------------------------------------------
bool wordEqualsIgnoringCase(const char* typed, const char* word) {
    size_t i = 0;
    for (; word[i] != '\0'; ++i) {
        if (tolower((unsigned char)typed[i]) != tolower((unsigned char)word[i])) {
            return false;
        }
    }
    return typed[i] == '\0';
}

bool wordValue(const SettingWords& words, const char* raw, int32_t* value) {
    for (uint8_t i = 0; i < words.count; ++i) {
        const uint8_t v = (uint8_t)(words.first + i);
        const char* name = words.nameOf(v);
        if (name != nullptr && wordEqualsIgnoringCase(raw, name)) {
            *value = v;
            return true;
        }
    }
    return false;
}

bool wordIsKnown(const SettingWords& words, int32_t value) {
    return value >= words.first && value < words.first + words.count &&
           words.nameOf((uint8_t)value) != nullptr;
}

// `a,b,c` for accepts, or `a, b, c or d` for the sentence.
void joinWords(const SettingWords& words, bool forSentence, char* out, size_t outSize) {
    size_t used = 0;
    out[0] = '\0';
    for (uint8_t i = 0; i < words.count && used < outSize; ++i) {
        const char* sep = i == 0 ? "" : !forSentence ? "," : i + 1 == words.count ? " or " : ", ";
        const int n = snprintf(out + used, outSize - used, "%s%s", sep,
                               words.nameOf((uint8_t)(words.first + i)));
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
}

// -----------------------------------------------------------------------------
// Checks shared by both kinds of Setting
// -----------------------------------------------------------------------------
constexpr const char* kBoolAccepts = "true,false,1,0";

// The number `raw` names under a Range, Words or Bool rule. False, with the
// refusal and its sentence written, when the rule does not take it.
bool parseNumberRule(SettingRule rule, SettingStorage storage, int32_t lo, int32_t hi,
                     const SettingWords* words, const char* raw, const char* field,
                     int32_t* value, ApplyRefusal* refusal, char* sentence, size_t sentenceSize) {
    if (rule == SettingRule::Bool) {
        bool b = false;
        if (raw != nullptr && parseBoolValue(raw, &b)) {
            *value = b ? 1 : 0;
            return true;
        }
        snprintf(sentence, sentenceSize, "%s must be true/false or 1/0", field);
        applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, field, kBoolAccepts);
        return false;
    }

    if (raw != nullptr && words != nullptr && wordValue(*words, raw, value)) {
        return true;
    }

    if (rule == SettingRule::Letter) {
        const int letter = raw != nullptr && raw[0] != '\0' && raw[1] == '\0'
                               ? toupper((unsigned char)raw[0])
                               : -1;
        if (letter >= lo && letter <= hi) {
            *value = letter;
            return true;
        }
        if (sentence != nullptr) {
            snprintf(sentence, sentenceSize, "%s must be a single letter %c-%c", field, (char)lo,
                     (char)hi);
        }
        char accepts[8];
        snprintf(accepts, sizeof(accepts), "%c..%c", (char)lo, (char)hi);
        applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, field, accepts);
        return false;
    }

    if ((rule == SettingRule::Range || rule == SettingRule::Mask) && raw != nullptr) {
        bool parsed = false;
        if (storage == SettingStorage::I16) {
            int16_t v = 0;
            parsed = parseDriveValue(raw, &v);
            *value = v;
        } else {
            uint32_t v = 0;
            parsed = parseUint32Value(raw, &v) && v <= (uint32_t)INT32_MAX;
            *value = (int32_t)v;
        }
        if (parsed && *value >= lo && *value <= hi) {
            return true;
        }
    }

    // A Setting that takes words is refused in its words, a number in its range.
    if (words != nullptr) {
        char list[APPLY_REFUSAL_ACCEPTS_MAX];
        joinWords(*words, true, list, sizeof(list));
        snprintf(sentence, sentenceSize, "%s must be %s", field, list);
        joinWords(*words, false, list, sizeof(list));
        applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, field, list);
    } else {
        snprintf(sentence, sentenceSize, "%s must be %ld..%ld", field, (long)lo, (long)hi);
        applyRefusalSetRange(refusal, field, lo, hi);
    }
    return false;
}

bool isValidIpv4Literal(const char* raw) {
    if (raw == nullptr || raw[0] == '\0') {
        return false;
    }
    const char* p = raw;
    int octetCount = 0;
    while (*p != '\0') {
        if (!isdigit((unsigned char)*p)) {
            return false;
        }
        int value = 0;
        int digits = 0;
        while (*p != '\0' && *p != '.') {
            if (!isdigit((unsigned char)*p)) {
                return false;
            }
            value = (value * 10) + (*p - '0');
            digits++;
            if (digits > 3 || value > 255) {
                return false;
            }
            p++;
        }
        if (digits == 0) {
            return false;
        }
        octetCount++;
        if (octetCount > 4) {
            return false;
        }
        if (*p == '.') {
            p++;
            if (*p == '\0') {
                return false;
            }
        }
    }
    return octetCount == 4;
}

}  // namespace

// =============================================================================
// Settings of the droid
// =============================================================================
size_t configSettingCount() { return kConfigSettingCount; }

const ConfigSetting& configSettingAt(size_t index) { return kConfigSettings[index]; }

const ConfigSetting* configSettingByForm(const char* form) {
    if (form == nullptr) {
        return nullptr;
    }
    for (const ConfigSetting& setting : kConfigSettings) {
        if (strcmp(setting.form, form) == 0) {
            return &setting;
        }
    }
    return nullptr;
}

// =============================================================================
// Renamed Settings
// =============================================================================
size_t renamedSettingCount() { return kRenamedSettingCount; }

const RenamedSetting& renamedSettingAt(size_t index) { return kRenamedSettings[index]; }

const RenamedSetting* renamedSettingByForm(const char* form, size_t* index) {
    if (form == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kRenamedSettingCount; ++i) {
        if (strcmp(kRenamedSettings[i].form, form) == 0) {
            if (index != nullptr) {
                *index = i;
            }
            return &kRenamedSettings[i];
        }
    }
    return nullptr;
}

int32_t configSettingNumber(const ConfigSetting& setting, const ConfigSnapshot& snap) {
    return loadNumber(setting.storage, sectionOf(snap, setting.section) + setting.offset);
}

void configSettingFormat(const ConfigSetting& setting, const ConfigSnapshot& snap, char* out,
                         size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    const uint8_t* at = sectionOf(snap, setting.section) + setting.offset;
    const int32_t value = loadNumber(setting.storage, at);
    switch (setting.rule) {
        case SettingRule::Bool:
            snprintf(out, outSize, "%s", value != 0 ? "true" : "false");
            return;
        case SettingRule::Words: {
            const char* word = wordIsKnown(*setting.words, value) ? setting.words->nameOf((uint8_t)value) : "";
            snprintf(out, outSize, "%s", word);
            return;
        }
        case SettingRule::Member: {
            const ComponentPartEntry* part = componentPartByValue((uint8_t)value);
            snprintf(out, outSize, "%s", part != nullptr ? part->id : "");
            return;
        }
        case SettingRule::Ipv4:
        case SettingRule::SequenceName:
            snprintf(out, outSize, "%.*s", (int)setting.size, reinterpret_cast<const char*>(at));
            return;
        case SettingRule::Range:
        default:
            snprintf(out, outSize, "%ld", (long)value);
            return;
    }
}

bool configSettingApply(const ConfigSetting& setting, const char* raw, ConfigSnapshot* snap,
                        ApplyRefusal* refusal, char* sentence, size_t sentenceSize) {
    uint8_t* at = sectionOf(snap, setting.section) + setting.offset;
    switch (setting.rule) {
        case SettingRule::Member: {
            // Named by its Component Registry id rather than the number it is
            // stored as, so nothing outside the registry has to know the
            // numbering. A roadmap row and a member of another family are both
            // refused, by the rule a picker's lineup comes from. The sentence
            // never echoes what was asked: it lands in a JSON error body.
            const ComponentPartEntry* part = componentPartById(raw);
            if (part == nullptr || part->category != setting.family ||
                !componentPartIsSelectable(*part)) {
                snprintf(sentence, sentenceSize, "%s %s", setting.form, setting.says);
                applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, setting.form);
                return false;
            }
            storeNumber(setting.storage, at, part->value);
            return true;
        }
        case SettingRule::Ipv4: {
            const bool empty = raw != nullptr && raw[0] == '\0';
            if (raw == nullptr || strlen(raw) >= setting.size || (!empty && !isValidIpv4Literal(raw))) {
                snprintf(sentence, sentenceSize, "%s %s", setting.form, setting.says);
                applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, setting.form);
                return false;
            }
            snprintf(reinterpret_cast<char*>(at), setting.size, "%s", raw);
            return true;
        }
        case SettingRule::SequenceName: {
            const bool empty = raw != nullptr && raw[0] == '\0';
            if (raw == nullptr || strlen(raw) >= setting.size || (!empty && !protocolCheckSeqNameValid(raw))) {
                snprintf(sentence, sentenceSize, "%s %s", setting.form, setting.says);
                applyRefusalSet(refusal, ApplyRefusalReason::OutOfRange, setting.form);
                return false;
            }
            snprintf(reinterpret_cast<char*>(at), setting.size, "%s", raw);
            return true;
        }
        case SettingRule::Range:
        case SettingRule::Words:
        case SettingRule::Bool:
        default: {
            int32_t value = 0;
            if (!parseNumberRule(setting.rule, setting.storage, setting.lo, setting.hi,
                                 setting.words, raw, setting.form, &value, refusal, sentence,
                                 sentenceSize)) {
                return false;
            }
            storeNumber(setting.storage, at, value);
            return true;
        }
    }
}

void configSettingsDefaults(ConfigSnapshot* snap) {
    forEachSetting([snap](const ConfigSetting& setting) {
        uint8_t* at = sectionOf(snap, setting.section) + setting.offset;
        switch (setting.rule) {
            case SettingRule::Member:
                // A controller never asked which product it has starts on the
                // one its build names.
                storeNumber(setting.storage, at,
                            componentCategoryDefaultMember((ComponentCategoryId)setting.family));
                break;
            case SettingRule::Ipv4:
            case SettingRule::SequenceName:
                at[0] = '\0';
                break;
            default:
                storeNumber(setting.storage, at, setting.def);
                break;
        }
    });
}

bool configSettingsWrite(SettingSection section, const void* sectionData, ConfigWriter& writer) {
    const uint8_t* base = static_cast<const uint8_t*>(sectionData);
    bool ok = true;
    forEachSetting([&](const ConfigSetting& setting) {
        if (setting.section != section) {
            return;
        }
        const uint8_t* at = base + setting.offset;
        int32_t value = loadNumber(setting.storage, at);
        if (setting.rule == SettingRule::Mask) {
            value &= setting.hi;  // the bits above the mask were flags, and are not stored
        }
        switch (setting.storage) {
            case SettingStorage::Bool:
                ok = writer.writeBool(setting.nvsKey, value != 0) && ok;
                break;
            case SettingStorage::U8:
                ok = writer.writeU8(setting.nvsKey, (uint8_t)value) && ok;
                break;
            case SettingStorage::U16:
                ok = writer.writeU16(setting.nvsKey, (uint16_t)value) && ok;
                break;
            case SettingStorage::I16:
                ok = writer.writeI16(setting.nvsKey, (int16_t)value) && ok;
                break;
            case SettingStorage::U32:
                ok = writer.writeU32(setting.nvsKey, (uint32_t)value) && ok;
                break;
            case SettingStorage::Text:
                // Written unconditionally, empty included. An empty peer IP is
                // the "not configured" state, and it must overwrite whatever an
                // earlier save stored: NVS keeps every key a save does not
                // touch, so skipping the key here would leave the old address
                // to come back on the next cold boot. Writing "" is a real
                // store, not a no-op: Preferences::putString only short-circuits
                // on a null pointer, then calls nvs_set_str (arduino-esp32
                // 3.3.7, libraries/Preferences/src/Preferences.cpp:264-279),
                // which stores strlen(value) + 1 bytes -- one byte for ""
                // (ESP-IDF 5.5, components/nvs_flash/src/nvs_handle_simple.cpp:31-37).
                // PrefsWriter::writeStr already treats putString's 0 return for
                // an empty string as success, and the WiFi serializer relies on
                // the same path for an empty STA SSID.
                ok = writer.writeStr(setting.nvsKey, reinterpret_cast<const char*>(at)) && ok;
                break;
        }
    });
    return ok;
}

void configSettingsRead(SettingSection section, const ConfigReader& reader, void* sectionData) {
    uint8_t* base = static_cast<uint8_t*>(sectionData);
    forEachSetting([&](const ConfigSetting& setting) {
        if (setting.section != section) {
            return;
        }
        uint8_t* at = base + setting.offset;
        const int32_t held = loadNumber(setting.storage, at);
        int32_t value = held;
        switch (setting.storage) {
            case SettingStorage::Bool:
                value = reader.readBool(setting.nvsKey, held != 0) ? 1 : 0;
                break;
            case SettingStorage::U8:
                value = reader.readU8(setting.nvsKey, (uint8_t)held);
                break;
            case SettingStorage::U16:
                value = reader.readU16(setting.nvsKey, (uint16_t)held);
                break;
            case SettingStorage::I16:
                value = reader.readI16(setting.nvsKey, (int16_t)held);
                break;
            case SettingStorage::U32: {
                // A stored number past INT32_MAX is out of every range here.
                const uint32_t raw = reader.readU32(setting.nvsKey, (uint32_t)held);
                value = raw > (uint32_t)INT32_MAX ? INT32_MAX : (int32_t)raw;
                break;
            }
            case SettingStorage::Text: {
                // Anything too long for its field is refused rather than cut:
                // half an address is not an address.
                const String stored = reader.readStr(setting.nvsKey, reinterpret_cast<const char*>(at));
                if (stored.length() >= setting.size) {
                    at[0] = '\0';
                } else {
                    snprintf(reinterpret_cast<char*>(at), setting.size, "%s", stored.c_str());
                }
                // A name no door would take is not a name: emptied, so the
                // Stand Down runs its default rather than sending it.
                if (setting.rule == SettingRule::SequenceName && at[0] != '\0' &&
                    !protocolCheckSeqNameValid(reinterpret_cast<const char*>(at))) {
                    at[0] = '\0';
                }
                return;
            }
        }
        // What the door would refuse is repaired on the way in, so a value no
        // page could have saved never reaches the task that reads it.
        if (setting.repairOnLoad) {
            switch (setting.rule) {
                case SettingRule::Range:
                    value = value < setting.lo ? setting.lo : value > setting.hi ? setting.hi : value;
                    break;
                case SettingRule::Words:
                    if (!wordIsKnown(*setting.words, value)) {
                        value = setting.def;
                    }
                    break;
                case SettingRule::Mask:
                    value &= setting.hi;
                    break;
                case SettingRule::Bool:
                case SettingRule::Member:
                case SettingRule::Ipv4:
                case SettingRule::SequenceName:
                default:
                    break;
            }
        }
        storeNumber(setting.storage, at, value);
    });
}

// =============================================================================
// The audio Settings
// =============================================================================
const ConfigSetting* catalogBindingSetting(const char* part) {
    if (part == nullptr) {
        return nullptr;
    }
    for (const ConfigSetting& setting : kCatalogBindingSettings) {
        if (strcmp(setting.form, part) == 0) {
            return &setting;
        }
    }
    return nullptr;
}

size_t audioSettingCount() { return kAudioSettingCount; }

const ConfigSetting& audioSettingAt(size_t index) { return kAudioSettings[index]; }

const ConfigSetting* audioSettingByName(const char* name, SettingDoor door) {
    if (name == nullptr) {
        return nullptr;
    }
    for (const ConfigSetting& setting : kAudioSettings) {
        if (setting.door == door && strcmp(setting.form, name) == 0) {
            return &setting;
        }
    }
    return nullptr;
}

bool configSettingCheck(const ConfigSetting& setting, const char* raw, const char* field,
                        int32_t* value, ApplyRefusal* refusal, char* sentence,
                        size_t sentenceSize) {
    return parseNumberRule(setting.rule, setting.storage, setting.lo, setting.hi, setting.words,
                           raw, field, value, refusal, sentence, sentenceSize);
}

// =============================================================================
// Settings of an Output
// =============================================================================
size_t outputRowSettingCount() { return kOutputRowSettingCount; }

const OutputRowSetting& outputRowSettingAt(size_t index) { return kOutputRowSettings[index]; }

bool outputRowSettingIsOn(const OutputRowSetting& setting, const BoardOutput* board) {
    return setting.on == RowSettingOn::Every || (board != nullptr && board->lightCapable);
}

int32_t outputRowSettingNumber(const OutputRowSetting& setting, const ServoOutputRow& row) {
    return loadNumber(setting.storage, reinterpret_cast<const uint8_t*>(&row) + setting.rowOffset);
}

const char* outputRowSettingWord(const OutputRowSetting& setting, const ServoOutputRow& row) {
    const int32_t value = outputRowSettingNumber(setting, row);
    return setting.words != nullptr && wordIsKnown(*setting.words, value)
               ? setting.words->nameOf((uint8_t)value)
               : "";
}

bool outputRowSettingParse(const OutputRowSetting& setting, const char* raw, const char* field,
                           int32_t* value, ApplyRefusal* refusal, char* sentence,
                           size_t sentenceSize) {
    return parseNumberRule(setting.rule, setting.storage, setting.lo, setting.hi, setting.words, raw,
                           field, value, refusal, sentence, sentenceSize);
}

void outputRowSettingSetOnEdit(const OutputRowSetting& setting, int32_t value, ServoOutputEdit* edit) {
    storeNumber(setting.storage, reinterpret_cast<uint8_t*>(edit) + setting.editOffset, value);
    edit->fields |= setting.fieldBit;
}
