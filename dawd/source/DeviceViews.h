#pragma once

#include <cstdint>

namespace dawd
{
    // Counts every saved or deleted device view (ops/DeviceViews.cpp):
    // position carries it, so an open plugin card shows a change by an agent
    // at once — a device view changes no song version
    uint32_t deviceViewSeq();
}
