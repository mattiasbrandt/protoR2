// =============================================================================
// include/config_store.h
//
// Config schema module  --  centralized NVS key definitions, load/save, and
// scalar validation for all cfg_* configuration fields.
//
// Design:
// - ConfigSnapshot is an in-flight copy of config state; used only at
//   load/save boundaries (boot and API updates).
// - All cfg_* NVS keys are defined and owned by this module.
// - Schema versioning: Version 0 (legacy) -> 1 (current). Bump on rename/removal/type change.
// - configLoad/configSave are caller-opened (Preferences lifecycle managed by caller).
//   The saves a Commit Step makes are not: configPersist(), saveConfigToNvs() and
//   configPersistSystem() open the namespace themselves and write in the store's
//   one order (#424).
// - configSave() performs no mutex lock and no robotState reads; callers capture snapshot.
// - What a Setting accepts, its NVS key and its default are its declaration's
//   (include/config_settings.h), not this module's.
// =============================================================================
#pragma once

#include <Preferences.h>

#include "config.h"
#include "robot_state.h"
#include "servo_output_row.h"  // ServoOutputRepairReport, for the load below

// NVS schema version
// 0 (legacy) -> 1: key renames. 1 -> 2: log_level renumbered for the WARN tier
// (old 2=Info/3=Debug become 3/4; see configLoad()).
// 2 -> 3: component toggle identity rename (en_s1->en_drive, en_dome->en_dome_esc,
// en_s3->en_r2link, en_s2->en_audio, rcp_snd->rcp_aud, rcs_snd->rcs_aud, rc_sound->rc_aud)
// 3 -> 4: Dome Rotation rename (#504): en_dome_esc->en_dome_rot and each dome_* key
// of a Dome Rotation Setting to its drot_* key; dome_min/dome_max, which nothing
// read, are removed. dome_wip is protoR2link's and keeps its key.
//
// Deliberately NOT bumped for #345, which removed the five fixed servo key
// sets. This number gates a migration that runs at load, and the removal needs
// none: the row form has been stored beside the old keys since #338, the row
// loader adopts a key set on a row nothing has written, and a stored row always
// wins -- so the crossing is idempotent and marker-free in both directions. A
// bump would buy nothing and cost something real: `stored > CURRENT` is the
// reset-to-defaults branch, so an image from before this slice would wipe a
// controller that had already been stamped by one after it.
constexpr uint8_t CONFIG_SCHEMA_VERSION = 4;
constexpr char CONFIG_SCHEMA_VERSION_KEY[] = "schema_ver";
// The schema-1 log level, kept while its 1 -> 2 renumber is in flight so a
// boot cut off before the stamp renumbers the same value again (configLoad()).
constexpr char CONFIG_LOG_LEVEL_SCHEMA1_KEY[] = "log_level_s1";

struct DriveConfig {
    int16_t speedLimitMax;
    int16_t speedPresetSlow;
    int16_t speedPresetNormal;
    int16_t speedPresetTurbo;
    SpeedPresetId speedPresetActive;
    // The Foot Mixer's Settings (include/foot_mixer.h, #541). Placed in the
    // three bytes of padding after speedPresetActive, so DriveConfig and the
    // ConfigSnapshot size asserted below do not grow.
    bool footReverseLeft;
    bool footReverseRight;
    bool footSwap;
    uint32_t sbusTimeoutMs;
    uint32_t webDriveTimeoutMs;
    // Smooth Drive's Settings, the Drive Shaper's times (include/drive_shaper.h,
    // #626), in milliseconds; 0 is off.
    uint16_t timeToSpeedMs;
    uint16_t timeToStopMs;
    uint16_t timeToFullTurnMs;
    // And its steering limit and response curve (#627), in percent; 100 and 0
    // are off. Placed in the two bytes of padding after timeToFullTurnMs, so
    // DriveConfig and the ConfigSnapshot size asserted below do not grow.
    uint8_t steeringLimitPct;
    uint8_t responseCurvePct;
};

struct AudioConfig {
    uint8_t audioVolume;
    uint16_t snd_scream;
    uint16_t snd_faint;
    uint16_t snd_leia;
    uint16_t snd_cantina_s;
    uint16_t snd_sw_theme;
    uint16_t snd_imp_march;
    uint16_t snd_cantina_l;
    uint16_t snd_startup;
    uint16_t snd_doodoo;
    uint16_t snd_failure;
    uint16_t snd_disco;
    uint16_t snd_happy;
    uint16_t snd_mahna;
    uint16_t snd_inlove;
    uint16_t snd_macho;
    uint16_t snd_gangnam;
    uint16_t snd_uptown;
    uint16_t snd_celebr;
    uint16_t snd_stayin;
    uint16_t snd_harlem;
    uint16_t snd_pbjtime;
    uint16_t snd_sys_boot;
    uint16_t snd_sys_mode_n;
    uint16_t snd_sys_mode_s;
    uint16_t snd_sys_mode_t;
    uint16_t snd_sys_drv_on;
    uint16_t snd_sys_dome_on;
    uint16_t snd_sys_net_down;  // C6 link degraded announcement (#189). NVS
                                // key is "snd_sys_netdown" (see
                                // config_serializer.cpp), 15 chars -- the
                                // ESP-IDF Preferences key length limit -- while
                                // this struct member keeps the descriptive name.
    uint16_t snd_rand_min;
    uint16_t snd_rand_max;
    uint16_t snd_int_quiet;
    uint16_t snd_int_mid;
    uint16_t snd_int_full;
    uint16_t snd_int_awake;
    uint16_t snd_moodcat_quiet;
    uint16_t snd_moodcat_mid;
    uint16_t snd_moodcat_full;
    uint16_t snd_moodcat_awakeplus;
    uint16_t snd_cat_gen_lo;
    uint16_t snd_cat_gen_hi;
    uint16_t snd_cat_chat_lo;
    uint16_t snd_cat_chat_hi;
    uint16_t snd_cat_hap_lo;
    uint16_t snd_cat_hap_hi;
    uint16_t snd_cat_proc_lo;
    uint16_t snd_cat_proc_hi;
    uint16_t snd_cat_sad_lo;
    uint16_t snd_cat_sad_hi;
    uint16_t snd_cat_sent_lo;
    uint16_t snd_cat_sent_hi;
    uint16_t snd_cat_hum_lo;
    uint16_t snd_cat_hum_hi;
    uint16_t snd_cat_scrm_lo;
    uint16_t snd_cat_scrm_hi;
    uint16_t snd_cat_ooh_lo;
    uint16_t snd_cat_ooh_hi;
    uint16_t snd_cat_alrm_lo;
    uint16_t snd_cat_alrm_hi;
    uint16_t snd_cat_snarky_lo;
    uint16_t snd_cat_snarky_hi;
    uint16_t snd_cat_whis_lo;
    uint16_t snd_cat_whis_hi;
};

// ServoConfig is gone (#413). It ended as two fields - which single Output
// carried the LED strip, and how many LEDs were on it - and both were a second
// store of something an addressed Servo Output row already answers: a wire
// carries a Light Type when its `component` names one, and the LEDs on it are
// that row's `led_count` (ADR 0067). One droid, one strip was the limit that
// model imposed, and there is now no servo-adjacent setting that is not
// per-output, so there is no struct left to hold one. The endpoints and
// component types left earlier (#345, ADR 0041) and the sequence dwell after
// them (#354, #362).

// -----------------------------------------------------------------------------
// Device WiFi Settings (ADR 0015  --  runtime WiFi provisioning)
// -----------------------------------------------------------------------------

// WifiMode is the ongoing operator-selected posture once provisioned.
// It is meaningless while wifi.provisioned == false (Unprovisioned Controller).
enum class WifiMode : uint8_t {
    CLIENT = 0,         // WiFi Client Mode  --  join an existing network
    STANDALONE_AP = 1,  // Standalone AP Mode  --  host the controller's own network
};

constexpr size_t WIFI_SSID_MAX_LEN = 32;      // 802.11 SSID length limit
constexpr size_t WIFI_PASSWORD_MAX_LEN = 63;  // WPA2-PSK passphrase length limit
constexpr size_t WIFI_PASSWORD_MIN_LEN = 8;   // ESP32 SoftAP / WPA2 minimum (empty = open network)

// WifiConfig is Device WiFi Settings: the operator-selected WiFi posture and
// network credentials retained by the controller after provisioning. Default
// value (provisioned == false) represents an Unprovisioned Controller.
struct WifiConfig {
    bool provisioned;
    WifiMode mode;
    char sta_ssid[WIFI_SSID_MAX_LEN + 1];
    char sta_password[WIFI_PASSWORD_MAX_LEN + 1];
    char ap_ssid[WIFI_SSID_MAX_LEN + 1];
    char ap_password[WIFI_PASSWORD_MAX_LEN + 1];
};

// WifiConfigView is the normal-read shape of Device WiFi Settings: it carries
// password-set flags instead of plaintext passwords, so API/status snapshots
// never echo saved WiFi credentials.
struct WifiConfigView {
    bool provisioned;
    WifiMode mode;
    char sta_ssid[WIFI_SSID_MAX_LEN + 1];
    bool sta_password_set;
    char ap_ssid[WIFI_SSID_MAX_LEN + 1];
    bool ap_password_set;
};

// wifiConfigToView: pure projection from persisted settings to the
// password-safe read shape. No plaintext password ever reaches the result.
WifiConfigView wifiConfigToView(const WifiConfig& cfg);

// wifiConfigsDiffer: true if any operator-relevant field (provisioned state,
// mode, SSIDs, or password content) differs between two Device WiFi Settings
// snapshots. Used to report active-vs-pending state for a Staged Network
// Switch (ADR 0015): compare the settings actually applied at last WiFi
// bootstrap against the currently persisted settings.
bool wifiConfigsDiffer(const WifiConfig& a, const WifiConfig& b);

struct DomeConfig {
    uint16_t dome_neutral_us;
    uint16_t dome_min_pulse_us;
    uint16_t dome_max_pulse_us;
    uint8_t dome_speed_limit_pct;
    bool dome_rnd_enable;
    uint8_t dome_rnd_speed_pct;
    uint8_t dome_rnd_pause_min;
    uint8_t dome_rnd_pause_max;
    uint16_t dome_rnd_move_ms;
    char dome_wifi_peer_ip[16];
    // The Dome Bearing's calibration (include/dome_bearing.h, #445): how long
    // one full turn takes, the share of the ESC's full pulse range it was timed
    // at, and which way a positive command turns the dome from above. Each is
    // 0 until the builder records it, and the bearing cannot be believed until
    // all three are.
    uint16_t dome_full_turn_ms;
    uint8_t dome_full_turn_pct;
    uint8_t dome_positive_turn;  // DomeTurnDirection
    // Smallest turn (#504): a Dome ESC's distance from neutral, in us, where
    // every non-zero turn starts (domeSpeedToPulseUs()). 0 is off: the pulse
    // grows from neutral, as it always did.
    uint16_t dome_smallest_turn_us;
    // Pause before reversing (#504): how long a stop is held on the wire
    // before a turn the other way, for every Dome Rotation product. 0 is off.
    uint16_t dome_reverse_pause_ms;
};

// A sequence name, "DM:" and at most 18 characters (PC_NAME_BODY_MAX,
// include/protocol_check.h, which src/config_settings.cpp holds this to), and
// its terminator.
static constexpr size_t STAND_DOWN_SEQUENCE_SIZE = 3 + 18 + 1;

struct SystemConfig {
    char droid_name[DROID_NAME_MAX_LEN + 1];
    bool mdns_use_name;
    uint8_t logLevel;
    bool enable_arm1;
    bool enable_arm2;
    bool enable_aux1;
    bool enable_aux2;
    bool enable_aux3;
    bool enable_dome_esc;
    bool enable_rc_ch1;
    bool enable_rc_ch2;
    bool enable_rc_ch3;
    bool enable_rc_ch4;
    bool enable_rc_ch5;
    bool enable_rc_ch6;
    bool single_sbus_use_ch2;
    bool enable_drive;
    bool enable_audio;
    bool enable_protor2link;
    bool stationary;
    RcInputMode rc_input_mode;
    // Which sound module is fitted: a Component Registry part `value`, resolved
    // through componentResolveMember() rather than trusted, so a controller
    // carried to an image that no longer carries that module falls back to one
    // it can drive instead of going silent. Staged at reboot like a Component
    // Toggle; include/component_registry.h holds the contract.
    uint8_t sound_member;
    // Which radio the droid is driven with: a Component Registry part `value`
    // in the Radio Controller family. Nothing on the controller branches on it
    // - the receiver is read according to rc_input_mode - so it is the
    // builder's statement of their product, kept on the droid so every browser
    // shows the same one.
    uint8_t rc_member;
    // Which body servo controller drives the body's Servo Outputs beside the
    // board's own (#444): a Component Registry part `value` in the Body servo
    // controller family, resolved through componentResolveMember() like
    // sound_member. Choosing the PCA9685 adds its sixteen Outputs and the
    // board's GPIO Outputs keep working (operator, 2026-09-30; the ADR 0042
    // note). Read once at start (ADR 0027).
    uint8_t body_servo_member;
    // The PCA9685's I2C address, one board's (include/pca9685.h): 0x40 unless
    // its address jumpers are bridged. Never one of 0x70-0x73: every PCA9685
    // on the bus answers 0x70 (LED All Call), and the sub-addresses 0x71-0x73
    // are kept clear by decision - configApply() refuses them, and so does
    // pca9685Begin(). Read once at start.
    uint8_t pca_address;
    // Which Foot Drive is fitted (#543): a Component Registry part `value` in
    // the Foot Drive family, resolved through componentResolveMember() like
    // sound_member, so a value this image cannot drive boots the hoverboard.
    // Only an image that carries more than one Foot Drive declares its Setting
    // (src/config_settings.cpp); elsewhere it stays 0 and resolves to the
    // hoverboard. Read once at start (ADR 0027). It sits in the byte of padding
    // after pca_address, so ConfigSnapshot does not grow.
    uint8_t foot_drive_member;
    // Which Component Protocol a Foot Drive member that speaks more than one
    // is driven over (#544): a FootDriveProtocol value
    // (include/drive_foot_member.h), rc_pwm (0) or vesc_uart (1). Only the
    // Flipsky Mini V6 MK5 has two; the hoverboard ignores it. Read once at
    // start, with the member.
    uint8_t foot_drive_protocol;
    // The second Flipsky Mini V6 MK5's CAN id over VESC UART (#544): 0..254 is
    // the builder's override, 255 (kVescEsc2CanIdFind) finds it with
    // COMM_PING_CAN at start. Read once at start.
    uint8_t vesc_esc2_can_id;
    // The Flipsky Mini V6 MK5's motor pole pairs over VESC UART (#547): the
    // ESC reports electrical RPM, and a wheel turns once per this many of
    // its revolutions. The builder's number, the one VESC Tool's motor setup
    // asks for; the ESC's own copy is in its motor config, which protoR2 does
    // not read. Read with each telemetry reading, so a saved value applies to
    // the next one.
    uint8_t vesc_pole_pairs;
    // Which Dome Rotation product is fitted (#579): a Component Registry part
    // `value` in the Dome Rotation family, resolved through
    // componentResolveMember() like sound_member, so a value this image cannot
    // drive boots the family's default, the ISDT ESC70. Written by the
    // domeRotationMember Setting on an image that carries the SyRen 10 beside
    // the ESC70, both boards since #574 (src/config_settings.cpp, #572), whose
    // defaults store the ESC70; on an image without it no Setting writes it, it
    // stays 0 and resolves to the ESC70. Bound once at start (include/dome_rotation_member.h, ADR 0027). It
    // sits in the byte of padding after vesc_pole_pairs, so neither struct
    // grows.
    uint8_t dome_rotation_member;
    // The rate the Sabertooth Foot Drive's UART opens at (#578): an index into
    // kSabertoothBauds (include/sabertooth_baud.h), 0 for the factory 9600,
    // never the rate itself. Written by the footDriveBaud Setting on an image
    // that carries the Sabertooth (src/config_settings.cpp); elsewhere it stays
    // 0. Read at boot, when DriveTask opens the UART and when the Dome
    // Rotation member is bound (a SyRen 10 on the shared wire binds only at a
    // rate it hears, #612), so a saved rate takes effect at the next boot.
    // Only matches the droid to the controller: the droid
    // never writes the controller's own baud (#562).
    uint8_t sabertooth_baud;
    // How a Dome Rotation member wired more than one way is wired (#607): a
    // DomeRotationProtocol (include/dome_rotation_member.h), 0 for the SyRen
    // 10 sharing the Sabertooth's wire, 1 for it on the dome pin. Written by
    // the domeRotationProtocol Setting where the SyRen 10 is built; the ISDT
    // ESC70 ignores it. Its default is the shared wire, so a droid that stored
    // the SyRen before the Setting existed boots as it did. Bound with the
    // member, once at start. It sits in the byte of padding #578 left after
    // sabertooth_baud, so neither struct grows.
    uint8_t dome_rotation_protocol;
    // The Flipsky Mini V6 MK5's Maximum duty over VESC UART (#629), in
    // percent: each foot's duty is scaled by it, so a preset gives close to
    // the same speed as on R/C PWM, where the ESC stretches full input to its
    // own maximum duty (include/vesc_uart_link.h, kVescMaxDutyPct*). The
    // builder sets it to the ESC's value in VESC Tool. Read every tick. Here,
    // not beside vesc_pole_pairs, because the byte after that is taken; it
    // leaves one byte of padding before cadence_floor_ms.
    uint8_t vesc_max_duty_pct;
    // The Cadence Floor (GLOSSARY.md): the least time, in ms, the Sequence
    // Coordinator leaves between two body Outputs it starts itself. Its
    // default is the dome's measured figure, standing in for the body's, which
    // nobody has measured; include/sequence_bulk_centre.h says so at length.
    // Read from the cache each time something is paced, so a saved value is
    // the pace from the next move on.
    uint16_t cadence_floor_ms;
    // The Stand Down Sequence (GLOSSARY.md, #330, #451): the one Sequence the
    // builder nominates as putting the droid back the way it stands, as its
    // name ("DM:RESET"). Empty is never chosen, and the Stand Down then runs
    // DM:RESET (data/app.js). Nothing on the controller runs it: the page's
    // Stand Down does, so a stored name whose Sequence was deleted since stays
    // stored and the page says so, rather than being refused or emptied.
    char stand_down_sequence[STAND_DOWN_SEQUENCE_SIZE];
    RcBindingConfig rc_pwm_drive_speed;
    RcBindingConfig rc_pwm_drive_steer;
    RcBindingConfig rc_pwm_dome_speed;
    RcBindingConfig rc_pwm_arm1;
    RcBindingConfig rc_pwm_arm2;
    RcBindingConfig rc_pwm_audio;

    RcBindingConfig rc_sbus_drive_speed;
    RcBindingConfig rc_sbus_drive_steer;
    RcBindingConfig rc_sbus_dome_speed;
    RcBindingConfig rc_sbus_arm1;
    RcBindingConfig rc_sbus_arm2;
    RcBindingConfig rc_sbus_audio;
    RcTriggerBinding rc_arm1;
    RcTriggerBinding rc_arm2;
    RcTriggerBinding rc_aux1;
    RcTriggerBinding rc_aux2;
    RcTriggerBinding rc_aux3;
    RcTriggerBinding rc_audio;
    RcTriggerBinding rc_opmode;
    RcTriggerBinding rc_free0;
    RcTriggerBinding rc_free1;
    RcTriggerBinding rc_free2;
    RcTriggerBinding rc_free3;
};

// How many RC trigger binding places the RC Map has, the eleven fields above
// from rc_arm1 to rc_free3. Their order, their NVS keys and their defaults are
// the RC Map Store's place table (include/rc_map_store.h, #490), which the
// defaults, the load, the save and the single-SBUS label carry loop over and
// which checks this count; a reader that only sizes per-place state needs
// nothing more than the count. A trigger place added to SystemConfig is a row
// there and this count.
static constexpr size_t RC_TRIGGER_SLOT_COUNT = 11;

// ConfigSnapshot  --  in-flight snapshot of all cfg_* fields, used only at
// load/save boundaries. NOT persisted or shared with tasks at runtime.
struct ConfigSnapshot {
    DriveConfig drive;
    AudioConfig audio;
    DomeConfig dome;
    SystemConfig system;
    WifiConfig wifi;
};

// 916 bytes, measured - and pinned here because two comments elsewhere had
// drifted from it and one of them was load-bearing. Every by-value crossing of
// this struct contributes a 916-byte stack frame: three nested frames on the
// serial config-write path each carried one, which is how the Console task's
// chain grew past its stack and panicked both boards (#226). The serializer
// called it 744 B and ConfigCommitOutcome called itself small.
//
// It was 944 B until #345 took the five fixed servo field sets out of
// ServoConfig - ten endpoints and five component types, 28 B with the padding
// they carried - and 916 B until #362 took out the sequence dwell, two uint16_t
// fields. A shrink needs no re-measurement to be safe, because every chain this
// struct is on gets shorter; the number is still updated here so the next
// reader is not told a frame is bigger than it is.
//
// #369 grew it to 916 B: SystemConfig.rc_member, the Radio Controller's
// Component Member. One byte, but SystemConfig had no hole left for it (it is
// 2-byte aligned and ends flush), so the struct grows by two and
// ConfigSnapshot, 4-byte aligned, by four. The Console chain was re-walked
// with tools/check_task_stack_chains.py against the linked image before this
// number moved.
//
// The same number on both chip targets and on the host compiler: every member
// is an integral, float, enum or char array type, so this struct's alignment
// is 4 everywhere. A member needing 8-byte alignment would change that, and
// this assertion is where it would say so.
//
// #413 deleted ServoConfig - the last two bytes of servo config that were not
// an Output's own - and the number did NOT move: measured at 916 B before and
// after, because those two bytes sat in padding the members either side of
// them already carried. A deletion is not automatically a shrink, and the
// figure here is the compiler's rather than the arithmetic's.
//
// #453 added SystemConfig.cadence_floor_ms, the Cadence Floor, and the number
// did NOT move either: two bytes, in the padding after rc_member. Still 916 B.
//
// #444 grew it to 920 B: SystemConfig.body_servo_member took the one byte of
// padding left after rc_member, and pca_address, the PCA9685's I2C address,
// had no hole to go in - so SystemConfig grew by two (it is 2-byte aligned) and
// ConfigSnapshot, 4-byte aligned, by four. Measured off a host build of this
// header, and the Console task's chain re-walked with
// tools/check_task_stack_chains.py on both chips before this number moved.
//
// A field addition that moves the number is a decision, not an accident: it
// changes what every seam that crosses this struct costs, so re-measure the
// Console task's chain before updating the value here. The recipe moved out of
// include/config.h's comment block at #271: it is now a row in
// tools/task_stack_recipes.json, and tools/check_task_stack_chains.py re-walks
// it against a linked image, so the re-measure is a re-run rather than a
// procedure to follow by hand.
//
// #445 grew it to 924 B, on top of #444: the Dome Bearing's calibration,
// DomeConfig's full-turn time, the speed it was timed at and which way positive
// turns. Four bytes, and DomeConfig had three spare, so it grew 40 -> 44 B.
// Measured off a host build of this header after the merge, and every chain
// re-walked on both chips before this number moved.
//
// #451 grew it to 944 B: SystemConfig.stand_down_sequence, the Stand Down
// Sequence's name, 22 bytes - two of them in padding SystemConfig already
// carried, so the struct grew by 20. Measured off a host build of this header,
// and every chain re-walked with tools/check_task_stack_chains.py on both chips
// before this number moved.
//
// #504 shrank it to 932 B: DomeConfig's two floats dome_min_speed and
// dome_max_speed, saved and never read, were removed, and DomeConfig, no longer
// 4-byte aligned, went 44 -> 34 B. Measured off a host build of this header. A
// shrink only takes bytes off the frames that hold a snapshot, so no chain can
// grow past its recipe; the artoo_esp32 chains were re-walked by the slice gate.
//
// #504 then grew it to 936 B: DomeConfig's Smallest turn and Pause before
// reversing, two uint16_t, 34 -> 38 B. Measured off a host build of this
// header, and every chain re-walked with tools/check_task_stack_chains.py on
// both chips before this number moved.
//
// #544 grew it to 940 B: SystemConfig.foot_drive_protocol and
// vesc_esc2_can_id, the Flipsky Mini V6 MK5's protocol and ESC 2's CAN id. Two
// bytes, and SystemConfig had no hole left (foot_drive_member took the last),
// so it grew 556 -> 558 B and ConfigSnapshot, 4-byte aligned, by four.
// Measured off a host build of this header, and every chain re-walked with
// tools/check_task_stack_chains.py on both chips before this number moved.
//
// #547 added SystemConfig.vesc_pole_pairs: SystemConfig grew 558 -> 560 B,
// and ConfigSnapshot's own alignment padding took the two bytes, so it stayed
// at 940. Measured off a host build of this header.
//
// #579 added SystemConfig.dome_rotation_member in the one-byte hole after
// vesc_pole_pairs: SystemConfig stayed 560 B and ConfigSnapshot 940. Measured
// off a host build of this header.
//
// #578 grew it to 944 B: SystemConfig.sabertooth_baud, the Sabertooth's baud.
// One byte, and SystemConfig had no hole left (dome_rotation_member took the
// last), so it grew 560 -> 562 B and ConfigSnapshot, 4-byte aligned, by four.
// Measured off a host build of this header, and every chain re-walked with
// tools/check_task_stack_chains.py on both chips before this number moved.
//
// #607 added SystemConfig.dome_rotation_protocol in the one-byte hole #578
// left after sabertooth_baud: SystemConfig stayed 562 B and ConfigSnapshot
// 944. Measured off a host build of this header.
//
// #626 grew it to 952 B: DriveConfig's timeToSpeedMs, timeToStopMs and
// timeToFullTurnMs, Smooth Drive's three uint16_t. DriveConfig had no hole
// left (the Foot Mixer's bools took the last), so it grew 20 -> 28 B, its six
// bytes padded to eight by its 4-byte alignment. Measured off a host build of
// this header. The firmware does not build until this number moves, so every
// chain was re-walked with tools/check_task_stack_chains.py on both chips right
// after it moved, before the slice merged.
//
// #627 added DriveConfig's steeringLimitPct and responseCurvePct, two uint8_t,
// in the two bytes of padding #626 left after timeToFullTurnMs: DriveConfig
// stayed 28 B and ConfigSnapshot 952. Measured off a host build of this header.
//
// #629 added SystemConfig.vesc_max_duty_pct: SystemConfig had no hole left
// (dome_rotation_protocol took the last), so it grew 562 -> 564 B, and
// ConfigSnapshot's own two bytes of tail padding took them, so it stayed at
// 952. Measured off a host build of this header.
static_assert(sizeof(ConfigSnapshot) == 952,
              "ConfigSnapshot changed size - move this number, then walk the task stack "
              "chains with tools/check_task_stack_chains.py on both chips before merging");

// =============================================================================
// Public API
// =============================================================================

// configOpenForLoad: open the config namespace the way the boot load needs it,
// read-write. configLoad() writes its schema migrations and stamp back
// through the handle it is given; a read-only one drops every write (#484).
bool configOpenForLoad(Preferences& prefs);

// configLoad: Load NVS config into a ConfigSnapshot.
// Caller opens Preferences with begin() before calling, read-write
// (configOpenForLoad()) for a store that may need migrating.
// On schema version mismatch, fills snapshot with defaults and logs warning.
// Returns false + logs warning on schema mismatch; true on success.
bool configLoad(Preferences& prefs, ConfigSnapshot* out);

// configSave: Persist full ConfigSnapshot to NVS.
// Caller opens Preferences with begin() before calling.
// Holds no mutex and performs no robotState reads/writes. After boot it runs
// inside a Write Window, as every configSave*() writer and
// configUpdateAudioMoodMasks() do: each checks that its caller holds the config
// write lock, and logs when it does not (include/config_write_window_check.h).
// Returns false if any write fails; true on success.
void configSnapshotDefaults(ConfigSnapshot* snap);
bool configSave(Preferences& prefs, const ConfigSnapshot& snapshot);

// configLoadServoOutputs / configSaveServoOutputs: the addressed Servo Output
// rows (ADR 0041). They sit outside ConfigSnapshot and outside configLoad /
// configSave, on their own NVS keys -- see include/config_serializer.h for why
// the table is not a snapshot field.
//
// Caller opens Preferences with begin() before calling, exactly as for the
// snapshot pair above. configLoadServoOutputs fills the live table read by
// configCacheReadServoOutput(); *report says what a damaged stored row cost.
void configLoadServoOutputs(Preferences& prefs, ServoOutputRepairReport* report);
bool configSaveServoOutputs(Preferences& prefs);

// configLoadRecords: every Record (include/config_records.h) off its own NVS
// keys, straight into its live copy, on the boot path. Outside ConfigSnapshot
// for the same reason the rows above are. Caller opens Preferences with
// begin() before calling. Logs a warning for each Record a stored value this
// image cannot name cost, rather than letting it change silently.
void configLoadRecords(Preferences& prefs);

bool configSaveDrive(Preferences& prefs, const DriveConfig& config);
bool configSaveAudio(Preferences& prefs, const AudioConfig& config);
bool configSaveDome(Preferences& prefs, const DomeConfig& config);
bool configSaveSystem(Preferences& prefs, const SystemConfig& config);
bool configSaveWifi(Preferences& prefs, const WifiConfig& config);

// -----------------------------------------------------------------------------
// Store-opened saves (#424)
//
// Every full save and every system-only save goes through one of these three.
// (Device WiFi Settings and the audio saves keep their own namespace opens, so
// this module never learns the CHIRP binding keys.) Each opens the config
// namespace itself, writes in the order below, closes it, and answers saved or
// not; a namespace that will not open is a save that did not happen. What a
// caller decides is WHAT changed - which records its request said something
// about (ADR 0011, 2026-08-27 amendment) - never the order they land in or
// which handle they land through.
//
// The order is rows first, and the fixed field sets only once the rows are
// down. While both forms are stored, the fixed sets are the copy of what is
// being replaced, and a failed save has to stop the replace: a row write that
// fails leaves both stores holding the same older value, which is
// recoverable, where the other order would leave the rows stale and winning
// over a field set that already carried the new number (#286, ADR 0041).
// Nothing after a failed write is attempted.
//
// Like the caller-opened writers above, each runs inside a Write Window; the
// writers they call check the lock is held.
// -----------------------------------------------------------------------------

// The Records a full save writes after the Configuration only when the
// request said something about them. Absence is an answer for each - no
// Fitted Parts record tells the next boot nobody has answered yet, and no
// visited record tells it guided Setup was never drawn - so a save that was
// about the log level must not write one.
struct ConfigSaveExtras {
    // Bit i: save ConfigRecordId i from its live copy
    // (configRecordsStated(), include/config_records.h).
    uint32_t records = 0;
};

// The Servo Output rows and `snapshot`, in that order, then the Records named.
// The rows and the Records are written from their live copies; `snapshot` is
// expected to be the cache as it stands too, which is what every caller passes.
bool configPersist(const ConfigSnapshot& snapshot, const ConfigSaveExtras& extras);

// configPersist() of the config cache as it stands, and no extras: the save a
// runtime change to one field makes (a mode, a speed preset, the volume).
bool saveConfigToNvs();

// The system field set alone, for a change that touches nothing else (the RC
// Map, the droid's identity). The rows are not rewritten, so there is no order
// to keep.
bool configPersistSystem(const SystemConfig& system);
