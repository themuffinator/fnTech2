/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once

#include "../../ufoai_platform.h"
#include "r_image.h"

namespace ufoai {

#define STANDARD_3D_ZOOM 40.0f
#define EARTH_RADIUS 8192.0f
#define MOON_RADIUS 1024.0f
#define SUN_RADIUS 1024.0f

void R_Draw3DGlobe(const vec2_t pos, const vec2_t size, int day, int second, const vec3_t rotate, float zoom, const char* map, bool disableSolarRender, float ambient, bool overlayNation, bool overlayXVI, bool overlayRadar, image_t* r_xviTexture, image_t* r_radarTexture, bool renderNationGlow);
void R_Draw2DMapMarkers(const vec2_t screenPos, float direction, const char* model, int skin);
void R_Draw3DMapMarkers(const vec2_t nodePos, const vec2_t nodeSize, const vec3_t rotate, const vec2_t pos, float direction, float earthRadius, const char* model, int skin);
void R_DrawFlatGeoscape(const vec2_t nodePos, const vec2_t nodeSize, float p, float cx, float cy, float iz, const char* map, bool overlayNation, bool overlayXVI, bool overlayRadar, image_t* r_dayandnightTexture, image_t* r_xviTexture, image_t* r_radarTexture);
void R_DrawBloom(void);

} // namespace ufoai
