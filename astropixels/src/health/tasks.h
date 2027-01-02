// =============================================================================
// astropixels/src/health/tasks.h
//
// The dome's own tasks, by the name each registers, and the free stack of
// each (#640). test/test_tools/test_dome_task_list.py holds kDomeTaskNames[]
// (tasks.cpp) to every task astropixels/src/ creates, so a task added without
// a row fails the tooling tests.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

struct DomeTaskEntry {
    const char* name;     // as the task registers it
    uint32_t stackBytes;  // the figure it is created with, from the one constant that creates it
};

constexpr size_t kDomeTaskCount = 6;

extern const DomeTaskEntry kDomeTaskNames[kDomeTaskCount];

// One task's free stack. freeBytes is the least free since the task started,
// and means nothing unless read: a task not running yet (the web server and
// ArduinoOTA start with the network) is not read, never 0 free.
struct DomeStackReading {
    const char* name;
    uint32_t stackBytes;
    uint32_t freeBytes;
    bool read;
};

// Reads every task in kDomeTaskNames[]. Any task; it walks the task list and
// each stack's unused end, so once a second at most.
void domeHealthReadStacks(DomeStackReading (&out)[kDomeTaskCount]);
