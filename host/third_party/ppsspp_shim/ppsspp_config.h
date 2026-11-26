// psp-nou shim for PPSSPP's ppsspp_config.h (HOST-04). Only what NetInetConstants.cpp needs.
#pragma once
#define PPSSPP_PLATFORM(x) PPSSPP_PLATFORM_##x
#if defined(_WIN32)
#define PPSSPP_PLATFORM_WINDOWS 1
#else
#define PPSSPP_PLATFORM_WINDOWS 0
#endif
#define PPSSPP_PLATFORM_SWITCH 0
