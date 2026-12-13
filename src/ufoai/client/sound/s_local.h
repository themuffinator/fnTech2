/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "../../ufoai_platform.h"
#include "../../common/common.h"

namespace ufoai {

typedef struct s_sample_s {
    char name[MAX_QPATH];
    int handle; /* fnTech2 qhandle_t from S_RegisterSound */
    int lastPlayed;
} s_sample_t;

typedef struct s_env_s {
    bool initialized;
    int sampleRepeatRate;
} s_env_t;

extern s_env_t s_env;

} // namespace ufoai
