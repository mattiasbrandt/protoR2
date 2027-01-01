// =============================================================================
// astropixels/src/dome_log.h
//
// The dome's own reads of its Log Ring (astropixels/src/dome_log.cpp), beside
// the shared ones in include/log_ring_access.h.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

// The line at or after *cursor, an index into the ring's totalWritten
// sequence, copied into out; advances *cursor. Lines the ring overwrote before
// the reader reached them are skipped. False when there is nothing new, or no
// ring. The GET /api/events task is the one caller.
bool domeLogNextLine(uint32_t* cursor, char* out, size_t outSize);
