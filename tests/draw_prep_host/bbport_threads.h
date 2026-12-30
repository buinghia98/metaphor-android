// Host stand-in (tests/test_draw_prep.cpp): no CPU sets on the Mac.
#pragma once
namespace BbThreads {
inline unsigned Available() { return 8; }
inline void MakeBackground() {}
} // namespace BbThreads
