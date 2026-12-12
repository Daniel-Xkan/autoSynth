#pragma once

// Global operator new counter (defined in EngineTests.cpp), used to check that the audio
// callback never allocates.

#include <atomic>

namespace alloc_tracking
{
extern std::atomic<bool> trackAllocations;
extern std::atomic<int> allocationCount;
} // namespace alloc_tracking
