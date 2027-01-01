// =============================================================================
// src/image_marker.cpp
//
// This image's identity marker (include/image_identity.h): what the dome's
// upload handler, the browser and the OTA push read to know a file is the
// body's firmware, protoR2, and which version it is.
// =============================================================================

#include "image_identity.h"

PA_IMAGE_MARKER_DEFINE("protor2");
