// Host stand-in: the page tracker's lock without the waits' statistics.
#pragma once
#include <mutex>
namespace BbFault { enum Kind { KindBufferRegion }; }
namespace Common { template <int> using SleepMutexOf = std::mutex; }
