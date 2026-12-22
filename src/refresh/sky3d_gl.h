/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "gl.h"

void GL_Sky3D_Init(void);
void GL_Sky3D_Shutdown(void);
void GL_Sky3D_BeginFrame(void);
void GL_Sky3D_ClearFaces(void);
/* False leaves this face with the stock sky renderer. */
bool GL_Sky3D_AddFace(const mface_t *face);
void GL_Sky3D_RenderScene(void);
bool GL_Sky3D_HasCollectedFaces(void);
