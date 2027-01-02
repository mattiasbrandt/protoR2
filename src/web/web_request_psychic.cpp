// =============================================================================
// src/web/web_request_psychic.cpp
//
// PsychicHttp backend for the WebRequest seam (ADR 0021). Implements the seam's
// method contract and the server bring-up/route registration. The only backend
// on the device since PsychicHttp migration; the host-test backend in
// src/native_test_stubs.cpp is the sole other definition of these methods.
//
// backend_ holds a WebRequestPsychicCtx (request + response + the esp_err_t
// the vendor callback must return). The session escape hatch reaches the
// underlying esp_http_server request: sess_ctx / free_ctx assignment and
// httpd_sess_trigger_close() -- the capabilities this migration exists to
// obtain (ADR 0020).
//
// Admission orchestration and the response-phase deadline's send override live
// in separate units (web_admission_psychic.cpp, web_response_deadline_psychic.cpp)
// beside their policy cores, so this file stays focused on the seam's contract.
// =============================================================================

#include <Arduino.h>
#include <LittleFS.h>
#include <PsychicHttp.h>
#include <esp_err.h>
#include <esp_http_server.h>
#include <lwip/sockets.h>
#include <sys/socket.h>
#include <stdio.h>
#include <string.h>

#include "../../include/api_upload.h"
#include "../../include/heap_reading.h"
#include "../../include/logging.h"
#include "../../include/web_admission.h"
#include "../../include/web_body_ceiling.h"
#include "../../include/web_backend_psychic.h"
#include "../../include/web_event_stream.h"
#include "../../include/web_request.h"
#include "../../include/web_request_scratch_store.h"
#include "../../include/web_response_deadline.h"
#include "../../include/web_server_psychic.h"
#include "../../include/web_webp.h"

static const char* TAG = "WebServer";

namespace {

struct WebRequestPsychicCtx {
    PsychicRequest* req;
    PsychicResponse* resp;
    esp_err_t result;
};

WebRequestPsychicCtx* psychicCtx(void* backend) {
    return static_cast<WebRequestPsychicCtx*>(backend);
}

PsychicHttpServer s_server;

// =============================================================================
// Event stream transport (include/web_event_stream.h)
//
// PsychicEventSource is deliberately not used. Its send retries
// httpd_socket_send() in an unbounded loop against a socket whose send timeout
// defaults to five seconds, so one client that stops reading stops the
// broadcast for everyone -- a defect being addressed here -- and it
// builds every message through a std::string plus an Arduino String copy, two
// allocations per client per event on a stack whose whole problem is heap.
//
// What replaces it is small: a fixed registry of subscribed sockets, an
// upgrade that writes the stream head, and a send bounded by a deadline that
// drops the socket instead of waiting on it.
// =============================================================================

// The registry is written from the server task (a stream opening, a socket
// closing) and from the event task (an eviction), so unlike the admission
// counters above it is genuinely cross-task and needs a lock. The critical
// sections only ever cover a scan of three ints, never a send.
WebEventStreamRegistry s_streams;
portMUX_TYPE s_streamMux = portMUX_INITIALIZER_UNLOCKED;

// Captured when the first stream opens. The broadcaster runs long after any
// request object is gone, so it needs the server handle from somewhere that
// outlives one.
httpd_handle_t s_streamServer = nullptr;

// PsychicHttpServer's constructor claims close_fn the same way it claims
// open_fn; this holds it so a closing socket still reaches the vendor's own
// client teardown after the registry has learned about it.
void (*s_vendorCloseFn)(httpd_handle_t, int) = nullptr;

// How long to wait between attempts once a client's receive window is full.
// Yielding matters more than the exact value: the window can only reopen when
// the client reads, which it cannot do while this task spins on the CPU.
constexpr uint32_t kStreamRetryDelayMs = 5;

// The stream response head, byte for byte what PsychicEventSourceResponse
// assembles, as a compile-time constant so the upgrade allocates nothing. The
// headers a handler staged go between its lines and the blank line that ends
// it. With none staged, as on every body stream, the whole head goes out as
// one segment: a second write of the blank line alone could wait on the
// client's ACK, since esp_http_server leaves Nagle on.
const char kEventStreamHead[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/event-stream\r\n"
    "Cache-Control: no-cache\r\n"
    "Connection: keep-alive\r\n"
    "\r\n";
constexpr size_t kEventStreamHeadLength = sizeof(kEventStreamHead) - 1;
const char kHeaderSeparator[] = ": ";
const char kLineEnd[] = "\r\n";
// The head's lines without the blank line that ends it.
constexpr size_t kEventStreamHeadLinesLength = kEventStreamHeadLength - (sizeof(kLineEnd) - 1);
// The head's lines, four segments per staged header, and the blank line.
constexpr size_t kEventStreamHeadSegmentsMax = 1 + 4 * WebRequest::kMaxStagedHeaders + 1;

struct EventSegment {
    const char* data;
    size_t len;
};

enum class StreamSendOutcome : unsigned char { kSent, kEvictDeadline, kEvictError };

// Pushes one event at one socket without ever blocking longer than the
// deadline.
//
// Called from two tasks: eventStreamTask (core 0) for every broadcast, and the
// psychic server task for the stream head at upgrade time. Both may block for
// up to the deadline, which is affordable on either -- eventStreamTask is a 1 Hz
// housekeeping task, and the server task is core-0 web work. Neither is a core-1
// real-time loop (AGENTS.md).
//
// MSG_DONTWAIT is what makes the deadline mean anything. Without it the
// socket's own send timeout governs -- five seconds by default -- so a single
// attempt against a stalled client would overrun any shorter deadline before
// this loop got to look at the clock again. That is precisely how the vendor's
// unbounded retry manages to hold the broadcaster for tens of seconds.
StreamSendOutcome sendEventBounded(int socket, const EventSegment* segments, size_t segmentCount) {
    const uint32_t startMs = millis();
    size_t segment = 0;
    size_t offset = 0;

    for (;;) {
        while (segment < segmentCount && offset >= segments[segment].len) {
            segment++;
            offset = 0;
        }
        if (segment >= segmentCount) {
            return StreamSendOutcome::kSent;
        }

        const int written = httpd_socket_send(s_streamServer, socket,
                                              segments[segment].data + offset,
                                              segments[segment].len - offset, MSG_DONTWAIT);
        WebEventWriteResult result;
        if (written > 0) {
            offset += (size_t)written;
            result = WebEventWriteResult::kWrote;
        } else if (written == HTTPD_SOCK_ERR_TIMEOUT) {
            result = WebEventWriteResult::kWouldBlock;
        } else {
            result = WebEventWriteResult::kFailed;
        }

        switch (webEventSendDecide(result, millis() - startMs, PA_SSE_SEND_DEADLINE_MS)) {
            case WebEventSendVerdict::kEvictError:
                return StreamSendOutcome::kEvictError;
            case WebEventSendVerdict::kEvictDeadline:
                return StreamSendOutcome::kEvictDeadline;
            case WebEventSendVerdict::kContinue:
                break;
        }

        if (result == WebEventWriteResult::kWouldBlock) {
            vTaskDelay(pdMS_TO_TICKS(kStreamRetryDelayMs));
        }
    }
}

// Unregisters a stream and drops its connection. Called from eventStreamTask,
// which is the only place that can find a client unresponsive.
//
// httpd_sess_trigger_close() posts the close to the server's own control
// socket rather than touching the session from here, which is what makes it
// safe to call from the event task. That is exactly the cross-task close
// capability not available in the prior async backend (ADR 0020) -- the reason
// this migration to PsychicHttp exists.
void evictStream(int socket, StreamSendOutcome outcome) {
    taskENTER_CRITICAL(&s_streamMux);
    webEventStreamRegistryRemove(&s_streams, socket);
    taskEXIT_CRITICAL(&s_streamMux);

    if (outcome == StreamSendOutcome::kEvictDeadline) {
        g_webSseEvicted = g_webSseEvicted + 1u;
        g_webSseEvictLastMs = millis();
        // Warn, not debug: this event is rare by design, and a run that hits it
        // must say so without anyone having to have raised the log level in advance.
        PA_LOG_WARN(TAG, "event stream client %d missed the %u ms send deadline; dropped", socket,
                    (unsigned)PA_SSE_SEND_DEADLINE_MS);
    } else {
        // An ordinary disconnect: the tab closed between one tick and the next.
        PA_LOG_DEBUG(TAG, "event stream client %d disconnected", socket);
    }

    // Abandon the connection abruptly rather than gracefully. Without this the
    // eviction frees the broadcaster but not the memory: close() on a socket
    // whose send queue is full leaves lwIP holding the pcb and the whole queue
    // while it retransmits into a peer that has already stopped answering.
    // Measured live on this controller -- the largest free block stayed
    // depressed for 71 s after the client was evicted, and with one other
    // stream open that sat below the Connection Admission floor for the whole
    // period, refusing every new connection including the /api/status that
    // would have explained it.
    //
    // linger{on, 0} makes the close an RST, which drops the queue immediately.
    // It only ever touches a socket already being abandoned, so no ordinary
    // connection loses its graceful shutdown. Requires CONFIG_LWIP_SO_LINGER,
    // set in platformio.ini's custom_sdkconfig with the same rationale.
    struct linger abandon = {};
    abandon.l_onoff = 1;
    abandon.l_linger = 0;
    if (setsockopt(socket, SOL_SOCKET, SO_LINGER, &abandon, sizeof(abandon)) != 0) {
        // Not fatal: the client still goes, the heap just recovers slowly. Worth
        // saying out loud though, because "evicted but the block stayed low" is
        // otherwise a very confusing thing to read in a run.
        PA_LOG_WARN(TAG, "could not set SO_LINGER on client %d; close will be graceful", socket);
    }

    httpd_sess_trigger_close(s_streamServer, socket);
}

// Keeps the registry honest about which sockets are still open. Runs on the
// server task for every closing connection, streams and ordinary requests
// alike, so it stays a three-slot scan and nothing more.
void streamCloseCallback(httpd_handle_t hd, int sockfd) {
    taskENTER_CRITICAL(&s_streamMux);
    const bool wasStream = webEventStreamRegistryRemove(&s_streams, sockfd);
    taskEXIT_CRITICAL(&s_streamMux);
    if (wasStream) {
        PA_LOG_DEBUG(TAG, "event stream client %d closed", sockfd);
    }

    // Returns false for a socket Connection Admission refused, which reaches
    // this callback through httpd_sess_delete() having never been admitted.
    // The census ignores it; the occupancy reading only ever counts sockets
    // that actually got to serve something.
    webAdmissionSocketClosed(sockfd);

    if (s_vendorCloseFn != nullptr) {
        // The vendor callback closes the descriptor itself once it has torn
        // down its PsychicClient.
        s_vendorCloseFn(hd, sockfd);
    } else {
        PA_LOG_ERROR(TAG, "no vendor close callback captured; closing socket %d directly", sockfd);
        close(sockfd);
    }
}

// =============================================================================
// Pictures (include/web_webp.h)
//
// Answers image/webp for every /<id>.webp the image carries, whichever page
// names it: product photographs and Droid Build pictures alike (#355). One
// global handler rather than an endpoint per id, so a picture added to an
// asset set needs no route, and the server holds one handler object instead
// of an endpoint, a PsychicWebHandler and a uri string per registry row.
//
// A plain PsychicHandler, not PsychicWebHandler: the web handler records every
// client it sees in its own list, and the server only tells *endpoint*
// handlers when a client closes (PsychicHttpServer::closeCallback), so a
// global PsychicWebHandler would keep pointers to closed clients forever.
// This one keeps no per-request state; canHandle() and handleRequest() run
// back to back on the server task for the same request.
// =============================================================================
class WebpPictureHandler : public PsychicHandler {
  public:
    bool canHandle(PsychicRequest* request) override {
        const String path = request->path();
        return webWebpPictureRequestClaimed(request->method() == HTTP_GET, path.c_str()) &&
               LittleFS.exists(path);
    }

    esp_err_t handleRequest(PsychicRequest* request, PsychicResponse* response) override {
        PsychicFileResponse file(response, LittleFS, request->path(), String(webWebpContentType()));
        return file.send();
    }
};

}  // namespace

bool WebRequest::hasParam(const char* name) const {
    return psychicCtx(backend_)->req->hasParam(name);
}

bool WebRequest::param(const char* name, char* out, size_t outSize) const {
    PsychicWebParameter* p = psychicCtx(backend_)->req->getParam(name);
    if (p == nullptr || out == nullptr || outSize == 0) {
        return false;
    }
    // Copy-out before the temporary String from value() goes away.
    snprintf(out, outSize, "%s", p->value().c_str());
    return true;
}

const char* WebRequest::paramRef(const char* name) const {
    PsychicWebParameter* p = psychicCtx(backend_)->req->getParam(name);
    // valueCStr(), not value(): value() returns a String by value under
    // Arduino, so its c_str() would dangle the moment the temporary died.
    // valueCStr() points into the parameter's own storage, which the request
    // owns until it completes.
    return p != nullptr ? p->valueCStr() : nullptr;
}

const char* WebRequest::body() const {
    PsychicRequest* req = psychicCtx(backend_)->req;

    // Only a body that was NOT turned into parameters counts as a raw body.
    // PsychicHttp parses form-urlencoded and multipart bodies into params, and
    // the async stack likewise only exposes its "plain" parameter for bodies
    // it did not parse. Returning a form body here made every form POST look
    // to an apply core like a malformed JSON document -- proven on the device,
    // where POST /api/config with an ordinary form field answered 400
    // "invalid json body".
    if (req->isMultipart()) {
        return nullptr;
    }
    // contentType() returns a String by value under Arduino, so it is consumed
    // here rather than held.
    if (req->contentType().startsWith("application/x-www-form-urlencoded")) {
        return nullptr;
    }

    // bodyCStr() rather than body(), for the same lifetime reason as paramRef().
    const char* raw = req->bodyCStr();
    return (raw != nullptr && raw[0] != '\0') ? raw : nullptr;
}

size_t WebRequest::contentLength() const {
    return (size_t)psychicCtx(backend_)->req->contentLength();
}

// Straight from esp_http_server into the caller's buffer: PsychicRequest's own
// header() builds a String, and a guard that runs before every POST acts has
// no business allocating.
bool WebRequest::header(const char* name, char* out, size_t outSize) const {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    out[0] = '\0';
    httpd_req_t* raw = psychicCtx(backend_)->req->request();
    const size_t length = httpd_req_get_hdr_value_len(raw, name);
    if (length == 0) {
        return false;
    }
    if (length >= outSize) {
        return true;
    }
    if (httpd_req_get_hdr_value_str(raw, name, out, outSize) != ESP_OK) {
        out[0] = '\0';
    }
    return true;
}

// The path as dispatchSeamRoute() cuts it: the URI up to its query string,
// read in place from uriCStr() rather than through path(), which builds a
// string.
bool WebRequest::path(char* out, size_t outSize) const {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    const char* uri = psychicCtx(backend_)->req->uriCStr();
    const char* query = strchr(uri, '?');
    const size_t length = query != nullptr ? (size_t)(query - uri) : strlen(uri);
    if (length >= outSize) {
        out[0] = '\0';
        return false;
    }
    memcpy(out, uri, length);
    out[length] = '\0';
    return true;
}

bool WebRequest::isGet() const {
    return psychicCtx(backend_)->req->method() == HTTP_GET;
}

// esp_http_server listens on an IPv6 socket, so an IPv4 peer arrives as
// ::ffff:a.b.c.d. PsychicClient::remoteIP() reads the last word of any IPv6
// address unchecked; this reads it only when the address is IPv4 mapped.
bool WebRequest::remoteIpV4(uint32_t* out) const {
    if (out == nullptr) {
        return false;
    }
    const int fd = httpd_req_to_sockfd(psychicCtx(backend_)->req->request());
    if (fd < 0) {
        return false;
    }
    sockaddr_storage peer = {};
    socklen_t length = sizeof(peer);
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &length) != 0) {
        return false;
    }
    uint32_t ip = 0;
    if (peer.ss_family == AF_INET) {
        ip = ntohl(reinterpret_cast<const sockaddr_in*>(&peer)->sin_addr.s_addr);
#if LWIP_IPV6
    } else if (peer.ss_family == AF_INET6) {
        const uint32_t* words = reinterpret_cast<const sockaddr_in6*>(&peer)->sin6_addr.un.u32_addr;
        if (words[0] != 0 || words[1] != 0 || words[2] != PP_HTONL(0x0000FFFFUL)) {
            return false;
        }
        ip = ntohl(words[3]);
#endif
    }
    if (ip == 0) {
        return false;
    }
    *out = ip;
    return true;
}

void WebRequest::addHeader(const char* name, const char* value) {
    WebRequestPsychicCtx* ctx = psychicCtx(backend_);
    if (ctx->resp == nullptr) {
        PA_LOG_ERROR(TAG, "addHeader() during upload chunk phase ignored (%s)", name);
        return;
    }
    // No staging buffer needed: the response object already exists and belongs
    // to this request alone, so the header is scoped exactly as the seam
    // documents it. PsychicResponse copies both strings into its own storage.
    ctx->resp->addHeader(name, value);
}

void WebRequest::send(int code, const char* contentType, const char* body) {
    WebRequestPsychicCtx* ctx = psychicCtx(backend_);
    if (ctx->resp == nullptr) {
        // Upload chunk phase: PsychicHttp owns the response until the body has
        // been consumed, so there is nothing to send through yet. Refusing here
        // turns a handler that sends too early into a logged bug instead of a
        // null dereference on a device that is mid-firmware-write.
        PA_LOG_ERROR(TAG, "send() during upload chunk phase ignored (code=%d)", code);
        return;
    }
    ctx->result = ctx->resp->send(code, contentType, body);
}

bool WebRequest::sendChunked(const char* contentType, WebResponseBodyFiller filler) {
    WebRequestPsychicCtx* ctx = psychicCtx(backend_);
    if (ctx->resp == nullptr) {
        PA_LOG_ERROR(TAG, "sendChunked() during upload chunk phase ignored");
        return false;
    }

    // Header/chunk/terminator sequence taken from PsychicFileResponse: the
    // staged headers go out with the first chunk, and the empty terminating
    // chunk closes the body. One chunk is in memory at a time.
    ctx->resp->setCode(200);
    ctx->resp->setContentType(contentType);
    ctx->resp->sendHeaders();

    // Stack, not static: the psychic server task is configured with an 8 KB
    // stack and one chunk buffer is the whole cost of an arbitrarily large
    // body. 1 KB keeps the chunk count low without crowding that stack.
    uint8_t chunk[1024];
    size_t offset = 0;
    esp_err_t err = ESP_OK;
    for (;;) {
        const size_t written = filler(chunk, sizeof(chunk), offset);
        if (written == 0) {
            break;
        }
        err = ctx->resp->sendChunk(chunk, written);
        if (err != ESP_OK) {
            break;
        }
        offset += written;
    }
    if (err == ESP_OK) {
        err = ctx->resp->finishChunking();
    }

    // Always true: staging headers cannot fail, so the response is committed
    // from here on and the handler must not send an error on top of a body
    // already on the wire. A transport failure travels out through result,
    // the esp_err_t the vendor callback returns -- the same path send() uses.
    ctx->result = err;
    return true;
}

void* WebRequest::sessionContext() const {
    return psychicCtx(backend_)->req->request()->sess_ctx;
}

bool WebRequest::setSessionContext(void* ctx, void (*freeFn)(void*)) {
    httpd_req_t* raw = psychicCtx(backend_)->req->request();
    raw->sess_ctx = ctx;
    raw->free_ctx = freeFn;
    return true;
}

bool WebRequest::triggerClose() {
    httpd_req_t* raw = psychicCtx(backend_)->req->request();
    return httpd_sess_trigger_close(raw->handle, httpd_req_to_sockfd(raw)) == ESP_OK;
}

// Called from the psychic server task, inside handleEventsGet()'s dispatch, so
// the registry mutation here races the eviction path on eventStreamTask -- which
// is why the registry has a lock and the admission counters above do not.
bool WebRequest::beginEventStream() {
    WebRequestPsychicCtx* ctx = psychicCtx(backend_);
    httpd_req_t* raw = ctx->req->request();
    const int socket = httpd_req_to_sockfd(raw);
    if (socket < 0) {
        return false;
    }
    s_streamServer = raw->handle;

    // Exempt this connection from the response-phase deadline before anything
    // is written on it. A stream is a response that never ends by construction,
    // so a deadline on it would be measuring the design rather than a stall --
    // the stream's own bound is PA_SSE_SEND_DEADLINE_MS, applied per event.
    webResponseDeadlineExemptSocket(socket);

    // Register before writing the head. If the head fails the registration is
    // undone below, whereas registering afterwards would leave a window in
    // which a broadcast could reach a socket the caller still believes it owns.
    taskENTER_CRITICAL(&s_streamMux);
    const bool registered = webEventStreamRegistryAdd(&s_streams, socket);
    const uint32_t open = (uint32_t)s_streams.count;
    taskEXIT_CRITICAL(&s_streamMux);
    if (!registered) {
        // The handler already checked the cap; losing the race to a
        // simultaneous upgrade is the only way to arrive here.
        return false;
    }
    if (open > g_webSseClientsPeak) {
        g_webSseClientsPeak = open;
    }

    // The staged headers' strings live in the response object, which outlives
    // this send: the head goes out before the handler returns. Only an
    // upload's chunk phase has no response object, and no stream begins there.
    EventSegment head[kEventStreamHeadSegmentsMax];
    size_t segments = 0;
    head[segments++] = {kEventStreamHead, kEventStreamHeadLinesLength};
    size_t staged = 0;
    for (const HTTPHeader& header : ctx->resp->headers()) {
        if (staged == WebRequest::kMaxStagedHeaders) {
            PA_LOG_ERROR(TAG, "event stream head: more than %u staged headers; %s dropped",
                         (unsigned)WebRequest::kMaxStagedHeaders, header.field.c_str());
            continue;
        }
        staged++;
        head[segments++] = {header.field.c_str(), header.field.size()};
        head[segments++] = {kHeaderSeparator, sizeof(kHeaderSeparator) - 1};
        head[segments++] = {header.value.c_str(), header.value.size()};
        head[segments++] = {kLineEnd, sizeof(kLineEnd) - 1};
    }
    if (staged == 0) {
        head[0] = {kEventStreamHead, kEventStreamHeadLength};
    } else {
        head[segments++] = {kLineEnd, sizeof(kLineEnd) - 1};
    }
    if (sendEventBounded(socket, head, segments) != StreamSendOutcome::kSent) {
        // Unwind rather than hand a half-written stream to the broadcaster.
        // The registry entry goes, but the close does not come from here: this
        // runs on the server task, so returning ESP_FAIL is already the
        // shortest path to dropping the socket, and triggering a close on top
        // of it would queue teardown work for a session esp_http_server is
        // about to tear down itself. This is also not counted as an eviction --
        // a handshake that never completed is not a stalled client, and that
        // counter has to keep meaning what it says.
        taskENTER_CRITICAL(&s_streamMux);
        webEventStreamRegistryRemove(&s_streams, socket);
        taskEXIT_CRITICAL(&s_streamMux);
        PA_LOG_WARN(TAG, "event stream head to client %d failed; dropping connection", socket);
        ctx->result = ESP_FAIL;
        // True even though no stream survived: the connection is going, so
        // there is nobody left for the handler to answer. Returning false would
        // put a 503 body on top of a partially written stream head.
        return true;
    }

    PA_LOG_DEBUG(TAG, "event stream client %d subscribed (%u open)", socket, (unsigned)open);
    ctx->result = ESP_OK;
    return true;
}

// Read from eventStreamTask (to decide whether a tick has anywhere to go), from
// the psychic server task (handleEventsGet()'s cap check and buildStatusJson()),
// hence the lock on what is otherwise a plain field read.
size_t webEventStreamClientCount() {
    taskENTER_CRITICAL(&s_streamMux);
    const size_t count = s_streams.count;
    taskEXIT_CRITICAL(&s_streamMux);
    return count;
}

// Called only from eventStreamTask (core 0, 1 Hz), which owns the scheduling
// this reaches the wire for -- the on-demand status flag, the rc snapshot and
// the log batch. Nothing else may broadcast: the segment buffers below borrow
// that task's own static payload buffers.
void webEventStreamBroadcast(const char* event, const char* data, uint32_t id) {
    if (s_streamServer == nullptr || data == nullptr) {
        return;
    }

    int sockets[PA_ADMISSION_MAX_SSE_CLIENTS];
    taskENTER_CRITICAL(&s_streamMux);
    const size_t count =
        webEventStreamRegistrySnapshot(&s_streams, sockets, PA_ADMISSION_MAX_SSE_CLIENTS);
    taskEXIT_CRITICAL(&s_streamMux);
    if (count == 0) {
        return;
    }

    // Three segments, nothing concatenated: the payload goes out straight from
    // the caller's own buffer, so a 3 KB rc event costs no second buffer and no
    // allocation. Both vendor implementations build the whole frame into a
    // fresh string first, once per client.
    char prefix[kWebEventStreamPrefixMax];
    const size_t prefixLength = webEventStreamFormatPrefix(prefix, sizeof(prefix), event, id);
    const EventSegment segments[3] = {
        {prefix, prefixLength},
        {data, strlen(data)},
        {kWebEventStreamTerminator, kWebEventStreamTerminatorLength},
    };

    for (size_t i = 0; i < count; i++) {
        const int socket = sockets[i];

        // Re-check membership per client rather than trusting the snapshot: a
        // socket that closed since it was taken may already have been reissued
        // to a new connection, which must not be handed event-stream bytes.
        // The residual window is one client's send wide and cannot be closed
        // entirely without doing the sends under the lock, which would put a
        // deadline-long critical section on the path of every other connection.
        taskENTER_CRITICAL(&s_streamMux);
        const bool stillOpen = webEventStreamRegistryHas(&s_streams, socket);
        taskEXIT_CRITICAL(&s_streamMux);
        if (!stillOpen) {
            continue;
        }

        const StreamSendOutcome outcome = sendEventBounded(socket, segments, 3);
        if (outcome != StreamSendOutcome::kSent) {
            // Evict and carry on to the next client. Bounding the send is only
            // half the fix; the other half is that one bad client costs this
            // broadcast one deadline and then stops costing anything at all.
            evictStream(socket, outcome);
        }
    }
}

// =============================================================================
// Route dispatch (#467)
//
// Every webRegisterRoute() row lands in one fixed table, and three endpoints --
// /api/* for GET, POST and DELETE -- look a request up in it. Before this, each
// row was its own PsychicHttp endpoint: a PsychicWebHandler, a PsychicEndpoint,
// a std::list node and, for a long path, a std::string copy, all allocated at
// boot from artoo's one internal heap (~16 KB for the table, measured). A row
// here is three words of static RAM.
//
// The rows hold no body bound: the server-wide ceiling is raised once at
// registration, and a handler that checks its own bound answers 413 from
// contentLength() (include/web_body_ceiling.h), so nothing at dispatch would
// read one.
// =============================================================================

namespace {

struct SeamRoute {
    // The caller's string literal, never copied: every path in the seam table
    // has static storage, which is what makes a row this small.
    const char* path;
    WebRequestHandler handler;
    WebMethod method;
};

// Sized to the table: web_seam_routes.cpp registers 75 rows with every build
// flag on (PA_ADMISSION_TRACE, PA_HEAP_PROFILE, PA_HEAP_TRACING), and 80 leaves
// room for a few more. A row past it is refused at boot with an error naming
// its path -- raise this then, not before.
constexpr size_t kSeamRouteCapacity = 80;
SeamRoute s_routes[kSeamRouteCapacity];
size_t s_routeCount = 0;

// The seam's not-found handler, called for the dispatcher's misses and, through
// NotFoundHandler below, for everything no endpoint and no global handler
// claimed: anything outside /api/, and under /api/ any method the dispatcher
// has no endpoint for (HEAD, PUT, OPTIONS).
WebRequestHandler s_notFoundHandler = nullptr;

constexpr char kSeamRoutePrefix[] = "/api/";
constexpr size_t kSeamRoutePrefixLength = sizeof(kSeamRoutePrefix) - 1;

// The dispatcher's endpoint URI: everything under kSeamRoutePrefix, matched by
// the vendor's httpd_uri_match_wildcard(). A pattern rather than a route, so
// the action registry has no row for it.
constexpr char kSeamDispatchUri[] = "/api/*";

// The answer to a body that arrived shorter than its Content-Length (#604).
// A literal, so the refusal allocates nothing either.
constexpr char kIncompleteBodyRefusal[] =
    "{\"ok\":false,\"error\":\"The request arrived incomplete. Send it again.\"}";

// True when the body PsychicHttp buffered is shorter than the request declared.
//
// PsychicRequest::loadBody() (3.1.2, and upstream's default branch as of
// 2026-12-10) breaks out of its receive loop on HTTPD_SOCK_ERR_FAIL and then
// sets its result to ESP_OK unconditionally, so PsychicWebHandler never sees
// the failure and calls the dispatcher with whatever part of the body arrived;
// loadParams() has already parsed that part into parameters. A peer that
// resets the connection mid-body lands here, and so does one that closes it:
// lwIP's first recv() after a FIN returns 0 and the next one fails with
// ENOTCONN (netconn_recv_data_tcp(), api_lib.c), which httpd maps to
// HTTPD_SOCK_ERR_FAIL.
//
// The buffered body is a std::string built from a NUL-terminated buffer, so
// its length is strlen(bodyCStr()) -- measured here without the String copy
// body() would make. That count stops at the first NUL byte, which is exact
// for every body this dispatcher takes: a form-urlencoded body carries a NUL
// only as %00, and JSON carries none raw. Multipart bodies never reach it:
// the one multipart POST under /api/ (/api/take/file) is an upload endpoint
// registered ahead of the dispatcher, and PsychicUploadHandler streams its
// body instead of buffering it.
bool seamBodyArrivedShort(PsychicRequest* vendorReq) {
    const size_t declared = vendorReq->contentLength();
    if (declared == 0) {
        return false;
    }
    const char* body = vendorReq->bodyCStr();
    const size_t received = body != nullptr ? strlen(body) : 0;
    if (received >= declared) {
        return false;
    }
    PA_LOG_WARN(TAG, "%s refused: body arrived short (%u of %u bytes)", vendorReq->uriCStr(),
                (unsigned)received, (unsigned)declared);
    return true;
}

// The routes a short body never refuses: each only stops something and reads
// nothing from its body. Compared like a route row, exact path only.
constexpr const char* kSeamStopPaths[] = {"/api/estop", "/api/seq/stop"};

bool seamPathIsStop(const char* uri, size_t pathLength) {
    for (const char* stop : kSeamStopPaths) {
        if (strncmp(stop, uri, pathLength) == 0 && stop[pathLength] == '\0') {
            return true;
        }
    }
    return false;
}

// Runs on the server task for every /api/ request no upload endpoint claimed.
// Allocates nothing: the path is compared in place inside uriCStr(), not
// through request->path() or pathCStr(), which both build a string.
esp_err_t dispatchSeamRoute(PsychicRequest* vendorReq, PsychicResponse* vendorResp,
                            WebMethod method) {
    // The path is the URI up to its query string, as PsychicEndpoint::matches()
    // cut it for the per-route endpoints this replaces.
    const char* uri = vendorReq->uriCStr();
    const char* query = strchr(uri, '?');
    const size_t pathLength = query != nullptr ? (size_t)(query - uri) : strlen(uri);

    // Before any route runs: a body cut short would otherwise be applied in
    // part -- a Configuration save with its later fields missing, or a
    // /api/seq/test whose form stops after the name. A stop route is exempt
    // (operator, 2026-12-10): it has nothing to apply in part, so refusing a
    // cut one would only take a stop away.
    if (!seamPathIsStop(uri, pathLength) && seamBodyArrivedShort(vendorReq)) {
        vendorResp->send(400, "application/json", kIncompleteBodyRefusal);
        // ESP_FAIL closes the session. The connection has lost bytes of its
        // request stream, so keeping it alive would read whatever arrives next
        // as the rest of this body, and the peer has usually gone already.
        return ESP_FAIL;
    }

    WebRequestHandler handler = s_notFoundHandler;
    for (size_t i = 0; i < s_routeCount; i++) {
        const SeamRoute& route = s_routes[i];
        // Exact match, as httpd_uri_match_wildcard() gave each endpoint for a
        // template with no '*' or '?': equal length and equal bytes, so
        // /api/identity never answers /api/identity/components. strncmp()
        // returning 0 means route.path holds at least pathLength characters,
        // so the terminator read after it stays inside the literal.
        if (route.method == method && strncmp(route.path, uri, pathLength) == 0 &&
            route.path[pathLength] == '\0') {
            handler = route.handler;
            break;
        }
    }

    if (handler == nullptr) {
        // No not-found handler registered: hand the miss back to the vendor,
        // whose requestHandler() routes HTTPD_404_NOT_FOUND to its own
        // default. Unreachable while web_seam_routes.cpp ends with
        // webRegisterNotFoundRoute().
        return HTTPD_404_NOT_FOUND;
    }

    // A miss -- an unknown /api/ path, or a known one with another method --
    // answers through the seam's not-found handler here rather than returning
    // HTTPD_404_NOT_FOUND. The answer is the one the fallthrough gave before
    // (no static file lives under /api/), and once a handler has answered, a
    // 404 return would make requestHandler() send a second response on top.
    WebRequestPsychicCtx ctx = {vendorReq, vendorResp, ESP_OK};
    WebRequest req(&ctx);
    handler(req);
    return ctx.result;
}

// Answers every request no endpoint and no global handler claimed: anything
// outside /api/ (favicon.ico, a missing static file), and under /api/ any
// method the dispatcher has no endpoint for (HEAD, PUT, OPTIONS). It sits on
// the vendor's defaultEndpoint, which PsychicHttpServer::notFoundHandler() asks
// through handler()->process() when a requestHandler() pass came back
// HTTPD_404_NOT_FOUND. notFoundHandler() is also registered as IDF's 404 error
// handler, but that route cannot be reached while "*" is registered for every
// supported method: an unsupported method such as PATCH matches "*" with the
// wrong method and gets IDF's 405 first (httpd_find_uri_handler(), httpd_uri.c).
//
// A plain PsychicHandler, not the PsychicWebHandler onNotFound() would build,
// for the reason WebpPictureHandler above gives: PsychicWebHandler records each
// new client in its own list, defaultEndpoint is not in the server's
// _endpoints, so closeCallback() never prunes that list, and every connection
// whose request reached not-found left a list node pointing at a deleted
// PsychicClient (#467). This one keeps no per-request state.
//
// Unlike PsychicWebHandler it neither loads the body nor parses parameters:
// handleNotFound() reads neither, and esp_http_server discards an unread body
// when the request ends (httpd_req_delete()).
class NotFoundHandler : public PsychicHandler {
  public:
    esp_err_t handleRequest(PsychicRequest* vendorReq, PsychicResponse* vendorResp) override {
        if (s_notFoundHandler == nullptr) {
            // The vendor's notFoundHandler() then sends its own plain 404.
            return HTTPD_404_NOT_FOUND;
        }
        WebRequestPsychicCtx ctx = {vendorReq, vendorResp, ESP_OK};
        WebRequest req(&ctx);
        s_notFoundHandler(req);

        // Keeps the oversize behaviour of PsychicWebHandler::handleRequest(),
        // which answered a body over maxRequestBodySize and returned ESP_FAIL.
        // A non-404 return passes through notFoundHandler(), and ESP_FAIL makes
        // IDF close the session instead of httpd_req_delete() draining the
        // whole unread body on the server task -- up to the socket's receive
        // timeout per read, with no bound on the total.
        if (vendorReq->contentLength() > s_server.maxRequestBodySize) {
            return ESP_FAIL;
        }
        return ctx.result;
    }
};

// The three endpoints every ordinary route is served through. Called once,
// after webRegisterSeamRoutes() has filled the table.
//
// Order is load-bearing: PsychicHttpServer::_process() takes the first
// endpoint that matches, in registration order. /api/take/file is a POST
// upload endpoint (webRegisterUploadRoute()) under /api/, registered inside
// webRegisterSeamRoutes(), so it has to precede /api/* POST here or every take
// upload would reach the dispatcher instead of its PsychicUploadHandler.
//
// These calls add no method to the server's supported_methods, from which
// start() registers one ESP-IDF wildcard handler per method: the vendor
// initialises that list to GET, POST, DELETE, HEAD, PUT and OPTIONS
// (PsychicHttpServer.h:51-57), and on() only appends a method it lacks. Static
// files never depended on an endpoint here for their GET handler.
//
// Each is a PsychicWebHandler, the vendor's on(uri, method, fn): it keeps the
// maxRequestBodySize refusal, loadBody(), loadParams(), and the client cleanup
// closeCallback() runs for endpoint handlers only. A global PsychicWebHandler
// would keep closed clients forever (WebpPictureHandler above).
void registerSeamDispatcher() {
    s_server.on(kSeamDispatchUri, HTTP_GET,
                [](PsychicRequest* vendorReq, PsychicResponse* vendorResp) {
                    return dispatchSeamRoute(vendorReq, vendorResp, WebMethod::kGet);
                });
    s_server.on(kSeamDispatchUri, HTTP_POST,
                [](PsychicRequest* vendorReq, PsychicResponse* vendorResp) {
                    return dispatchSeamRoute(vendorReq, vendorResp, WebMethod::kPost);
                });
    s_server.on(kSeamDispatchUri, HTTP_DELETE,
                [](PsychicRequest* vendorReq, PsychicResponse* vendorResp) {
                    return dispatchSeamRoute(vendorReq, vendorResp, WebMethod::kDelete);
                });
}

}  // namespace

void webRegisterRoute(const char* path, WebMethod method, WebRequestHandler handler,
                      size_t maxBodyBytes) {
    // Refused before the body ceiling below, so a row that never serves
    // cannot raise what every route buffers.
    if (strncmp(path, kSeamRoutePrefix, kSeamRoutePrefixLength) != 0) {
        // Only /api/ reaches the dispatcher; anywhere else this row would
        // never be asked.
        PA_LOG_ERROR(TAG, "route %s refused: seam routes live under %s", path, kSeamRoutePrefix);
        return;
    }
    if (s_routeCount >= kSeamRouteCapacity) {
        PA_LOG_ERROR(TAG, "route %s refused: route table full at %u rows", path,
                     (unsigned)kSeamRouteCapacity);
        return;
    }

    // The library does the buffering and enforces one server-wide ceiling
    // (PsychicHttpServer::maxRequestBodySize), so the per-route value only has
    // to fit under it. initPsychicWebServer() starts that ceiling at
    // kDefaultMaxBodyBytes and each route raises it to its own bound, so it
    // ends at the largest bound any route declares (include/web_body_ceiling.h).
    // The matching 413 comes from the handler reading contentLength().
    webBodyCeilingAdmitRoute(s_server.maxRequestBodySize, maxBodyBytes);

    s_routes[s_routeCount] = {path, handler, method};
    s_routeCount++;
}

void webRegisterUploadRoute(const char* path, WebUploadChunkHandler onChunk,
                            WebRequestHandler onDone) {
    // Heap-allocated and never freed on purpose: PsychicUploadHandler must
    // outlive registration for the life of the server, and registration only
    // happens once during bring-up. There is no path that unregisters a route.
    PsychicUploadHandler* handler = new PsychicUploadHandler();

    handler->onUpload([onChunk](PsychicRequest* vendorReq, const String& filename, uint64_t index,
                                uint8_t* data, size_t len, bool final) -> esp_err_t {
        // No response object during the body phase; the seam's null-response
        // guard turns a handler that sends here into a logged error.
        WebRequestPsychicCtx ctx = {vendorReq, nullptr, ESP_OK};
        WebRequest req(&ctx);
        onChunk(req, filename.c_str(), (size_t)index, data, len, final);

        // Always ESP_OK, even for an upload the handler is rejecting. A
        // non-OK return makes PsychicUploadHandler::handleRequest() send its
        // own text/html error and never call onRequest, which would replace
        // the JSON error body data/firmware.js reads its message from. The
        // handler records its own outcome and answers from onDone instead.
        return ESP_OK;
    });

    handler->onRequest([onDone](PsychicRequest* vendorReq,
                                PsychicResponse* vendorResp) -> esp_err_t {
        WebRequestPsychicCtx ctx = {vendorReq, vendorResp, ESP_OK};
        WebRequest req(&ctx);
        onDone(req);
        return ctx.result;
    });

    s_server.on(path, HTTP_POST, handler);
}

void webRegisterNotFoundRoute(WebRequestHandler handler) {
    // PsychicHttpServer::_process() consults endpoints first and global
    // handlers (serveStatic() among them) second, and only returns
    // HTTPD_404_NOT_FOUND -- which is what routes here -- when neither claimed
    // the request. So static serving keeps its priority: a request for a file
    // that exists never reaches this handler, and one for a file that does not
    // is a not-found like any other.
    //
    // The handler goes on the library's defaultEndpoint, which the server
    // consults for every method, not the HTTP_GET the endpoint was built with.
    // A POST to a mistyped path answers in the same shape as a GET.
    // setHandler() deletes the PsychicWebHandler the server's constructor put
    // there. Not onNotFound(): that installs a PsychicWebHandler, which keeps a
    // client list nothing prunes (NotFoundHandler above).
    //
    // Heap-allocated once and never freed, like WebpPictureHandler: the
    // endpoint owns it for the life of the server.
    //
    // A GET/POST/DELETE miss under /api/ never gets this far: the route
    // dispatcher calls the same handler itself (dispatchSeamRoute()).
    s_notFoundHandler = handler;
    s_server.defaultEndpoint->setHandler(new NotFoundHandler());
}

bool initPsychicWebServer() {
    // Configuration: nothing binds or listens until begin();
    // on()/serveStatic() only record configuration.
    s_server.config.max_open_sockets = 10;
    s_server.config.stack_size = kWebServerTaskStackBytes;

    // Connection Admission callbacks. Installed in the documented pre-begin()
    // window where server.config is an ordinary ESP-IDF httpd_config.
    webAdmissionRegisterCallbacks(s_server);

    // Response-phase deadline initialization. Idle until a request is admitted.
    // The send override installed per socket from the admission callback reads
    // this record, so it has to be sane before the first connection rather than
    // merely before the first request.
    webDeadlineInitialize();

    // Admission trace configuration (must be before middleware registration).
    webAdmissionTraceInit();

    // Request admission middleware (registered last, after all guards are ready).
    webAdmissionRegisterMiddleware(s_server);

    // Event stream infrastructure. The server task learns a subscribed socket
    // has gone through the close callback chain, which is why the registry
    // needs capturing and chaining here.
    s_vendorCloseFn = s_server.config.close_fn;
    s_server.config.close_fn = streamCloseCallback;
    webEventStreamRegistryInit(&s_streams);

    // PsychicHttp leaves HTTPD_DEFAULT_CONFIG()'s core_id at tskNO_AFFINITY,
    // which would let the server task -- and with it every handler's JSON
    // serialization and LittleFS read -- be scheduled onto core 1, where the
    // 50 Hz drive and RC loops run. Web work belongs on core 0 (AGENTS.md:
    // core 1 real-time loops avoid heap allocation, core 0 web handlers may
    // allocate bounded per-request documents), so pin it.
    s_server.config.core_id = 0;

    // PsychicUploadHandler refuses a request whose contentLength() exceeds this
    // before any of our callbacks run, and answers with its own text/html 400.
    // The library's 2 MB default happens to clear the 1.625 MB app partition,
    // but "happens to" is not a contract: set it above our own per-target guard
    // so the guard is what rejects an oversize image, in the JSON shape
    // data/firmware.js reads. See uploadContentLengthFits() in api_upload.h.
    s_server.maxUploadSize = kUploadTransportCeiling;

    // PsychicWebHandler buffers every body up to maxRequestBodySize before a
    // handler sees it, and the library starts it at 16 KB. Start it at the
    // smallest route bound instead, before any route registers, so it ends at
    // the largest bound a route declares on this board (#427). Must precede
    // webRegisterSeamRoutes(): every webRegisterRoute() raises from here.
    webBodyCeilingReset(s_server.maxRequestBodySize);

    // What the route table costs the Internal Data Heap (#467). An ordinary
    // route is a row in a static table and costs no heap; what remains are
    // the PsychicHttp endpoints -- the three upload routes and the
    // dispatcher's three /api/* endpoints, each a handler, an endpoint and a
    // list node -- and the not-found handler, which sits on the vendor's
    // existing default endpoint. The two /upload/ paths (16 and 18
    // characters) are longer than std::string's 15-character small buffer, so
    // each of those endpoints also holds a heap copy of its path
    // (PsychicEndpoint::_uri). A heap reading on either side counts the
    // allocator's per-block overhead that sizeof() misses. The table cost
    // 16,044 B in 243 blocks on artoo when every route was its own endpoint.
    HeapInternalDataInfo routesBefore = {};
    heapReadInternalDataInfo(&routesBefore);
    const uint32_t routesFreeBefore = heapReadInternalDataFree();

    webRegisterSeamRoutes();
    registerSeamDispatcher();

    HeapInternalDataInfo routesAfter = {};
    heapReadInternalDataInfo(&routesAfter);
    const uint32_t routesFreeAfter = heapReadInternalDataFree();
    PA_LOG_INFO(TAG, "Seam routes took %ld B of internal data heap in %ld blocks",
                (long)routesFreeBefore - (long)routesFreeAfter,
                (long)routesAfter.allocatedBlocks - (long)routesBefore.allocatedBlocks);

    // Endpoints registered above win: serveStatic() installs a global handler,
    // and the server only reaches global handlers after no endpoint matched.
    //
    // webServerInit() already mounted LittleFS and owns the littleFsReady flag
    // /api/status reports, so gate on that rather than mounting a second time
    // -- otherwise what is served and what is reported could disagree.
    //
    // The filesystem image ships only the gzipped copy of each text asset
    // (tools/gzip_fsdata.py), which PsychicStaticFileHandler serves off its
    // "<path>.gz" fallback with Content-Encoding: gzip, matching what the
    // async stack did. Default file and cache-control are the async settings
    // from web_server.cpp verbatim.
    if (webLittleFsMounted()) {
        // PsychicHttp's MIME table has no .webp and falls back to text/plain
        // (PsychicFileResponse.cpp:107-133). One global handler, added ahead
        // of serveStatic() so it is asked first, answers image/webp for every
        // /<id>.webp picture the image carries (#316, #355, ADR 0065). Global
        // handlers are consulted in the order they were added, after no
        // endpoint matched (PsychicHttpServer::_process).
        s_server.addHandler(new WebpPictureHandler());
        s_server.serveStatic("/", LittleFS, "/")->setDefaultFile("index.html")->setCacheControl("no-cache");
    } else if (webFilesystemExpected()) {
        PA_LOG_WARN(TAG, "LittleFS not mounted; static serving unavailable");
    }

    esp_err_t err = s_server.begin();
    if (err != ESP_OK) {
        PA_LOG_WARN(TAG, "PsychicHttp server.begin() failed: %s", esp_err_to_name(err));
        return false;
    }
    PA_LOG_INFO(TAG, "PsychicHttp server listening on port 80");

    // The web request scratch belongs to the task that runs every handler
    // (include/web_request_scratch_store.h). httpd_queue_work() runs a function on
    // exactly that task, so the scratch learns its owner from the owner itself
    // rather than from a task name. Until the work item runs, a scratch claim
    // is refused and its handler answers 500 - a request would have to arrive
    // in the moment after begin() to see it.
    err = httpd_queue_work(
        s_server.server,
        [](void*) { webRequestScratchBindOwner(xTaskGetCurrentTaskHandle()); }, nullptr);
    if (err != ESP_OK) {
        PA_LOG_ERROR(TAG, "web request scratch not bound (%s): scratch routes will answer 500",
                     esp_err_to_name(err));
    }
    return true;
}
