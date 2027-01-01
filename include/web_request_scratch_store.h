// =============================================================================
// include/web_request_scratch_store.h
//
// The web request scratch's claim mechanism (#428), shared by both firmwares
// (ADR 0072). Each firmware gives its own size list: the body in
// include/web_request_scratch.h, the dome beside its own handlers. The list is
// a union of every type that firmware's handlers keep in the scratch, and the
// firmware defines g_webRequestScratchStore with that union's size and
// alignment.
//
// On artoo-esp32 every static byte is a heap byte: with Bluetooth compiled
// out, static data starts at the bottom of DRAM and the heap gets what is
// left (#381). A handler's request-scoped buffer that is `static` holds its
// bytes for the whole boot although it is used for one request at a time,
// and several of them are kilobytes. They share this one store instead.
//
// Sharing is safe because of how requests are served, and the accessor
// checks both halves of that rather than trusting them:
//
//  - One server task. esp_http_server runs every handler on its one "httpd"
//    task, pinned to core 0 (src/web/web_request_psychic.cpp), so two
//    handlers never run at once. The store is bound to that task once it
//    exists, and a claim from any other task is refused.
//  - A handler is done with its buffer when it returns. send() and
//    sendChunked() finish on the wire before they return, so nothing reads a
//    request's buffer after its handler has. A second claim while one is
//    held - a handler reaching another scratch user mid-request - is
//    refused, so no handler can ever write over a buffer another is using.
//
// A refused claim is a programming error, not a load condition. The handler
// answers it as an error (never silently reuses the store), and the refusal
// is logged.
//
// Usage, in a handler:
//
//     WebRequestScratch<ConfigApplyResult> scratch;   // the body's alias
//     if (!scratch) {
//         webSendJsonError(req, 500, "request scratch unavailable");
//         return;
//     }
//     ConfigApplyResult& result = *scratch;
//
// Every claim value-initialises its type, so each request starts from the
// same state a fresh `static` did at boot - which the old per-handler
// statics only ever got once.
// =============================================================================
#pragma once

#include <stddef.h>

#include <new>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// A handler's text body, for a type a firmware's size list can hold.
template <size_t N>
struct WebScratchText {
    char text[N];
};

// Binds the store to the task that serves requests. Called once, on that task
// (src/web/web_request_psychic.cpp). Until it is, every claim is refused.
void webRequestScratchBindOwner(TaskHandle_t owner);

// The raw claim behind WebRequestScratchOf<>. Null, logged, when the caller is
// not the bound task or the store is already held. Handlers use the class.
void* webRequestScratchClaim();
void webRequestScratchRelease();

// The firmware's store: sizeof and alignof its size list's union, static, for
// the whole boot. Defined once per firmware, beside that union, as
//     alignas(Layout) unsigned char g_webRequestScratchStore[sizeof(Layout)];
// Only webRequestScratchClaim() reads it. An array rather than an accessor, so
// the split costs the body no code.
extern unsigned char g_webRequestScratchStore[];

// Holds the store for one handler's request, as a T, where Layout is the
// firmware's size list. Released when it goes out of scope. Each firmware
// names its own alias with its Layout filled in.
template <typename T, typename Layout>
class WebRequestScratchOf {
public:
    WebRequestScratchOf() {
        static_assert(sizeof(T) <= sizeof(Layout),
                      "a type kept in the web request scratch must be a member of "
                      "the firmware's scratch layout");
        static_assert(alignof(T) <= alignof(Layout),
                      "a type kept in the web request scratch must be a member of "
                      "the firmware's scratch layout");
        void* storage = webRequestScratchClaim();
        if (storage != nullptr) {
            value_ = new (storage) T();
        }
    }

    ~WebRequestScratchOf() {
        if (value_ != nullptr) {
            value_->~T();
            webRequestScratchRelease();
        }
    }

    WebRequestScratchOf(const WebRequestScratchOf&) = delete;
    WebRequestScratchOf& operator=(const WebRequestScratchOf&) = delete;

    explicit operator bool() const { return value_ != nullptr; }
    T& operator*() const { return *value_; }
    T* operator->() const { return value_; }

private:
    T* value_ = nullptr;
};
