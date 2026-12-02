#pragma once

// <windows.h> without the macros that clash with names used across the
// emulator (min/max, OVERFLOW, ...).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
