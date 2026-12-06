// =============================================================================
// include/board_outputs.h
//
// The body controller's Outputs, and what the running board calls each one.
//
// An Output is called by what its board prints beside its pin - its Board
// Component Label - on every screen, in the Console's list and completion, and
// as the word typed in the Console and sent to POST /api/servo: ARM1..ARM5 on
// the Artoo PCB, GPIO 49 / GPIO 50 / GPIO 4 / GPIO 5 / GPIO 51 on the
// FireBeetle 2 (GLOSSARY.md "Output Address", "Board Component Label"; ADR 0033
// Amendment 2026-09-19). There is no protoR2-wide name for an Output and no
// split into arm and AUX kinds.
//
// ONE SOURCE PER BOARD. What a board prints lives in include/component_labels.inc
// and nowhere else; this header reads it through boardComponentLabel(), and
// GET /api/config, GET /api/servo/outputs, POST /api/servo and the Console all
// ask the same function. No second label table exists, in the firmware or in
// the browser.
//
// The ids (arm1..aux3), the component keys (enable_arm1..enable_aux3) and the
// wired ticks' form names are stored identifiers - config keys, NVS keys, the
// rows' `id`, RC tokens - and are never a name a builder reads.
//
// HEADER-ONLY and constexpr, the way include/component_registry.h reads its own
// manifest: the lookup takes the board as a parameter, so a native test asks
// what the FireBeetle 2 calls an Output from an image built for the Artoo, and
// the running image passes runningBoardName().
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "config.h"    // PA_BOARD
#include "ledc_pwm.h"  // LEDC_CH_*

namespace board_outputs_detail {
// constexpr string compare. Only ever fed manifest tokens, string literals and
// NUL-terminated request text.
constexpr bool equals(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

constexpr char foldCase(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}
}  // namespace board_outputs_detail

// The Board Variant this image is built for, spelled the way
// include/component_labels.inc names it.
constexpr const char* runningBoardName() {
#if PA_BOARD == PA_BOARD_ARTOO_ESP32
    return "artoo_esp32";
#elif PA_BOARD == PA_BOARD_FIREBEETLE2
    return "firebeetle2";
#else
#error "PA_BOARD value not recognized by board_outputs.h"
#endif
}

// The Board Component Label `board` declares for `component`, or nullptr where
// that board declares none.
constexpr const char* boardComponentLabel(const char* board, const char* component) {
#define PA_COMPONENT_LABEL(board_name, component_name, label_text)             \
    if (board_outputs_detail::equals(board, #board_name) &&                    \
        board_outputs_detail::equals(component, #component_name)) {            \
        return (label_text);                                                   \
    }
#include "component_labels.inc"
#undef PA_COMPONENT_LABEL
    return nullptr;
}

// -----------------------------------------------------------------------------
// The Outputs, in the order every surface draws them. The order is also the
// LEDC member's slot order, Marcduino's panel numbers and RC's arm/aux index
// (include/servo_backend.h boardOutputAddress() is the index <-> Output Address
// mapping), which is why the table is not sorted by anything a reader sees.
// -----------------------------------------------------------------------------
struct BoardOutput {
    const char* id;            // stored config key, its row's `id`; never shown
    const char* component;     // its key in include/component_labels.inc
    uint8_t channel;           // the LEDC channel this image drives it on
    // Whether a Light Type may go on this wire at all (ADR 0067). It is a board
    // fact, not a builder's answer: these are the lines each board's pin plan
    // reserves for a WS2812B's timing (include/config.h PIN_ARM3..5_SERVO), and
    // which of them actually carries a light is the Output's own `component`,
    // one per wire. It replaced a single aux_led_pin slot number, which was a
    // second store of the same fact and could only ever name one (#413).
    bool lightCapable;
    // The POST /api/config form name that saves it as wired - the Component
    // Toggle the Controller Console writes. Its row's `wired` reaches the same
    // check under this name (ADR 0068); every other setting of an Output is a
    // field of its row and has no form name.
    const char* enabledField;
    // The Part this Output usually carries, by its Droid Parts Catalog id, or
    // nullptr where the board has no usual one. A board fact like
    // `lightCapable`, and only a suggestion: Wiring marks it in the Part's
    // Output picker and never refuses another Part (operator, 2026-09-29 on
    // #411: "either we limit what you can define in the wiring page or give
    // recommendations" - both). ARM1/GPIO 49 is the upper utility arm and
    // ARM2/GPIO 50 the lower on both boards (docs/pin_map.md, "GPIO Assignment
    // Summary" for each board). It records nothing: which Part a wire moves is
    // still the row's answer once a builder says so (include/ledc_pwm.h).
    const char* suggestedPart;
};

inline constexpr BoardOutput BOARD_OUTPUTS[] = {
    {"arm1", "enable_arm1", LEDC_CH_ARM1, false, "enableArm1", "utilUp"},
    {"arm2", "enable_arm2", LEDC_CH_ARM2, false, "enableArm2", "utilLo"},
    {"aux1", "enable_aux1", LEDC_CH_AUX1, true, "enableAux1", nullptr},
    {"aux2", "enable_aux2", LEDC_CH_AUX2, true, "enableAux2", nullptr},
    {"aux3", "enable_aux3", LEDC_CH_AUX3, true, "enableAux3", nullptr},
};

inline constexpr size_t BOARD_OUTPUT_COUNT = sizeof(BOARD_OUTPUTS) / sizeof(BOARD_OUTPUTS[0]);

namespace board_outputs_detail {
constexpr size_t length(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

constexpr size_t countLightCapable() {
    size_t n = 0;
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (output.lightCapable) ++n;
    }
    return n;
}

constexpr size_t longestId() {
    size_t longest = 0;
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        const size_t len = length(output.id);
        if (len > longest) longest = len;
    }
    return longest;
}
}  // namespace board_outputs_detail

// How many of this board's Outputs a light may go on, and the longest stored id
// among them. Both are here so a caller sizing a buffer for "every lit wire"
// bounds it by what can actually be lit rather than by the whole table, and so
// that adding an Output re-derives the bound instead of silently outgrowing it
// (#413: the status frame is built on the WebEvents task's stack, where a
// loose bound is a real cost).
inline constexpr size_t BOARD_OUTPUT_LIGHT_CAPABLE_COUNT =
    board_outputs_detail::countLightCapable();
inline constexpr size_t BOARD_OUTPUT_ID_MAX_LEN = board_outputs_detail::longestId();

// What `board` prints beside `output`. Never nullptr for a board that builds:
// the static_asserts below refuse a board with an unlabelled Output.
constexpr const char* boardOutputLabel(const char* board, const BoardOutput& output) {
    return boardComponentLabel(board, output.component);
}

inline const char* boardOutputLabel(const BoardOutput& output) {
    return boardOutputLabel(runningBoardName(), output);
}

// Whether a typed word names the Output labelled `label`: the board's own word,
// matched without regard to case or spaces, so "gpio49", "GPIO 49" and
// "Gpio 49" all name the FireBeetle 2's GPIO 49, and "arm3" names ARM3.
constexpr bool boardOutputWordMatches(const char* typed, const char* label) {
    if (typed == nullptr || label == nullptr) {
        return false;
    }
    for (;;) {
        while (*typed == ' ') ++typed;
        while (*label == ' ') ++label;
        if (*typed == '\0' || *label == '\0') {
            return *typed == *label;
        }
        if (board_outputs_detail::foldCase(*typed) != board_outputs_detail::foldCase(*label)) {
            return false;
        }
        ++typed;
        ++label;
    }
}

// The Output `word` names on `board`, or nullptr when it names none of them -
// including every old protoR2-wide word (aux1..aux3 on the Artoo, all of
// arm1..aux3 on the FireBeetle 2), which is not an alias of anything (ADR 0033
// Amendment 2026-09-19).
constexpr const BoardOutput* boardOutputForWord(const char* board, const char* word) {
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (boardOutputWordMatches(word, boardOutputLabel(board, output))) {
            return &output;
        }
    }
    return nullptr;
}

inline const BoardOutput* boardOutputForWord(const char* word) {
    return boardOutputForWord(runningBoardName(), word);
}

// The Output driven on this LEDC channel, or nullptr (the dome ESC's channel is
// not an Output).
constexpr const BoardOutput* boardOutputOnChannel(uint8_t channel) {
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (output.channel == channel) {
            return &output;
        }
    }
    return nullptr;
}

// The Output whose wired tick the POST /api/config form name `form` names
// (its `enabledField`, enableArm1..enableAux3), or nullptr. A tick follows the
// Parts on its Output and no door writes it on its own (GLOSSARY.md "Wiring",
// #411), so configApply() refuses a form that names one.
constexpr const BoardOutput* boardOutputByEnabledField(const char* form) {
    if (form == nullptr) {
        return nullptr;
    }
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (board_outputs_detail::equals(output.enabledField, form)) {
            return &output;
        }
    }
    return nullptr;
}

// The Output stored under `id` (arm1..aux3), or nullptr.
constexpr const BoardOutput* boardOutputById(const char* id) {
    if (id == nullptr) {
        return nullptr;
    }
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (board_outputs_detail::equals(output.id, id)) {
            return &output;
        }
    }
    return nullptr;
}

// A registry row about one Output names it `{output}` rather than by a name,
// because the registry is one file for every board and the name is the board's
// (docs/action-registry.yaml header, `output:`). This writes `text` (textLen
// bytes, not necessarily terminated) into `out` with every `{output}` replaced
// by the running board's label for the Output stored under `outputId`, and
// returns the length the whole composed text needs, as snprintf does, so a
// caller can tell a clamp. `out` is always terminated. With no `outputId`, or
// no placeholder in the text, it is a plain copy.
inline size_t boardOutputComposeText(const char* text, size_t textLen, const char* outputId,
                                     char* out, size_t outSize) {
    static const char kPlaceholder[] = "{output}";
    const size_t placeholderLen = sizeof(kPlaceholder) - 1;
    const BoardOutput* output = boardOutputById(outputId);
    const char* label = output != nullptr ? boardOutputLabel(*output) : "";
    const size_t labelLen = strlen(label);

    size_t needed = 0;
    size_t written = 0;
    size_t i = 0;
    while (text != nullptr && i < textLen) {
        const char* piece = text + i;
        size_t pieceLen = 1;
        if (output != nullptr && textLen - i >= placeholderLen &&
            memcmp(text + i, kPlaceholder, placeholderLen) == 0) {
            piece = label;
            pieceLen = labelLen;
            i += placeholderLen;
        } else {
            ++i;
        }
        for (size_t k = 0; k < pieceLen; ++k) {
            if (written + 1 < outSize) {
                out[written++] = piece[k];
            }
        }
        needed += pieceLen;
    }
    if (out != nullptr && outSize > 0) {
        out[written] = '\0';
    }
    return needed;
}

// `board`'s words for its Outputs, in table order, joined by `separator` into
// `out` - what a refusal names so the builder sees what the board takes.
// Returns false when `out` is too small, leaving it cut short but terminated.
inline bool boardOutputWordList(const char* board, const char* separator, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    out[0] = '\0';
    size_t used = 0;
    for (size_t i = 0; i < BOARD_OUTPUT_COUNT; ++i) {
        const int wrote = snprintf(out + used, outSize - used, "%s%s", i == 0 ? "" : separator,
                                   boardOutputLabel(board, BOARD_OUTPUTS[i]));
        if (wrote < 0 || (size_t)wrote >= outSize - used) {
            return false;
        }
        used += (size_t)wrote;
    }
    return true;
}

inline bool boardOutputWordList(const char* separator, char* out, size_t outSize) {
    return boardOutputWordList(runningBoardName(), separator, out, outSize);
}

// -----------------------------------------------------------------------------
// Every board declares a label for each of its Outputs, and no two of one
// board's labels are the same word once case and spaces are set aside - either
// would leave an Output nobody can name, on screen or in a typed command.
// Checked for every board, whichever one this image is for.
// -----------------------------------------------------------------------------
namespace board_outputs_detail {
constexpr bool everyOutputLabelled(const char* board) {
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        const char* label = boardOutputLabel(board, output);
        if (label == nullptr || label[0] == '\0') {
            return false;
        }
    }
    return true;
}

constexpr bool everyOutputWordDistinct(const char* board) {
    for (size_t i = 0; i < BOARD_OUTPUT_COUNT; ++i) {
        for (size_t j = i + 1; j < BOARD_OUTPUT_COUNT; ++j) {
            if (boardOutputWordMatches(boardOutputLabel(board, BOARD_OUTPUTS[i]),
                                       boardOutputLabel(board, BOARD_OUTPUTS[j]))) {
                return false;
            }
        }
    }
    return true;
}
}  // namespace board_outputs_detail

// Every Output sits on a servo or Dome ESC channel, never past LEDC_CH_MAX: the
// foot channels above it (LEDC_CH_FOOT_LEFT/RIGHT, include/ledc_pwm.h) carry a
// Flipsky Mini V6 MK5's pulses, and no servo address may reach them (#543).
namespace board_outputs_detail {
constexpr bool everyOutputBelowFootChannels() {
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        if (output.channel >= LEDC_CH_MAX) {
            return false;
        }
    }
    return true;
}
}  // namespace board_outputs_detail
static_assert(board_outputs_detail::everyOutputBelowFootChannels(),
              "a BOARD_OUTPUTS row sits on LEDC_CH_MAX or above, where the foot channels are");

static_assert(board_outputs_detail::everyOutputLabelled("artoo_esp32"),
              "include/component_labels.inc: artoo_esp32 leaves an Output unlabelled");
static_assert(board_outputs_detail::everyOutputLabelled("firebeetle2"),
              "include/component_labels.inc: firebeetle2 leaves an Output unlabelled");
static_assert(board_outputs_detail::everyOutputWordDistinct("artoo_esp32"),
              "include/component_labels.inc: two artoo_esp32 Outputs share a word");
static_assert(board_outputs_detail::everyOutputWordDistinct("firebeetle2"),
              "include/component_labels.inc: two firebeetle2 Outputs share a word");
