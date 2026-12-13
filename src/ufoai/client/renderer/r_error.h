/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
/* Zero-GL renderer error checking stub (fnTech2 owns GL/Vulkan diagnostics). */

#pragma once
#include "../../ufoai_platform.h"

namespace ufoai {

#ifndef R_CheckError
#define R_CheckError() ((void)0)
#endif

static inline void R_CheckErrorMessage(const char* /*file*/, int /*line*/, const char* /*function*/) {}

} // namespace ufoai
