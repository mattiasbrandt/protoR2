// =============================================================================
// include/dome_link_lines.h
//
// The one definition of the protoR2link lines with fields (ADR 0072 point 16),
// compiled into both firmwares: a writer and a reader for each. No firmware
// writes or parses such a line by hand, and a later line with fields is added
// here, with its row in test_dome_link_lines.
//
//   #APHB,fw=<fw>,v=<version>,w=<wifi>,ip=<a.b.c.d>   dome to body, the heartbeat
//   #PAID,ip=<a.b.c.d>,host=<name>                    body to dome, slip ring only
//   #PAWF,<i>,<n>,s|p,<hex> and #PAWF,<n>,<n>,end,<crc32 hex>
//                                                     body to dome, the WiFi share,
//                                                     slip ring only
//   #APWF,ok or #APWF,bad                             dome to body, the share's answer
//
// #PAWF and #APWF carry their fields by place, not as key=value: the share's
// bytes are hex, so any byte of a network name survives.
//
// A line is at most kDomeLinkLineMax characters before its CR: the dome's
// readers and the body's 64-byte receive buffer both hold that. Other fields
// follow the head as ,key=value; a reader takes them in any order and ignores a key it
// does not know, so a later firmware can add one. A value holds no ',' and no
// line end.
//
// The bare heartbeat, #APHB with no field, is the one AstroPixelsPlus sends. It
// reads here as a heartbeat with every field empty.
//
// Which firmware a heartbeat's fw names is not decided here: this file only
// carries the word. The body's dome peer module is the one reader of it.
//
// Pure: no Arduino, no ESP-IDF, no config.h. Addresses are IPv4 packed as
// a << 24 | b << 16 | c << 8 | d; 0 is none.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// Characters in a link line, without its CR.
constexpr size_t kDomeLinkLineMax = 63;

constexpr char kDomeLinkHeadApHb[] = "#APHB";  // dome to body: the heartbeat
constexpr char kDomeLinkHeadPaHb[] = "#PAHB";  // body to dome: the heartbeat
constexpr char kDomeLinkHeadPaId[] = "#PAID";  // body to dome: its address and name
constexpr char kDomeLinkHeadPaWf[] = "#PAWF";  // body to dome: the WiFi share
constexpr char kDomeLinkHeadApWf[] = "#APWF";  // dome to body: the share's answer
constexpr char kDomeLinkHeadApSt[] = "#APST";  // dome to body: stopped at the dome

// The body-to-dome link lines only the body's link task writes. The dome takes
// every line on the slip ring as the body's own, so a line with one of these
// heads that anyone else could put on the slip ring - a host on the LAN through
// POST /api/dome/cmd, a saved sequence's raw step, an RC action - would let that
// sender speak as the linked body. Later slices add their heads here.
constexpr const char* const kDomeLinkBodyLineHeads[] = {kDomeLinkHeadPaHb, kDomeLinkHeadPaId, kDomeLinkHeadPaWf};

// The fw word protoR2astropixels sends.
constexpr char kDomeLinkFwProtoR2Astropixels[] = "p2a";

constexpr size_t kDomeLinkFwMax = 8;
// A longer version is cut to this on the line.
constexpr size_t kDomeLinkVersionMax = 20;
// The body's mDNS name: at most a droid name (DROID_NAME_MAX_LEN, 32).
constexpr size_t kDomeLinkHostMax = 32;
constexpr size_t kDomeLinkIpTextMax = 16;

// The heartbeat's w: how the dome's WiFi is.
enum class DomeLinkWifi : uint8_t {
    kUnknown,   // no w, or a word this reader does not know
    kOk,        // joined, or joining with no failure yet
    kAuth,      // wrong password
    kNotFound,  // network not found
    kNoIp,      // joined, but no address within 15 s
    kErr,       // another join failure
    kAp,        // hosting its own network
    kRecovery,  // hosting its own network after the recovery gesture
};

// Indexed by DomeLinkWifi.
constexpr const char* const kDomeLinkWifiWords[] = {"", "ok", "auth", "nf", "noip", "err", "ap", "rec"};
static_assert(sizeof(kDomeLinkWifiWords) / sizeof(kDomeLinkWifiWords[0]) == (size_t)DomeLinkWifi::kRecovery + 1,
              "every DomeLinkWifi has its word");

inline const char* domeLinkWifiWord(DomeLinkWifi wifi) {
    const size_t i = (size_t)wifi;
    return i < sizeof(kDomeLinkWifiWords) / sizeof(kDomeLinkWifiWords[0]) ? kDomeLinkWifiWords[i] : "";
}

struct DomeLinkApHb {
    char fw[kDomeLinkFwMax + 1];
    char version[kDomeLinkVersionMax + 1];
    DomeLinkWifi wifi;
    uint32_t ip;
};

struct DomeLinkPaId {
    uint32_t ip;
    char host[kDomeLinkHostMax + 1];  // letters, digits and '-' only; "" when none was sent
};

// True when line's head - the text up to its first ',' or its end - is head.
// "#APSLX" is not "#APSL", and "#PAID,ip=..." is "#PAID".
inline bool domeLinkHeadIs(const char* line, const char* head) {
    if (line == nullptr || head == nullptr) {
        return false;
    }
    const size_t n = strlen(head);
    return strncmp(line, head, n) == 0 && (line[n] == '\0' || line[n] == ',');
}

// Whether domeQueueTx() refuses line: a line whose whole head is one of the
// body's own link lines, one with a control character inside it, so no
// second line hides behind the first, or one whose first byte is outside
// printable ASCII. The dome's slip-ring reader drops such bytes before a
// line's first printable one (astropixels/src/link/line_reader.h), so
// "\xFF#PAID,..." reaches its line table as #PAID: the two rules describe one
// wire. Only the first byte: UTF-8 later in a logic text still goes out. Only
// the body's link task writes its own link lines, past that queue.
inline bool domeLinkQueueRefuses(const char* line) {
    if (line == nullptr) {
        return true;
    }
    const unsigned char first = (unsigned char)line[0];
    if (first != '\0' && (first < 0x20 || first > 0x7E)) {
        return true;
    }
    for (const char* head : kDomeLinkBodyLineHeads) {
        if (domeLinkHeadIs(line, head)) {
            return true;
        }
    }
    for (const char* p = line; *p != '\0'; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == 0x7F) {
            return true;
        }
    }
    return false;
}

// --- Pieces the readers and writers share --------------------------------------

// An address in this file's packing, from its four numbers: what an
// IPAddress's ip[0]..ip[3] give, on either firmware.
inline uint32_t domeLinkIpPack(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (uint32_t)a << 24 | (uint32_t)b << 16 | (uint32_t)c << 8 | (uint32_t)d;
}

inline size_t domeLinkIpFormat(uint32_t ip, char* out, size_t outSize) {
    const int written = snprintf(out, outSize, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 0xFF),
                                 (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
    return written > 0 && (size_t)written < outSize ? (size_t)written : 0;
}

// Exactly four dotted numbers of 0 to 255, in the first len characters of
// text. 0.0.0.0 is none, and does not read.
inline bool domeLinkIpParse(const char* text, size_t len, uint32_t* out) {
    uint32_t ip = 0;
    size_t i = 0;
    for (int part = 0; part < 4; part++) {
        if (part > 0) {
            if (i >= len || text[i] != '.') {
                return false;
            }
            i++;
        }
        unsigned value = 0;
        size_t digits = 0;
        while (i < len && text[i] >= '0' && text[i] <= '9' && digits < 3) {
            value = value * 10 + (unsigned)(text[i] - '0');
            i++;
            digits++;
        }
        if (digits == 0 || value > 255) {
            return false;
        }
        ip = ip << 8 | value;
    }
    if (i != len || ip == 0) {
        return false;
    }
    *out = ip;
    return true;
}

inline bool domeLinkHostCharOk(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

// A value fit for a field: no separator, no line end, printable ASCII.
inline bool domeLinkValueCharOk(char c) {
    return c > ' ' && c <= '~' && c != ',' && c != '=';
}

// Walks the fields after head. For each ,key=value calls take(key, keyLen,
// value, valueLen, ctx), which returns false to refuse the line. False when
// the line is not head's, or a field has no '='.
using DomeLinkFieldTaker = bool (*)(const char* key, size_t keyLen, const char* value, size_t valueLen, void* ctx);

inline bool domeLinkReadFields(const char* line, const char* head, DomeLinkFieldTaker take, void* ctx) {
    if (!domeLinkHeadIs(line, head)) {
        return false;
    }
    const char* p = line + strlen(head);
    while (*p == ',') {
        p++;
        const char* key = p;
        while (*p != '\0' && *p != ',' && *p != '=') {
            p++;
        }
        if (*p != '=' || p == key) {
            return false;
        }
        const size_t keyLen = (size_t)(p - key);
        p++;
        const char* value = p;
        while (*p != '\0' && *p != ',') {
            p++;
        }
        if (!take(key, keyLen, value, (size_t)(p - value), ctx)) {
            return false;
        }
    }
    return *p == '\0';
}

inline bool domeLinkKeyIs(const char* key, size_t keyLen, const char* name) {
    return strlen(name) == keyLen && strncmp(key, name, keyLen) == 0;
}

// --- #APHB ---------------------------------------------------------------------

// Writes the heartbeat: fw, then v, then w, then ip, which is left out when ip
// is 0. An empty fw or version is left out too. The version is cut to
// kDomeLinkVersionMax, and at the first character no field may hold. Returns
// the length, or 0 when out is too small.
inline size_t domeLinkWriteApHb(char* out, size_t outSize, const char* fw, const char* version, DomeLinkWifi wifi,
                                uint32_t ip) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    size_t versionLen = 0;
    if (version != nullptr) {
        while (versionLen < kDomeLinkVersionMax && version[versionLen] != '\0' &&
               domeLinkValueCharOk(version[versionLen])) {
            versionLen++;
        }
    }
    char ipText[kDomeLinkIpTextMax] = {};
    if (ip != 0) {
        domeLinkIpFormat(ip, ipText, sizeof(ipText));
    }
    const char* wifiWord = domeLinkWifiWord(wifi);
    const bool haveFw = fw != nullptr && fw[0] != '\0';
    const int written =
        snprintf(out, outSize, "%s%s%.*s%s%.*s%s%s%s%s", kDomeLinkHeadApHb, haveFw ? ",fw=" : "",
                 (int)(haveFw ? strnlen(fw, kDomeLinkFwMax) : 0), haveFw ? fw : "", versionLen > 0 ? ",v=" : "",
                 (int)versionLen, versionLen > 0 ? version : "", wifiWord[0] != '\0' ? ",w=" : "", wifiWord,
                 ip != 0 ? ",ip=" : "", ipText);
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written;
}

inline bool domeLinkTakeApHbField(const char* key, size_t keyLen, const char* value, size_t valueLen, void* ctx) {
    DomeLinkApHb* hb = static_cast<DomeLinkApHb*>(ctx);
    if (domeLinkKeyIs(key, keyLen, "fw")) {
        if (valueLen <= kDomeLinkFwMax) {
            memcpy(hb->fw, value, valueLen);
            hb->fw[valueLen] = '\0';
        }
    } else if (domeLinkKeyIs(key, keyLen, "v")) {
        if (valueLen <= kDomeLinkVersionMax) {
            memcpy(hb->version, value, valueLen);
            hb->version[valueLen] = '\0';
        }
    } else if (domeLinkKeyIs(key, keyLen, "w")) {
        hb->wifi = DomeLinkWifi::kUnknown;
        for (size_t i = 1; i < sizeof(kDomeLinkWifiWords) / sizeof(kDomeLinkWifiWords[0]); i++) {
            if (domeLinkKeyIs(value, valueLen, kDomeLinkWifiWords[i])) {
                hb->wifi = (DomeLinkWifi)i;
            }
        }
    } else if (domeLinkKeyIs(key, keyLen, "ip")) {
        uint32_t ip = 0;
        hb->ip = domeLinkIpParse(value, valueLen, &ip) ? ip : 0;
    }
    // Any other key is a later firmware's, and a value this reader cannot hold
    // is left out: the heartbeat itself still counts.
    return true;
}

// True for any #APHB line, the bare one included; its fields, in any order,
// go to out, and a field not sent is left empty.
inline bool domeLinkReadApHb(const char* line, DomeLinkApHb* out) {
    if (out == nullptr) {
        return false;
    }
    DomeLinkApHb hb = {};
    if (!domeLinkReadFields(line, kDomeLinkHeadApHb, domeLinkTakeApHbField, &hb)) {
        return false;
    }
    *out = hb;
    return true;
}

// --- #PAID ---------------------------------------------------------------------

inline size_t domeLinkWritePaId(char* out, size_t outSize, const DomeLinkPaId& id) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    char ipText[kDomeLinkIpTextMax] = {};
    if (id.ip == 0 || domeLinkIpFormat(id.ip, ipText, sizeof(ipText)) == 0) {
        out[0] = '\0';
        return 0;
    }
    const size_t hostLen = strnlen(id.host, kDomeLinkHostMax);
    for (size_t i = 0; i < hostLen; i++) {
        if (!domeLinkHostCharOk(id.host[i])) {
            out[0] = '\0';
            return 0;
        }
    }
    const int written = snprintf(out, outSize, "%s,ip=%s%s%.*s", kDomeLinkHeadPaId, ipText,
                                 hostLen > 0 ? ",host=" : "", (int)hostLen, id.host);
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written;
}

inline bool domeLinkTakePaIdField(const char* key, size_t keyLen, const char* value, size_t valueLen, void* ctx) {
    DomeLinkPaId* id = static_cast<DomeLinkPaId*>(ctx);
    if (domeLinkKeyIs(key, keyLen, "ip")) {
        return domeLinkIpParse(value, valueLen, &id->ip);
    }
    if (domeLinkKeyIs(key, keyLen, "host")) {
        // The name decides the body's origin on the dome's pages later, and
        // goes into its status as it is: only a host name's characters.
        if (valueLen > kDomeLinkHostMax) {
            return false;
        }
        for (size_t i = 0; i < valueLen; i++) {
            if (!domeLinkHostCharOk(value[i])) {
                return false;
            }
        }
        memcpy(id->host, value, valueLen);
        id->host[valueLen] = '\0';
    }
    return true;
}

// True for a #PAID with an address the dome can use; a bad address or host
// name refuses the whole line.
inline bool domeLinkReadPaId(const char* line, DomeLinkPaId* out) {
    if (out == nullptr) {
        return false;
    }
    DomeLinkPaId id = {};
    if (!domeLinkReadFields(line, kDomeLinkHeadPaId, domeLinkTakePaIdField, &id) || id.ip == 0) {
        return false;
    }
    *out = id;
    return true;
}

// --- #PAWF and #APWF: the WiFi share ---------------------------------------------

constexpr size_t kDomeLinkShareSsidMax = 32;      // an 802.11 SSID
constexpr size_t kDomeLinkSharePasswordMax = 63;  // a WPA2 passphrase
// The bytes one part line carries, as 2 hex digits each.
constexpr size_t kDomeLinkSharePartBytes = 20;
// "#PAWF,<i>,<n>,s," and 20 bytes in hex.
constexpr size_t kDomeLinkShareLineMax = sizeof("#PAWF,7,7,s,") - 1 + 2 * kDomeLinkSharePartBytes;
constexpr size_t kDomeLinkSharePartsMax =
    (kDomeLinkShareSsidMax + kDomeLinkSharePartBytes - 1) / kDomeLinkSharePartBytes +
    (kDomeLinkSharePasswordMax + kDomeLinkSharePartBytes - 1) / kDomeLinkSharePartBytes;
// The parts and the end line: 2 for a 32-byte SSID, 4 for a 63-byte password.
constexpr size_t kDomeLinkShareLinesMax = kDomeLinkSharePartsMax + 1;
static_assert(kDomeLinkShareLinesMax == 7 && kDomeLinkShareLineMax == 52,
              "the share is at most 7 lines of at most 52 characters");
static_assert(kDomeLinkShareLineMax <= kDomeLinkLineMax, "a share line fits a link line");

enum class DomeLinkSharePart : uint8_t { kSsid, kPassword, kEnd };

// One #PAWF line as read.
struct DomeLinkPaWf {
    uint8_t index;  // 1 to count
    uint8_t count;  // the share's lines, the end line included
    DomeLinkSharePart part;
    uint8_t len;  // bytes in bytes[]; 0 for the end line
    uint8_t bytes[kDomeLinkSharePartBytes];
    uint32_t crc;  // the end line's
};

// CRC-32 (IEEE 802.3, reflected, as zlib) over the SSID's bytes, then the
// password's: the end line's check that no part was lost or changed.
inline uint32_t domeLinkShareCrc(const char* ssid, size_t ssidLen, const char* password, size_t passwordLen) {
    uint32_t crc = 0xFFFFFFFFu;
    const char* parts[] = {ssid, password};
    const size_t lens[] = {ssidLen, passwordLen};
    for (size_t p = 0; p < 2; p++) {
        for (size_t i = 0; i < lens[p]; i++) {
            crc ^= (uint8_t)parts[p][i];
            for (int bit = 0; bit < 8; bit++) {
                crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
            }
        }
    }
    return ~crc;
}

// The lines a share of these lengths takes: the SSID's parts, the password's
// (none for an open network), then the end line. 0 when there is no name, or a
// value is too long to be one.
inline size_t domeLinkShareLineCount(size_t ssidLen, size_t passwordLen) {
    if (ssidLen == 0 || ssidLen > kDomeLinkShareSsidMax || passwordLen > kDomeLinkSharePasswordMax) {
        return 0;
    }
    return (ssidLen + kDomeLinkSharePartBytes - 1) / kDomeLinkSharePartBytes +
           (passwordLen + kDomeLinkSharePartBytes - 1) / kDomeLinkSharePartBytes + 1;
}

// Writes line index (1 to domeLinkShareLineCount()) of the share. Returns the
// length, or 0 when there is no such line or out is too small. The caller
// wipes out after writing it to the wire.
inline size_t domeLinkWritePaWf(char* out, size_t outSize, size_t index, const char* ssid, size_t ssidLen,
                                const char* password, size_t passwordLen) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    out[0] = '\0';
    const size_t count = domeLinkShareLineCount(ssidLen, passwordLen);
    if (count == 0 || index == 0 || index > count) {
        return 0;
    }
    int written = 0;
    if (index == count) {
        written = snprintf(out, outSize, "%s,%u,%u,end,%08lx", kDomeLinkHeadPaWf, (unsigned)index, (unsigned)count,
                           (unsigned long)domeLinkShareCrc(ssid, ssidLen, password, passwordLen));
    } else {
        const size_t ssidLines = (ssidLen + kDomeLinkSharePartBytes - 1) / kDomeLinkSharePartBytes;
        const bool isSsid = index <= ssidLines;
        const size_t partIndex = isSsid ? index - 1 : index - 1 - ssidLines;
        const char* value = isSsid ? ssid : password;
        const size_t valueLen = isSsid ? ssidLen : passwordLen;
        const size_t from = partIndex * kDomeLinkSharePartBytes;
        const size_t len = valueLen - from < kDomeLinkSharePartBytes ? valueLen - from : kDomeLinkSharePartBytes;
        written = snprintf(out, outSize, "%s,%u,%u,%c,", kDomeLinkHeadPaWf, (unsigned)index, (unsigned)count,
                           isSsid ? 's' : 'p');
        static const char kHex[] = "0123456789abcdef";
        for (size_t i = 0; written > 0 && i < len; i++) {
            if ((size_t)written + 2 >= outSize) {
                written = -1;
                break;
            }
            const uint8_t byte = (uint8_t)value[from + i];
            out[written++] = kHex[byte >> 4];
            out[written++] = kHex[byte & 0x0F];
            out[written] = '\0';
        }
    }
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written;
}

inline int domeLinkHexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// The next positional field after *p, which points at a ','. Returns false at
// the line's end.
inline bool domeLinkNextField(const char** p, const char** field, size_t* len) {
    if (**p != ',') {
        return false;
    }
    (*p)++;
    *field = *p;
    while (**p != '\0' && **p != ',') {
        (*p)++;
    }
    *len = (size_t)(*p - *field);
    return true;
}

// A small number of one or two digits, 1 to kDomeLinkShareLinesMax.
inline bool domeLinkShareNumber(const char* field, size_t len, uint8_t* out) {
    if (len == 0 || len > 2) {
        return false;
    }
    unsigned value = 0;
    for (size_t i = 0; i < len; i++) {
        if (field[i] < '0' || field[i] > '9') {
            return false;
        }
        value = value * 10 + (unsigned)(field[i] - '0');
    }
    if (value == 0 || value > kDomeLinkShareLinesMax) {
        return false;
    }
    *out = (uint8_t)value;
    return true;
}

// True for a #PAWF line this firmware can use. A field after the last one it
// knows is a later firmware's, and is left. *out is zeroed when it is not.
// Clears a #PAWF part that may hold a password's bytes, in a way the
// compiler keeps; false, for the reader's refusals.
inline bool domeLinkPaWfWipe(DomeLinkPaWf* out) {
    volatile uint8_t* p = reinterpret_cast<volatile uint8_t*>(out);
    for (size_t i = 0; i < sizeof(*out); i++) {
        p[i] = 0;
    }
    return false;
}

inline bool domeLinkReadPaWf(const char* line, DomeLinkPaWf* out) {
    if (out == nullptr) {
        return false;
    }
    // Decoded straight into *out, so no second copy of a password's bytes
    // is left in this frame; *out is zeroed first, and zeroed again on any
    // refusal, so a caller never holds half a part.
    domeLinkPaWfWipe(out);
    if (!domeLinkHeadIs(line, kDomeLinkHeadPaWf)) {
        return false;
    }
    DomeLinkPaWf& part = *out;
    const char* p = line + strlen(kDomeLinkHeadPaWf);
    const char* field = nullptr;
    size_t len = 0;
    if (!domeLinkNextField(&p, &field, &len) || !domeLinkShareNumber(field, len, &part.index) ||
        !domeLinkNextField(&p, &field, &len) || !domeLinkShareNumber(field, len, &part.count) ||
        part.index > part.count || !domeLinkNextField(&p, &field, &len)) {
        return domeLinkPaWfWipe(out);
    }
    if (len == 1 && (field[0] == 's' || field[0] == 'p')) {
        part.part = field[0] == 's' ? DomeLinkSharePart::kSsid : DomeLinkSharePart::kPassword;
        if (part.index == part.count || !domeLinkNextField(&p, &field, &len) || len == 0 || len % 2 != 0 ||
            len / 2 > kDomeLinkSharePartBytes) {
            return domeLinkPaWfWipe(out);
        }
        for (size_t i = 0; i < len / 2; i++) {
            const int hi = domeLinkHexDigit(field[2 * i]);
            const int lo = domeLinkHexDigit(field[2 * i + 1]);
            if (hi < 0 || lo < 0) {
                return domeLinkPaWfWipe(out);
            }
            part.bytes[i] = (uint8_t)(hi << 4 | lo);
        }
        part.len = (uint8_t)(len / 2);
    } else if (len == 3 && strncmp(field, "end", 3) == 0) {
        part.part = DomeLinkSharePart::kEnd;
        if (part.index != part.count || !domeLinkNextField(&p, &field, &len) || len != 8) {
            return domeLinkPaWfWipe(out);
        }
        for (size_t i = 0; i < len; i++) {
            const int digit = domeLinkHexDigit(field[i]);
            if (digit < 0) {
                return domeLinkPaWfWipe(out);
            }
            part.crc = part.crc << 4 | (uint32_t)digit;
        }
    } else {
        return domeLinkPaWfWipe(out);
    }
    return true;
}

inline size_t domeLinkWriteApWf(char* out, size_t outSize, bool ok) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    const int written = snprintf(out, outSize, "%s,%s", kDomeLinkHeadApWf, ok ? "ok" : "bad");
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written;
}

// True for #APWF,ok and #APWF,bad; *ok says which.
inline bool domeLinkReadApWf(const char* line, bool* ok) {
    if (ok == nullptr || !domeLinkHeadIs(line, kDomeLinkHeadApWf)) {
        return false;
    }
    const char* p = line + strlen(kDomeLinkHeadApWf);
    const char* field = nullptr;
    size_t len = 0;
    if (!domeLinkNextField(&p, &field, &len)) {
        return false;
    }
    if (len == 2 && strncmp(field, "ok", 2) == 0) {
        *ok = true;
        return true;
    }
    if (len == 3 && strncmp(field, "bad", 3) == 0) {
        *ok = false;
        return true;
    }
    return false;
}
