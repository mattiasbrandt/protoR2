// =============================================================================
// test/stubs/include/web_event_stream_test_hooks.h
//
// The host event-stream transport's knob (src/native_test_stubs.cpp): how many
// streams a handler under test believes are open, so a client cap can be
// exercised.
// =============================================================================
#pragma once

#include <stddef.h>

extern size_t g_test_event_stream_clients;
