// =============================================================================
// astropixels/src/web/dome_pages.cpp
//
// Serving the embedded web (dome_pages.h).
// =============================================================================

#include "dome_pages.h"

#include <string.h>

#include "dome_result.h"

namespace {

// The entry being sent. The filler has no context argument, and one server
// task runs every handler to completion (include/web_request_scratch_store.h
// gives the same argument), so a file-scope pointer set for the one send is
// enough.
const DomePageEntry* s_serving = nullptr;

size_t fillChunk(uint8_t* out, size_t capacity, size_t offset) {
    if (s_serving == nullptr || offset >= s_serving->size) {
        return 0;
    }
    size_t take = s_serving->size - offset;
    if (take > capacity) {
        take = capacity;
    }
    if (take > kDomePageChunkMax) {
        take = kDomePageChunkMax;
    }
    memcpy(out, s_serving->gzipped + offset, take);
    return take;
}

}  // namespace

const DomePageEntry* domePageFind(const DomePageEntry* table, size_t count, const char* path) {
    if (table == nullptr || path == nullptr) {
        return nullptr;
    }
    if (strcmp(path, "/") == 0) {
        path = "/index.html";
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(table[i].path, path) == 0) {
            return &table[i];
        }
    }
    return nullptr;
}

void domePageServe(WebRequest& req, const DomePageEntry& entry) {
    req.addHeader("Content-Encoding", "gzip");
    // Revalidated on every load: an update replaces every page at once, and a
    // cached page from the last image would talk to this one's API.
    req.addHeader("Cache-Control", "no-cache");
    s_serving = &entry;
    req.sendChunked(entry.contentType, fillChunk);
    s_serving = nullptr;
}

void domePageAnswer(WebRequest& req, const DomePageEntry* table, size_t count) {
    char path[kDomePagePathMax + 1];
    if (req.isGet() && req.path(path, sizeof(path))) {
        const DomePageEntry* entry = domePageFind(table, count, path);
        if (entry != nullptr) {
            domePageServe(req, *entry);
            return;
        }
    }
    char body[kDomeResultJsonMax];
    domeResultFormat(body, sizeof(body), DomeResult::kUnknown, DomeWhy::kNone);
    req.send(404, "application/json", body);
}
