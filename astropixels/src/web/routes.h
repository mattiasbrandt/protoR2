// =============================================================================
// astropixels/src/web/routes.h
//
// The dome's route table: webRegisterSeamRoutes() (include/web_request.h) for
// protoR2astropixels. docs/astropixels-api.md is its reference; a later dome
// change adds its rows here and there.
// =============================================================================
#pragma once

#include "web_request.h"

void domeHandleStatusGet(WebRequest& req);
void domeHandleIdentityGet(WebRequest& req);
void domeHandleRebootPost(WebRequest& req);
void domeHandleRevertPost(WebRequest& req);
void domeHandleFirmwareUploadChunk(WebRequest& req, const char* filename, size_t index,
                                   const uint8_t* data, size_t len, bool final);
void domeHandleFirmwareUploadDone(WebRequest& req);
void domeHandleNotFound(WebRequest& req);
