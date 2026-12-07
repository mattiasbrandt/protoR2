// =============================================================================
// src/web/api_identity_serializers.cpp
//
// Pure JSON serialization helpers for the identity endpoints: the compile-time
// Feature Availability manifest, and the Component Registry lineup.
// No Arduino, no FreeRTOS, no hardware dependencies - testable in native env.
// =============================================================================

#include "api_identity.h"

#include "board_lane_wire.h"  // kBoardLaneWire_<lane>, joined to each lane below
#include "component_registry.h"
#include "config.h"
#include "seq_store_util.h"  // SEQ_STORE_CAP, SEQ_FILE_MAX_BYTES
#include "web_json_slice_writer.h"

#include <cstdarg>
#include <cstdio>

namespace {

class IdentityJsonWriter {
public:
    IdentityJsonWriter(char* buffer, size_t capacity)
        : buffer_(buffer), capacity_(capacity), length_(0), valid_(buffer != nullptr && capacity > 0) {
        if (valid_) {
            buffer_[0] = '\0';
        }
    }

    void append(const char* format, ...) {
        if (!valid_) {
            return;
        }
        va_list args;
        va_start(args, format);
        const int written = vsnprintf(buffer_ + length_, capacity_ - length_, format, args);
        va_end(args);
        if (written < 0 || static_cast<size_t>(written) >= capacity_ - length_) {
            valid_ = false;
            buffer_[capacity_ - 1] = '\0';
            return;
        }
        length_ += static_cast<size_t>(written);
    }

    bool valid() const { return valid_; }

private:
    char* buffer_;
    size_t capacity_;
    size_t length_;
    bool valid_;
};

// One Board Lane: where it is routed, then the wire contract spoken on it when
// the lane fixes one (include/board_lane_wire.h). A lane whose contract is a
// Component Member's reports its pins alone, so the object only ever grows.
void appendBoardLane(IdentityJsonWriter& writer, bool first, const char* name, unsigned uart,
                     unsigned tx, unsigned rx, const BoardLaneWire& wire) {
    writer.append("%s\"%s\":{\"uart\":%u,\"tx\":%u,\"rx\":%u", first ? "" : ",", name, uart, tx,
                  rx);
    if (wire.protocol != nullptr) {
        writer.append(",\"baud\":%lu,\"protocol\":\"%s\"", (unsigned long)wire.baud, wire.protocol);
    }
    writer.append("}");
}

constexpr const char* boardVariantId() {
#if PA_BOARD == PA_BOARD_ARTOO_ESP32
    return "artoo_esp32";
#elif PA_BOARD == PA_BOARD_FIREBEETLE2
    return "firebeetle2";
#else
    #error "PA_BOARD value not recognized by identity serializer"
#endif
}

}  // namespace

bool formatIdentityJson(char* buf, size_t bufSize, const char* droidName, bool mdnsUseName) {
    if (buf == nullptr || bufSize == 0 || droidName == nullptr) {
        return false;
    }

    IdentityJsonWriter writer(buf, bufSize);
    // learned_sequence_cap is the board's Learned Sequence save cap (ADR 0065,
    // amended 2026-09-25), reported here because it is a board fact beside
    // `board`, and the shell already fetches this payload once for every page.
    // The Sequences page reads it rather than keeping a number of its own.
    // learned_sequence_max_bytes is the per-file cap beside it (12 KB on the
    // artoo-esp32, 24 KB on firebeetle2): the byte count POST /api/seq refuses
    // above, which the Rehearsal's size figure measures a sequence against
    // (#287 specific 9, #439).
    writer.append("{\"droidName\":\"%s\",\"mdnsUseName\":%s,\"board\":\"%s\","
                  "\"learned_sequence_cap\":%u,\"learned_sequence_max_bytes\":%u,"
                  "\"board_capabilities\":{",
                  droidName, mdnsUseName ? "true" : "false", boardVariantId(),
                  (unsigned)SEQ_STORE_CAP, (unsigned)SEQ_FILE_MAX_BYTES);

    bool first = true;
#define PA_BOARD_CAPABILITY(name)                                                \
    writer.append("%s\"%s\":%s", first ? "" : ",", #name, (name) ? "true" : "false"); \
    first = false;
#include "board_capabilities.inc"
#undef PA_BOARD_CAPABILITY

    // Board Lanes sit beside the Gates deliberately (GLOSSARY.md "Board Lane"):
    // a Gate answers whether the board can support something, a Lane answers
    // where it is routed, and an operator surface needs both from one payload
    // rather than keeping its own copy of one board's wiring.
    writer.append("},\"board_lanes\":{");
    first = true;
#define PA_BOARD_LANE(name, uart_port, tx_pin, rx_pin)                                   \
    appendBoardLane(writer, first, #name, (unsigned)(uart_port), (unsigned)(tx_pin),     \
                    (unsigned)(rx_pin), kBoardLaneWire_##name);                          \
    first = false;
#include "board_lanes.inc"
#undef PA_BOARD_LANE

    writer.append("},\"build_flags\":{");
    first = true;
#define PA_BUILD_FLAG(name)                                                      \
    writer.append("%s\"%s\":%s", first ? "" : ",", #name, (name) ? "true" : "false"); \
    first = false;
#include "build_flags.inc"
#undef PA_BUILD_FLAG
    writer.append("}}");
    return writer.valid();
}

// -----------------------------------------------------------------------------
// The Component Registry payload (ADR 0042 as amended 2026-09-09).
//
// Identity is the runtime source of the lineup. Every row travels, including a
// part nothing drives, carrying its own operator-visible name -- because
// `make ota` and `make uploadfs` are separate steps, so a controller whose
// firmware is newer than its web assets would otherwise report a part id with
// no name to put in front of a builder.
//
// It gets its own route rather than a key in GET /api/identity: that payload is
// bounded at IDENTITY_JSON_MAX_BYTES (704 B) with a few dozen bytes spare, and
// the lineup is roughly 3 KB. Written by offset through JsonSliceWriter for the
// same reason GET /api/actions is, so no backend holds the body whole.
// -----------------------------------------------------------------------------

namespace {

// Snapshot of each family's active Component Member, pinned before the send
// starts. sendChunked() re-walks the whole body once per chunk, so a producer
// reads file-scope state rather than a live source mid-body
// (include/web_json_slice_writer.h). Indexed by ComponentCategoryId; 0 means
// "this family has no active member", which is no row's value.
uint8_t s_activeMembers[COMPONENT_CATEGORY_COUNT] = {};

const char* componentStatusToken(ComponentStatus status) {
    return status == COMPONENT_STATUS_SUPPORTED ? "supported" : "roadmap";
}

void appendCategoryJson(JsonSliceWriter& writer, const ComponentCategoryEntry& category) {
    char number[8];

    writer.append("{\"id\":");
    writer.appendJsonString(category.token);
    writer.append(",\"name\":");
    writer.appendJsonString(category.name);

    // How many members of this family the image can actually drive. More than
    // one is exactly the condition under which a Component Member setting
    // exists, so a picker reads this rather than deciding for itself.
    std::snprintf(number, sizeof(number), "%u",
                  (unsigned)componentCategorySelectableCount(category.id));
    writer.append(",\"selectable\":");
    writer.append(number);

    writer.append(",\"member_key\":");
    const char* memberKey = componentCategoryMemberKey(category);
    if (memberKey != nullptr) {
        writer.appendJsonString(memberKey);
    } else {
        writer.append("null");
    }

    // The member actually running since the last boot. null where the family
    // has no member setting, and null is a different answer from a member id:
    // one says there is nothing to choose, the other says what was chosen.
    const ComponentPartEntry* active = componentPartByValue(s_activeMembers[category.id]);
    writer.append(",\"active_member\":");
    if (active != nullptr && active->category == category.id) {
        writer.appendJsonString(active->id);
    } else {
        writer.append("null");
    }
    writer.append('}');
}

void appendPartJson(JsonSliceWriter& writer, const ComponentPartEntry& part) {
    char number[8];

    writer.append("{\"id\":");
    writer.appendJsonString(part.id);

    std::snprintf(number, sizeof(number), "%u", (unsigned)part.value);
    writer.append(",\"value\":");
    writer.append(number);

    writer.append(",\"name\":");
    writer.appendJsonString(part.name);
    writer.append(",\"category\":");
    writer.appendJsonString(componentCategory(part.category)->token);
    writer.append(",\"protocol\":");
    writer.appendJsonString(part.protocol);
    writer.append(",\"status\":");
    writer.appendJsonString(componentStatusToken(part.status));

    // Whether the product has run on a real droid: a project fact like
    // `status`, and evidence about it rather than a softer value of it
    // (GLOSSARY.md "Confirmed on a Droid", #455). Always present, so a browser
    // can tell "not yet" from a controller too old to say.
    writer.append(",\"confirmed_on_droid\":");
    writer.append(part.confirmedOnDroid ? "true" : "false");

    std::snprintf(number, sizeof(number), "%u", (unsigned)part.capabilities);
    writer.append(",\"capabilities\":");
    writer.append(number);

    // Whether this image carries a driver for it, which is a controller fact
    // and not the project fact `status` reports. A supported part that is not
    // included is the honest answer a builder gets when their module is not in
    // the image for their board.
    writer.append(",\"included\":");
    writer.append(part.included ? "true" : "false");

    // The Board Capability Gate this part requires, or null for universal --
    // the same meaning the action registry gives a null board_capability.
    writer.append(",\"board_capability\":");
    if (part.gate != nullptr) {
        writer.appendJsonString(part.gate);
    } else {
        writer.append("null");
    }
    writer.append('}');
}

}  // namespace

void componentRegistryJsonPinActiveMember(ComponentCategoryId category, uint8_t memberValue) {
    if ((size_t)category < COMPONENT_CATEGORY_COUNT) {
        s_activeMembers[category] = memberValue;
    }
}

size_t fillComponentRegistryJson(uint8_t* output, size_t capacity, size_t offset) {
    JsonSliceWriter writer(output, capacity, offset);

    writer.append("{\"categories\":[");
    for (size_t i = 0; i < COMPONENT_CATEGORY_TABLE_SIZE; ++i) {
        if (i > 0) {
            writer.append(',');
        }
        appendCategoryJson(writer, COMPONENT_CATEGORIES[i]);
    }

    writer.append("],\"parts\":[");
    for (size_t i = 0; i < COMPONENT_PART_COUNT; ++i) {
        if (i > 0) {
            writer.append(',');
        }
        appendPartJson(writer, COMPONENT_PARTS[i]);
    }
    writer.append("]}");
    return writer.written();
}
