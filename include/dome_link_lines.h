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
//
// A line is at most kDomeLinkLineMax characters before its CR: the dome's
// readers and the body's 64-byte receive buffer both hold that. Fields follow
// the head as ,key=value; a reader takes them in any order and ignores a key it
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

// --- Pieces the readers and writers share --------------------------------------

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
