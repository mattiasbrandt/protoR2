// =============================================================================
// include/image_identity.h
//
// Which firmware an image file is, read from its own bytes: protoR2 (the Body
// Controller), protoR2astropixels (the Dome Controller, ADR 0072), or unknown.
// Pure, so the dome's upload, the body's upload, the host tools and the tests
// all read it by one rule; data/update_flow.js and tools/check_image_identity.py
// carry the same rule for the browser and the OTA push.
//
// Each firmware puts one marker in its image (PA_IMAGE_MARKER_DEFINE below):
//
//     "PA-FW:" <firmware name> NUL <PA_FIRMWARE_VERSION> NUL, zero-padded
//
// The app description ESP-IDF writes into every image cannot tell the two
// apart: its project_name is the checkout's folder name, the same for every
// env built there, and its version is the framework libs' git describe, always
// -dirty (tools/extract_version.py). So the version a page shows comes from the
// marker, never from the app description.
//
// Where the marker sits: an app image starts with the 24-byte image header and
// the first segment's 8-byte header, then the 256-byte esp_app_desc_t
// (.rodata_desc), and ESP-IDF's linker script puts .rodata_custom_desc second,
// straight after it (sections.ld, "Custom app version info"). So the marker is
// at a fixed offset inside the first chunk an upload delivers.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "version_stamp.h"

enum class ImageFirmware : uint8_t { kUnknown, kProtor2, kProtor2Astropixels };

// The word each firmware is named by, in the marker, in GET /api/identity's
// `firmware` and in an upload refusal's `is`.
inline const char* imageFirmwareName(ImageFirmware firmware) {
    switch (firmware) {
        case ImageFirmware::kProtor2:
            return "protor2";
        case ImageFirmware::kProtor2Astropixels:
            return "protor2astropixels";
        case ImageFirmware::kUnknown:
        default:
            return "unknown";
    }
}

constexpr uint8_t kImageMagic = 0xE9;             // esp_image_header_t.magic
constexpr uint32_t kImageAppDescMagic = 0xABCD5432;  // esp_app_desc_t.magic_word
constexpr size_t kImageAppDescOffset = 24 + 8;    // image header + first segment header
constexpr size_t kImageAppDescBytes = 256;        // sizeof(esp_app_desc_t)
constexpr size_t kImageMarkerOffset = kImageAppDescOffset + kImageAppDescBytes;

constexpr char kImageMarkerTag[] = "PA-FW:";
constexpr size_t kImageMarkerTagLength = sizeof(kImageMarkerTag) - 1;
// Room for the tag, the longer name and its NUL, and the longest version the
// version scheme composes with its NUL (include/version_stamp.h).
constexpr size_t kImageMarkerBytes =
    kImageMarkerTagLength + sizeof("protor2astropixels") + STATUS_VERSION_STAMP_MAX;

// The bytes of an image the reader needs: everything up to the marker's end.
constexpr size_t kImageIdentityPrefixBytes = kImageMarkerOffset + kImageMarkerBytes;

#ifdef FILE_CHUNK_SIZE
// The upload handlers decide at the first chunk, which the multipart parser
// delivers FILE_CHUNK_SIZE bytes at a time (or the whole file, if shorter).
static_assert(kImageIdentityPrefixBytes <= FILE_CHUNK_SIZE,
              "the marker must sit inside an upload's first chunk");
#endif

struct ImageMarker {
    char text[kImageMarkerBytes];
};

// What the reader found. version points into the bytes read (so it lives as
// long as they do) and is "" when the firmware is unknown.
struct ImageIdentity {
    ImageFirmware firmware;
    const char* version;
};

// A version character the marker takes: printable, no space, and neither `"`
// nor `\`, since the version is written into JSON (/api/status) unescaped.
constexpr bool imageVersionCharOk(char c) {
    return c > ' ' && c <= '~' && c != '"' && c != '\\';
}

constexpr bool imageVersionOk(const char* s) {
    return *s == '\0' || (imageVersionCharOk(*s) && imageVersionOk(s + 1));
}

// Reads a marker's bytes: the tag, a name this project knows, and a version of
// imageVersionCharOk() characters, each ended by a NUL inside the marker.
inline ImageIdentity imageMarkerRead(const char* marker, size_t length) {
    const ImageIdentity unknown = {ImageFirmware::kUnknown, ""};
    if (marker == nullptr || length < kImageMarkerBytes ||
        memcmp(marker, kImageMarkerTag, kImageMarkerTagLength) != 0) {
        return unknown;
    }
    const char* name = marker + kImageMarkerTagLength;
    const char* end = marker + kImageMarkerBytes;
    const char* nameEnd = static_cast<const char*>(memchr(name, '\0', (size_t)(end - name)));
    if (nameEnd == nullptr) {
        return unknown;
    }
    ImageFirmware firmware = ImageFirmware::kUnknown;
    if (strcmp(name, imageFirmwareName(ImageFirmware::kProtor2)) == 0) {
        firmware = ImageFirmware::kProtor2;
    } else if (strcmp(name, imageFirmwareName(ImageFirmware::kProtor2Astropixels)) == 0) {
        firmware = ImageFirmware::kProtor2Astropixels;
    }
    const char* version = nameEnd + 1;
    const char* versionEnd =
        static_cast<const char*>(memchr(version, '\0', (size_t)(end - version)));
    if (firmware == ImageFirmware::kUnknown || versionEnd == nullptr || versionEnd == version) {
        return unknown;
    }
    for (const char* c = version; c < versionEnd; c++) {
        if (!imageVersionCharOk(*c)) {
            return unknown;
        }
    }
    return ImageIdentity{firmware, version};
}

// Reads an image's first `length` bytes. Anything shorter than
// kImageIdentityPrefixBytes, not an ESP32 app image, or an app image without a
// marker (AstroPixelsPlus, or a build from before the marker) is unknown.
inline ImageIdentity imageIdentityRead(const uint8_t* data, size_t length) {
    const ImageIdentity unknown = {ImageFirmware::kUnknown, ""};
    if (data == nullptr || length < kImageIdentityPrefixBytes || data[0] != kImageMagic) {
        return unknown;
    }
    const uint8_t* desc = data + kImageAppDescOffset;
    const uint32_t descMagic = (uint32_t)desc[0] | ((uint32_t)desc[1] << 8) |
                               ((uint32_t)desc[2] << 16) | ((uint32_t)desc[3] << 24);
    if (descMagic != kImageAppDescMagic) {
        return unknown;
    }
    return imageMarkerRead(reinterpret_cast<const char*>(data + kImageMarkerOffset),
                           kImageMarkerBytes);
}

// The firmware's own marker, defined once per firmware with
// PA_IMAGE_MARKER_DEFINE. Code that reads it (the upload handler asks it which
// firmware it is running in) is also what keeps it in the image: the linker
// script lists .rodata_custom_desc without KEEP, so an unreferenced marker
// would be dropped by section garbage collection.
extern const ImageMarker kImageMarker;

// Defines kImageMarker for the firmware named `name`, with this build's
// PA_FIRMWARE_VERSION. A version too long for the marker, or holding a
// character the readers refuse, fails the build rather than being cut.
#define PA_IMAGE_MARKER_DEFINE(name)                                                   \
    static_assert(sizeof("PA-FW:" name "\0" PA_FIRMWARE_VERSION) <= kImageMarkerBytes, \
                  "the version does not fit the image marker");                        \
    static_assert(imageVersionOk(PA_FIRMWARE_VERSION),                                 \
                  "the version holds a character the image marker refuses");           \
    extern const ImageMarker kImageMarker                                              \
        __attribute__((section(".rodata_custom_desc"), used)) = {                      \
            "PA-FW:" name "\0" PA_FIRMWARE_VERSION}
