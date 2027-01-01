// =============================================================================
// include/web_server_psychic.h
//
// PsychicHttp server bring-up for the WebRequest seam (ADR 0021).
// =============================================================================
#pragma once

// Start the PsychicHttp server and register the route table. Must be called
// from the WiFi event callback path (startHttpServerOnce() on the body), never
// directly from setup(). True once the server is listening; false, logged,
// when it could not start.
bool initPsychicWebServer();

// Whether this firmware mounted a filesystem for the server to serve static
// files from. Asked once, at bring-up, after the route table: true adds the
// static file handlers, false leaves every unmatched request to the seam's
// not-found route. Each firmware defines it - the body from its LittleFS mount
// (src/web/web_server.cpp), the dome as false, because its pages are embedded
// in the firmware (ADR 0072).
bool webLittleFsMounted();
