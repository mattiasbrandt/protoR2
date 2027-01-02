// =============================================================================
// astropixels/src/health/sources.cpp
//
// The health-source table (sources.h). A later source adds its row above the
// end row; the dome's own readings (memory, loop, stacks, web, CPU, queues)
// are the core, judged in judge.h, not rows here.
// =============================================================================

#include "sources.h"

const DomeHealthSource kDomeHealthSources[] = {
    {nullptr, nullptr, nullptr, nullptr},
};
