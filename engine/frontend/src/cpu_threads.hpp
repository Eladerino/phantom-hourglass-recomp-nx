// The CPU threads the program may use, for logs and bug reports.
#pragma once

#include <SDL3/SDL.h>

namespace ntr {

// SDL_GetNumLogicalCPUCores() everywhere but on Switch, where SDL3-nx's call never returns (Dec 5 2026 boot trace:
// the first Switch build to reach it hung there on a black screen, no sound). An application there runs on three
// cores (0-2), so that is the answer.
inline int cpu_threads() {
#ifdef __SWITCH__
    return 3;
#else
    return SDL_GetNumLogicalCPUCores();
#endif
}

}  // namespace ntr
