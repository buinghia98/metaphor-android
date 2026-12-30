// SPDX-License-Identifier: GPL-2.0-or-later
// Which title runs, for the few places of the graphics side that are only right for Bloodborne: the
// runtime's title profile decides (src/runtime_title.h).
#pragma once
#include "../../src/runtime_title.h"

inline bool title_is_bloodborne() { return runtime_title()->bloodborne_code != 0; }
