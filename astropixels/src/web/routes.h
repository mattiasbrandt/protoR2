// =============================================================================
// astropixels/src/web/routes.h
//
// The dome's route table: webRegisterSeamRoutes() (include/web_request.h) for
// protoR2astropixels. docs/astropixels-api.md is its reference; a later dome
// change adds its rows here and there.
// =============================================================================
#pragma once

#include "dome_status.h"
#include "web_request.h"

// Everything GET /api/status and the event stream's status carry, read from
// the platform in one pass. Any task.
void domeStatusInputsRead(DomeStatusInputs* out);

void domeHandleStatusGet(WebRequest& req);
void domeHandleIdentityGet(WebRequest& req);
void domeHandleRebootPost(WebRequest& req);
void domeHandleRevertPost(WebRequest& req);
void domeHandleFirmwareUploadChunk(WebRequest& req, const char* filename, size_t index,
                                   const uint8_t* data, size_t len, bool final);
void domeHandleFirmwareUploadDone(WebRequest& req);
void domeHandleWifiGet(WebRequest& req);
void domeHandleWifiPost(WebRequest& req);
void domeHandleWifiScanGet(WebRequest& req);
void domeHandleCmdPost(WebRequest& req);
void domeHandleNotFound(WebRequest& req);
