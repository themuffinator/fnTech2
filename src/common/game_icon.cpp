/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
// Original procedural high-DPI RGBA emblems, installation icon extraction
// (for cl_gameIcon 2 with automatic remake fallback), and profile-themed
// system console palettes shared across the engine and launcher.

#include "common/game_icon.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

struct Color {
    float r, g, b, a;
};

enum class EmblemKind {
    App,
    Q2,
    Q2Demo,
    Q2Test,
    Q2RE,
    GravityBone,
    TFOL,
    AQtion,
    DDay,
    Paintball2,
    Kingpin,
    SiN,
    Heretic2,
    Daikatana,
    Anachronox,
    UfoAI,
    Q1,
    Q1RE,
    QW,
    SoF,
    Hexen2,
    HexenWorld,
    Kmq2
};

struct PaletteColors {
    Color bgTop;
    Color bgBot;
    Color accent;
    Color accent2;
    Color rim;
};

EmblemKind EmblemKindForProfile(const fntech2_game_profile_t *profile)
{
    if (!profile)
        return EmblemKind::App;
    switch (profile->id) {
    case FNTECH2_PROFILE_Q2:          return EmblemKind::Q2;
    case FNTECH2_PROFILE_Q2_DEMO:     return EmblemKind::Q2Demo;
    case FNTECH2_PROFILE_Q2_TEST:     return EmblemKind::Q2Test;
    case FNTECH2_PROFILE_Q2RE:        return EmblemKind::Q2RE;
    case FNTECH2_PROFILE_GRAVITYBONE: return EmblemKind::GravityBone;
    case FNTECH2_PROFILE_TFOL:        return EmblemKind::TFOL;
    case FNTECH2_PROFILE_AQTION:      return EmblemKind::AQtion;
    case FNTECH2_PROFILE_DDAY:        return EmblemKind::DDay;
    case FNTECH2_PROFILE_PAINTBALL2:  return EmblemKind::Paintball2;
    case FNTECH2_PROFILE_KINGPIN:     return EmblemKind::Kingpin;
    case FNTECH2_PROFILE_SIN:         return EmblemKind::SiN;
    case FNTECH2_PROFILE_HERETIC2:    return EmblemKind::Heretic2;
    case FNTECH2_PROFILE_DAIKATANA:   return EmblemKind::Daikatana;
    case FNTECH2_PROFILE_ANACHRONOX:  return EmblemKind::Anachronox;
    case FNTECH2_PROFILE_UFOAI:       return EmblemKind::UfoAI;
    case FNTECH2_PROFILE_Q1:          return EmblemKind::Q1;
    case FNTECH2_PROFILE_Q1RE:        return EmblemKind::Q1RE;
    case FNTECH2_PROFILE_QW:          return EmblemKind::QW;
    case FNTECH2_PROFILE_SOF:         return EmblemKind::SoF;
    case FNTECH2_PROFILE_HEXEN2:      return EmblemKind::Hexen2;
    case FNTECH2_PROFILE_HEXENWORLD:  return EmblemKind::HexenWorld;
    case FNTECH2_PROFILE_KMQ2:        return EmblemKind::Kmq2;
    default:                          return EmblemKind::App;
    }
}

PaletteColors GetPalette(EmblemKind kind)
{
    PaletteColors p{};
    switch (kind) {
    case EmblemKind::App:
        p.bgTop   = { 0.14f, 0.16f, 0.21f, 1.0f };
        p.bgBot   = { 0.08f, 0.09f, 0.13f, 1.0f };
        p.accent  = { 0.94f, 0.56f, 0.13f, 1.0f };
        p.accent2 = { 1.00f, 0.78f, 0.36f, 1.0f };
        p.rim     = { 0.94f, 0.56f, 0.13f, 0.45f };
        break;
    case EmblemKind::Q2:
        p.bgTop   = { 0.24f, 0.16f, 0.09f, 1.0f };
        p.bgBot   = { 0.10f, 0.07f, 0.05f, 1.0f };
        p.accent  = { 0.93f, 0.58f, 0.16f, 1.0f };
        p.accent2 = { 0.98f, 0.79f, 0.40f, 1.0f };
        p.rim     = { 0.93f, 0.58f, 0.16f, 0.50f };
        break;
    case EmblemKind::Q2Demo:
        p.bgTop   = { 0.20f, 0.17f, 0.12f, 1.0f };
        p.bgBot   = { 0.09f, 0.08f, 0.06f, 1.0f };
        p.accent  = { 0.85f, 0.65f, 0.28f, 1.0f };
        p.accent2 = { 0.95f, 0.83f, 0.52f, 1.0f };
        p.rim     = { 0.85f, 0.65f, 0.28f, 0.45f };
        break;
    case EmblemKind::Q2Test:
        p.bgTop   = { 0.14f, 0.19f, 0.16f, 1.0f };
        p.bgBot   = { 0.07f, 0.10f, 0.09f, 1.0f };
        p.accent  = { 0.46f, 0.84f, 0.56f, 1.0f };
        p.accent2 = { 0.76f, 0.95f, 0.80f, 1.0f };
        p.rim     = { 0.46f, 0.84f, 0.56f, 0.45f };
        break;
    case EmblemKind::Q2RE:
        p.bgTop   = { 0.12f, 0.17f, 0.24f, 1.0f };
        p.bgBot   = { 0.06f, 0.08f, 0.12f, 1.0f };
        p.accent  = { 0.96f, 0.66f, 0.18f, 1.0f };
        p.accent2 = { 0.36f, 0.78f, 0.98f, 1.0f };
        p.rim     = { 0.36f, 0.78f, 0.98f, 0.55f };
        break;
    case EmblemKind::GravityBone:
        p.bgTop   = { 0.12f, 0.17f, 0.28f, 1.0f };
        p.bgBot   = { 0.07f, 0.09f, 0.16f, 1.0f };
        p.accent  = { 0.94f, 0.36f, 0.24f, 1.0f };
        p.accent2 = { 0.96f, 0.86f, 0.62f, 1.0f };
        p.rim     = { 0.94f, 0.36f, 0.24f, 0.55f };
        break;
    case EmblemKind::TFOL:
        p.bgTop   = { 0.24f, 0.11f, 0.16f, 1.0f };
        p.bgBot   = { 0.10f, 0.06f, 0.11f, 1.0f };
        p.accent  = { 0.96f, 0.72f, 0.26f, 1.0f };
        p.accent2 = { 0.96f, 0.42f, 0.48f, 1.0f };
        p.rim     = { 0.96f, 0.72f, 0.26f, 0.55f };
        break;
    case EmblemKind::AQtion:
        p.bgTop   = { 0.16f, 0.14f, 0.16f, 1.0f };
        p.bgBot   = { 0.06f, 0.06f, 0.08f, 1.0f };
        p.accent  = { 0.90f, 0.20f, 0.18f, 1.0f };
        p.accent2 = { 0.86f, 0.90f, 0.94f, 1.0f };
        p.rim     = { 0.90f, 0.20f, 0.18f, 0.58f };
        break;
    case EmblemKind::DDay:
        p.bgTop   = { 0.18f, 0.22f, 0.13f, 1.0f };
        p.bgBot   = { 0.08f, 0.10f, 0.06f, 1.0f };
        p.accent  = { 0.93f, 0.91f, 0.82f, 1.0f };
        p.accent2 = { 0.84f, 0.70f, 0.34f, 1.0f };
        p.rim     = { 0.84f, 0.70f, 0.34f, 0.55f };
        break;
    case EmblemKind::Paintball2:
        p.bgTop   = { 0.10f, 0.16f, 0.26f, 1.0f };
        p.bgBot   = { 0.05f, 0.07f, 0.13f, 1.0f };
        p.accent  = { 0.18f, 0.82f, 0.98f, 1.0f };
        p.accent2 = { 0.98f, 0.78f, 0.16f, 1.0f };
        p.rim     = { 0.18f, 0.82f, 0.98f, 0.58f };
        break;
    case EmblemKind::Kingpin:
        p.bgTop   = { 0.22f, 0.08f, 0.09f, 1.0f };
        p.bgBot   = { 0.07f, 0.04f, 0.05f, 1.0f };
        p.accent  = { 0.92f, 0.20f, 0.18f, 1.0f };
        p.accent2 = { 0.96f, 0.76f, 0.28f, 1.0f };
        p.rim     = { 0.96f, 0.76f, 0.28f, 0.62f };
        break;
    case EmblemKind::SiN:
        p.bgTop   = { 0.24f, 0.08f, 0.08f, 1.0f };
        p.bgBot   = { 0.09f, 0.04f, 0.06f, 1.0f };
        p.accent  = { 0.95f, 0.22f, 0.18f, 1.0f };
        p.accent2 = { 0.98f, 0.78f, 0.26f, 1.0f };
        p.rim     = { 0.95f, 0.22f, 0.18f, 0.58f };
        break;
    case EmblemKind::Heretic2:
        p.bgTop   = { 0.09f, 0.20f, 0.15f, 1.0f };
        p.bgBot   = { 0.04f, 0.08f, 0.07f, 1.0f };
        p.accent  = { 0.24f, 0.86f, 0.48f, 1.0f };
        p.accent2 = { 0.92f, 0.76f, 0.34f, 1.0f };
        p.rim     = { 0.92f, 0.76f, 0.34f, 0.58f };
        break;
    case EmblemKind::Daikatana:
        p.bgTop   = { 0.07f, 0.19f, 0.14f, 1.0f };
        p.bgBot   = { 0.03f, 0.07f, 0.06f, 1.0f };
        p.accent  = { 0.22f, 0.88f, 0.46f, 1.0f };
        p.accent2 = { 0.95f, 0.82f, 0.34f, 1.0f };
        p.rim     = { 0.22f, 0.88f, 0.46f, 0.58f };
        break;
    case EmblemKind::Anachronox:
        p.bgTop   = { 0.08f, 0.13f, 0.24f, 1.0f };
        p.bgBot   = { 0.04f, 0.05f, 0.12f, 1.0f };
        p.accent  = { 0.16f, 0.84f, 0.92f, 1.0f };
        p.accent2 = { 0.98f, 0.72f, 0.22f, 1.0f };
        p.rim     = { 0.16f, 0.84f, 0.92f, 0.60f };
        break;
    case EmblemKind::UfoAI:
        p.bgTop   = { 0.06f, 0.16f, 0.19f, 1.0f };
        p.bgBot   = { 0.03f, 0.07f, 0.10f, 1.0f };
        p.accent  = { 0.22f, 0.90f, 0.54f, 1.0f };
        p.accent2 = { 0.68f, 0.96f, 0.88f, 1.0f };
        p.rim     = { 0.22f, 0.90f, 0.54f, 0.58f };
        break;
    case EmblemKind::Q1:
        p.bgTop   = { 0.26f, 0.16f, 0.10f, 1.0f };
        p.bgBot   = { 0.09f, 0.05f, 0.03f, 1.0f };
        p.accent  = { 0.76f, 0.45f, 0.20f, 1.0f };
        p.accent2 = { 0.94f, 0.74f, 0.44f, 1.0f };
        p.rim     = { 0.82f, 0.52f, 0.24f, 0.56f };
        break;
    case EmblemKind::Q1RE:
        p.bgTop   = { 0.16f, 0.18f, 0.24f, 1.0f };
        p.bgBot   = { 0.07f, 0.08f, 0.11f, 1.0f };
        p.accent  = { 0.86f, 0.55f, 0.22f, 1.0f };
        p.accent2 = { 0.96f, 0.82f, 0.48f, 1.0f };
        p.rim     = { 0.52f, 0.78f, 0.96f, 0.58f };
        break;
    case EmblemKind::QW:
        p.bgTop   = { 0.10f, 0.16f, 0.26f, 1.0f };
        p.bgBot   = { 0.04f, 0.07f, 0.13f, 1.0f };
        p.accent  = { 0.28f, 0.72f, 0.96f, 1.0f };
        p.accent2 = { 0.96f, 0.66f, 0.22f, 1.0f };
        p.rim     = { 0.28f, 0.72f, 0.96f, 0.62f };
        break;
    case EmblemKind::SoF:
        p.bgTop   = { 0.17f, 0.19f, 0.15f, 1.0f };
        p.bgBot   = { 0.07f, 0.08f, 0.07f, 1.0f };
        p.accent  = { 0.86f, 0.22f, 0.16f, 1.0f };
        p.accent2 = { 0.86f, 0.76f, 0.44f, 1.0f };
        p.rim     = { 0.86f, 0.22f, 0.16f, 0.58f };
        break;
    case EmblemKind::Hexen2:
        p.bgTop   = { 0.24f, 0.09f, 0.10f, 1.0f };
        p.bgBot   = { 0.09f, 0.04f, 0.05f, 1.0f };
        p.accent  = { 0.86f, 0.68f, 0.22f, 1.0f };
        p.accent2 = { 0.98f, 0.88f, 0.52f, 1.0f };
        p.rim     = { 0.86f, 0.24f, 0.22f, 0.60f };
        break;
    case EmblemKind::HexenWorld:
        p.bgTop   = { 0.14f, 0.08f, 0.24f, 1.0f };
        p.bgBot   = { 0.06f, 0.03f, 0.11f, 1.0f };
        p.accent  = { 0.86f, 0.28f, 0.22f, 1.0f };
        p.accent2 = { 0.98f, 0.84f, 0.42f, 1.0f };
        p.rim     = { 0.72f, 0.36f, 0.94f, 0.62f };
        break;
    case EmblemKind::Kmq2:
        p.bgTop   = { 0.10f, 0.16f, 0.24f, 1.0f };
        p.bgBot   = { 0.05f, 0.08f, 0.14f, 1.0f };
        p.accent  = { 0.96f, 0.58f, 0.16f, 1.0f };
        p.accent2 = { 0.42f, 0.80f, 0.98f, 1.0f };
        p.rim     = { 0.96f, 0.58f, 0.16f, 0.58f };
        break;
    }
    return p;
}

Color Blend(Color dst, Color src)
{
    const float a = src.a + dst.a * (1.0f - src.a);
    if (a <= 1e-5f) return { 0, 0, 0, 0 };
    return {
        (src.r * src.a + dst.r * dst.a * (1.0f - src.a)) / a,
        (src.g * src.a + dst.g * dst.a * (1.0f - src.a)) / a,
        (src.b * src.a + dst.b * dst.a * (1.0f - src.a)) / a,
        a
    };
}

Color Lerp(Color a, Color b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t
    };
}

float SdRoundedBox(float px, float py, float bx, float by, float r)
{
    const float qx = std::fabs(px) - bx + r;
    const float qy = std::fabs(py) - by + r;
    const float mx = std::max(qx, 0.0f);
    const float my = std::max(qy, 0.0f);
    return std::sqrt(mx * mx + my * my) + std::min(std::max(qx, qy), 0.0f) - r;
}

float SdCircle(float px, float py, float cx, float cy, float r)
{
    const float dx = px - cx;
    const float dy = py - cy;
    return std::sqrt(dx * dx + dy * dy) - r;
}

float SdSegment(float px, float py, float ax, float ay, float bx, float by, float r)
{
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = denom > 1e-6f ? std::clamp((pax * bax + pay * bay) / denom, 0.0f, 1.0f) : 0.0f;
    const float dx = pax - bax * h;
    const float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy) - r;
}

float SmoothAlpha(float d, float aa)
{
    return std::clamp(0.5f - d / aa, 0.0f, 1.0f);
}

Color SampleEmblem(EmblemKind kind, const PaletteColors &pal, float u, float v, float aa)
{
    const Color &bgTop = pal.bgTop;
    const Color &bgBot = pal.bgBot;
    const Color &accent = pal.accent;
    const Color &accent2 = pal.accent2;
    const Color &rim = pal.rim;

    const float plate = SdRoundedBox(u, v, 0.92f, 0.92f, 0.24f);
    const float plateAlpha = SmoothAlpha(plate, aa);
    if (plateAlpha <= 0.0f) return { 0, 0, 0, 0 };

    const float grad = std::clamp(0.5f * (v + 1.0f), 0.0f, 1.0f);
    Color out = Lerp(bgTop, bgBot, grad);
    out.a = plateAlpha;

    const float glow = std::max(0.0f, 1.0f - std::sqrt(u * u + (v + 0.35f) * (v + 0.35f)) * 0.85f);
    out = Blend(out, { accent.r, accent.g, accent.b, glow * 0.18f * plateAlpha });

    const float rimDist = std::fabs(plate + 0.04f) - 0.025f;
    out = Blend(out, { rim.r, rim.g, rim.b, rim.a * SmoothAlpha(rimDist, aa) * plateAlpha });

    if (kind == EmblemKind::GravityBone) {
        const float ring = std::fabs(SdCircle(u, v, 0.0f, -0.02f, 0.44f)) - 0.055f;
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(ring, aa) });
        const float core = SdCircle(u, v, 0.0f, -0.02f, 0.17f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(core, aa) });
        float br = 1.0f;
        br = std::min(br, SdSegment(u, v, -0.60f, -0.44f, -0.60f, -0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v, -0.60f, -0.60f, -0.44f, -0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v,  0.60f, -0.44f,  0.60f, -0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v,  0.60f, -0.60f,  0.44f, -0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v, -0.60f,  0.44f, -0.60f,  0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v, -0.60f,  0.60f, -0.44f,  0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v,  0.60f,  0.44f,  0.60f,  0.60f, 0.035f));
        br = std::min(br, SdSegment(u, v,  0.60f,  0.60f,  0.44f,  0.60f, 0.035f));
        out = Blend(out, { accent2.r, accent2.g, accent2.b, 0.90f * SmoothAlpha(br, aa) });
    } else if (kind == EmblemKind::TFOL) {
        const float disc = SdCircle(u, v, 0.0f, 0.0f, 0.62f);
        out = Blend(out, { 0.08f, 0.08f, 0.10f, SmoothAlpha(disc, aa) });
        const float groove1 = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.50f)) - 0.015f;
        const float groove2 = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.40f)) - 0.015f;
        out = Blend(out, { 0.35f, 0.32f, 0.38f, 0.7f * SmoothAlpha(std::min(groove1, groove2), aa) });
        const float label = SdCircle(u, v, 0.0f, 0.0f, 0.27f);
        const Color labelCol = v < 0.0f ? accent : accent2;
        out = Blend(out, { labelCol.r, labelCol.g, labelCol.b, SmoothAlpha(label, aa) });
        const float spindle = SdCircle(u, v, 0.0f, 0.0f, 0.085f);
        out = Blend(out, { bgBot.r, bgBot.g, bgBot.b, SmoothAlpha(spindle, aa) });
        const float sheen = SdSegment(u, v, -0.45f, -0.45f, -0.24f, -0.24f, 0.025f);
        out = Blend(out, { 1.0f, 0.96f, 0.88f, 0.45f * SmoothAlpha(sheen, aa) });
    } else if (kind == EmblemKind::AQtion) {
        const float outerRing = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.54f)) - 0.055f;
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(outerRing, aa) });
        float cross = 1.0f;
        cross = std::min(cross, SdSegment(u, v, -0.66f,  0.00f, -0.22f,  0.00f, 0.036f));
        cross = std::min(cross, SdSegment(u, v,  0.22f,  0.00f,  0.66f,  0.00f, 0.036f));
        cross = std::min(cross, SdSegment(u, v,  0.00f, -0.66f,  0.00f, -0.22f, 0.036f));
        cross = std::min(cross, SdSegment(u, v,  0.00f,  0.22f,  0.00f,  0.66f, 0.036f));
        out = Blend(out, { accent2.r, accent2.g, accent2.b, 0.94f * SmoothAlpha(cross, aa) });
        const float laserGlow = SdCircle(u, v, 0.0f, 0.0f, 0.16f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.42f * SmoothAlpha(laserGlow, aa) });
        const float laserDot = SdCircle(u, v, 0.0f, 0.0f, 0.085f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(laserDot, aa) });
    } else if (kind == EmblemKind::DDay) {
        const float ring = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.56f)) - 0.055f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.94f * SmoothAlpha(ring, aa) });
        const float px = u;
        const float py = -v;
        const float len = std::sqrt(px * px + py * py);
        constexpr float kTwoPi = 6.283185307f;
        constexpr float kSector = kTwoPi * 0.2f;
        // Precomputed 5-point star edge normal for ax=0, ay=0.45, bx=0.175*sin(pi/5), by=0.175*cos(pi/5)
        constexpr float kAy = 0.45f;
        constexpr float kNx = 0.9510565f;
        constexpr float kNy = 0.3090170f;
        const float ang = std::atan2(px, py);
        const float folded = std::fabs(std::fmod(ang + kTwoPi + kSector * 0.5f, kSector) - kSector * 0.5f);
        const float qx = len * std::sin(folded);
        const float qy = len * std::cos(folded);
        const float starDist = qx * kNx + (qy - kAy) * kNy;
        const Color starCol = Lerp(accent, accent2, grad * 0.35f);
        out = Blend(out, { starCol.r, starCol.g, starCol.b, SmoothAlpha(starDist, aa) });
    } else if (kind == EmblemKind::Paintball2) {
        const Color redPaint = { 0.96f, 0.22f, 0.28f, 1.0f };
        const float splatCore = SdCircle(u, v, 0.0f, 0.02f, 0.34f);
        float droplets = 1.0f;
        droplets = std::min(droplets, SdCircle(u, v, -0.44f, -0.34f, 0.11f));
        droplets = std::min(droplets, SdCircle(u, v,  0.46f, -0.28f, 0.09f));
        droplets = std::min(droplets, SdCircle(u, v,  0.40f,  0.38f, 0.12f));
        droplets = std::min(droplets, SdCircle(u, v, -0.40f,  0.36f, 0.08f));
        droplets = std::min(droplets, SdCircle(u, v,  0.04f, -0.52f, 0.08f));
        droplets = std::min(droplets, SdSegment(u, v, -0.22f, -0.16f, -0.40f, -0.30f, 0.045f));
        droplets = std::min(droplets, SdSegment(u, v,  0.22f,  0.18f,  0.38f,  0.34f, 0.050f));
        droplets = std::min(droplets, SdSegment(u, v,  0.22f, -0.14f,  0.42f, -0.25f, 0.038f));
        const float splat = std::min(splatCore, droplets);
        const Color splatCol = (u + v > 0.0f) ? accent : redPaint;
        out = Blend(out, { splatCol.r, splatCol.g, splatCol.b, 0.92f * SmoothAlpha(splat, aa) });
        const float ball = SdCircle(u, v, 0.0f, 0.02f, 0.22f);
        const Color ballCol = Lerp(accent2, { 1.0f, 0.96f, 0.65f, 1.0f }, std::clamp(0.5f - (u + v) * 0.6f, 0.0f, 1.0f));
        out = Blend(out, { ballCol.r, ballCol.g, ballCol.b, SmoothAlpha(ball, aa) });
        const float spec = SdCircle(u, v, -0.07f, -0.05f, 0.055f);
        out = Blend(out, { 1.0f, 1.0f, 1.0f, 0.72f * SmoothAlpha(spec, aa) });
    } else if (kind == EmblemKind::Kingpin) {
        // Art-deco noir crown + brass crest bar + crimson jewel (Kingpin: Life of Crime)
        float crown = 1.0f;
        crown = std::min(crown, SdSegment(u, v, -0.52f,  0.32f,  0.52f,  0.32f, 0.068f));
        crown = std::min(crown, SdSegment(u, v, -0.52f,  0.30f, -0.56f, -0.24f, 0.058f));
        crown = std::min(crown, SdSegment(u, v, -0.56f, -0.24f, -0.22f,  0.04f, 0.055f));
        crown = std::min(crown, SdSegment(u, v, -0.22f,  0.04f,  0.00f, -0.44f, 0.062f));
        crown = std::min(crown, SdSegment(u, v,  0.00f, -0.44f,  0.22f,  0.04f, 0.062f));
        crown = std::min(crown, SdSegment(u, v,  0.22f,  0.04f,  0.56f, -0.24f, 0.055f));
        crown = std::min(crown, SdSegment(u, v,  0.56f, -0.24f,  0.52f,  0.30f, 0.058f));
        const Color gold = Lerp(accent2, { 0.74f, 0.48f, 0.14f, 1.0f }, grad * 0.75f);
        out = Blend(out, { gold.r, gold.g, gold.b, SmoothAlpha(crown, aa) });
        float tips = SdCircle(u, v, 0.00f, -0.48f, 0.085f);
        tips = std::min(tips, SdCircle(u, v, -0.57f, -0.28f, 0.070f));
        tips = std::min(tips, SdCircle(u, v,  0.57f, -0.28f, 0.070f));
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(tips, aa) });
        const float jewel = SdCircle(u, v, 0.00f, 0.16f, 0.105f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(jewel, aa) });
        const float bar = SdSegment(u, v, -0.46f, 0.50f, 0.46f, 0.50f, 0.042f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.90f * SmoothAlpha(bar, aa) });
    } else if (kind == EmblemKind::SiN) {
        // SiN (1998) corporate crimson-gold mutagenic chevron ring + bold angular S-blade
        const float ring = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.58f)) - 0.050f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.90f * SmoothAlpha(ring, aa) });
        float sShape = 1.0f;
        sShape = std::min(sShape, SdSegment(u, v,  0.30f, -0.36f, -0.22f, -0.36f, 0.072f));
        sShape = std::min(sShape, SdSegment(u, v, -0.22f, -0.36f, -0.28f, -0.04f, 0.072f));
        sShape = std::min(sShape, SdSegment(u, v, -0.28f, -0.04f,  0.28f,  0.04f, 0.072f));
        sShape = std::min(sShape, SdSegment(u, v,  0.28f,  0.04f,  0.22f,  0.36f, 0.072f));
        sShape = std::min(sShape, SdSegment(u, v,  0.22f,  0.36f, -0.30f,  0.36f, 0.072f));
        const Color sCol = Lerp(accent2, accent, grad * 0.45f);
        out = Blend(out, { sCol.r, sCol.g, sCol.b, SmoothAlpha(sShape, aa) });
    } else if (kind == EmblemKind::Heretic2) {
        // Heretic II Sidhe emblem: gilded trident/sword-staff + glowing emerald arcane orb
        const float shaft = SdSegment(u, v, 0.0f, -0.58f, 0.0f, 0.64f, 0.058f);
        const float prongL = SdSegment(u, v, -0.34f, -0.52f, -0.24f, -0.06f, 0.052f);
        const float prongR = SdSegment(u, v,  0.34f, -0.52f,  0.24f, -0.06f, 0.052f);
        const float arc = SdSegment(u, v, -0.24f, -0.06f, 0.24f, -0.06f, 0.052f);
        const float guard = SdSegment(u, v, -0.22f, 0.34f, 0.22f, 0.34f, 0.044f);
        float metal = std::min(shaft, std::min(std::min(prongL, prongR), std::min(arc, guard)));
        const Color goldCol = Lerp(accent2, { 0.68f, 0.48f, 0.16f, 1.0f }, grad);
        out = Blend(out, { goldCol.r, goldCol.g, goldCol.b, SmoothAlpha(metal, aa) });
        const float aura = SdCircle(u, v, 0.0f, -0.22f, 0.26f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.34f * SmoothAlpha(aura, aa) });
        const float orb = SdCircle(u, v, 0.0f, -0.22f, 0.135f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(orb, aa) });
        const float spec = SdCircle(u, v, -0.04f, -0.26f, 0.045f);
        out = Blend(out, { 0.85f, 1.0f, 0.90f, 0.85f * SmoothAlpha(spec, aa) });
    } else if (kind == EmblemKind::Daikatana) {
        // Forged katana blade slicing diagonally + golden tsuba guard + emerald chrono-ring
        const float ring = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.52f)) - 0.036f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.75f * SmoothAlpha(ring, aa) });
        const float bladeGlow = SdSegment(u, v, -0.26f, 0.26f, 0.54f, -0.54f, 0.095f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.28f * SmoothAlpha(bladeGlow, aa) });
        const float blade = SdSegment(u, v, -0.24f, 0.24f, 0.52f, -0.52f, 0.048f);
        const Color steel = Lerp({ 0.80f, 0.94f, 0.88f, 1.0f }, { 0.98f, 1.0f, 0.98f, 1.0f },
                                 std::clamp(0.5f + (u - v) * 0.5f, 0.0f, 1.0f));
        out = Blend(out, { steel.r, steel.g, steel.b, SmoothAlpha(blade, aa) });
        const float hilt = SdSegment(u, v, -0.54f, 0.54f, -0.26f, 0.26f, 0.046f);
        out = Blend(out, { 0.16f, 0.18f, 0.17f, SmoothAlpha(hilt, aa) });
        const float tsuba = SdSegment(u, v, -0.37f, 0.15f, -0.15f, 0.37f, 0.038f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(tsuba, aa) });
        const float pommel = SdCircle(u, v, -0.54f, 0.54f, 0.065f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(pommel, aa) });
    } else if (kind == EmblemKind::Anachronox) {
        // Anachronox MysTech hexagonal orbital ring + radiant planetoid core
        const float ax = std::fabs(u), ay = std::fabs(v);
        const float hexOuter = std::max(ax * 0.8660254f + ay * 0.5f, ay) - 0.58f;
        const float hexRing = std::fabs(hexOuter) - 0.052f;
        const Color ringCol = Lerp(accent, accent2, grad * 0.45f);
        out = Blend(out, { ringCol.r, ringCol.g, ringCol.b, SmoothAlpha(hexRing, aa) });
        float diag = SdSegment(u, v, -0.50f,  0.34f,  0.50f, -0.34f, 0.036f);
        diag = std::min(diag, SdSegment(u, v, -0.50f, -0.34f,  0.50f,  0.34f, 0.036f));
        out = Blend(out, { accent.r, accent.g, accent.b, 0.72f * SmoothAlpha(diag, aa) });
        const float halo = SdCircle(u, v, 0.0f, 0.0f, 0.30f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.32f * SmoothAlpha(halo, aa) });
        const float orb = SdCircle(u, v, 0.0f, 0.0f, 0.21f);
        const Color orbCol = Lerp(accent2, { 1.0f, 0.94f, 0.70f, 1.0f },
                                  std::clamp(0.55f - (u + v) * 0.7f, 0.0f, 1.0f));
        out = Blend(out, { orbCol.r, orbCol.g, orbCol.b, SmoothAlpha(orb, aa) });
    } else if (kind == EmblemKind::UfoAI) {
        // Tactical radar rings + glowing alien saucer silhouette + emerald tractor beam
        const float ring1 = std::fabs(SdCircle(u, v, 0.0f, 0.05f, 0.58f)) - 0.020f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.35f * SmoothAlpha(ring1, aa) });
        if (v > 0.02f && v < 0.64f) {
            const float halfW = 0.10f + (v - 0.02f) * 0.45f;
            const float beamAlpha = SmoothAlpha(std::fabs(u) - halfW, aa) * (1.0f - (v - 0.02f) / 0.66f);
            out = Blend(out, { accent.r, accent.g, accent.b, 0.36f * beamAlpha });
        }
        // Upper glass dome
        const float dome = SdCircle(u * 1.15f, (v + 0.14f) * 1.45f, 0.0f, 0.0f, 0.36f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(dome, aa) });
        // Wide metallic saucer hull
        const float hull = SdCircle(u * 0.85f, (v + 0.02f) * 2.75f, 0.0f, 0.0f, 0.54f);
        const Color hullCol = Lerp({ 0.72f, 0.82f, 0.86f, 1.0f }, { 0.28f, 0.40f, 0.46f, 1.0f },
                                   std::clamp((v + 0.18f) * 2.5f, 0.0f, 1.0f));
        out = Blend(out, { hullCol.r, hullCol.g, hullCol.b, SmoothAlpha(hull, aa) });
        // Three glowing green hull portholes
        float lights = 1.0f;
        lights = std::min(lights, SdCircle(u, v, -0.32f, -0.02f, 0.055f));
        lights = std::min(lights, SdCircle(u, v,  0.00f,  0.01f, 0.060f));
        lights = std::min(lights, SdCircle(u, v,  0.32f, -0.02f, 0.055f));
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(lights, aa) });
    } else if (kind == EmblemKind::Q1 || kind == EmblemKind::Q1RE) {
        const float arcDist = std::fabs(SdCircle(u, v, 0.0f, -0.05f, 0.52f)) - 0.095f;
        const float topCut = (v < -0.25f && std::fabs(u) < 0.30f) ? 1.0f : 0.0f;
        if (topCut < 0.5f) {
            const Color arcCol = Lerp(accent2, accent, grad);
            out = Blend(out, { arcCol.r, arcCol.g, arcCol.b, SmoothAlpha(arcDist, aa) });
        }
        const float nailRadius = std::clamp(0.095f - (v + 0.35f) * 0.055f, 0.025f, 0.10f);
        const float nail = SdSegment(u, v, 0.0f, -0.34f, 0.0f, 0.68f, nailRadius);
        const float nailCap = SdSegment(u, v, -0.14f, -0.34f, 0.14f, -0.34f, 0.045f);
        const float spike = std::min(nail, nailCap);
        const Color spikeCol = Lerp(accent2, accent, std::clamp((v + 0.4f) * 0.7f, 0.0f, 1.0f));
        out = Blend(out, { spikeCol.r, spikeCol.g, spikeCol.b, SmoothAlpha(spike, aa) });
        if (kind == EmblemKind::Q1RE) {
            const float halo = std::fabs(SdCircle(u, v, 0.0f, -0.05f, 0.64f)) - 0.024f;
            out = Blend(out, { rim.r, rim.g, rim.b, 0.65f * SmoothAlpha(halo, aa) });
        }
    } else if (kind == EmblemKind::SoF) {
        // Soldier of Fortune: tactical brass dog-tag shield + crimson sniper reticle
        const float tag = SdRoundedBox(u, v, 0.36f, 0.52f, 0.14f);
        const float tagRim = std::fabs(tag) - 0.032f;
        const Color plateCol = Lerp({ 0.28f, 0.31f, 0.25f, 1.0f }, { 0.15f, 0.17f, 0.14f, 1.0f }, grad);
        out = Blend(out, { plateCol.r, plateCol.g, plateCol.b, 0.92f * SmoothAlpha(tag, aa) });
        out = Blend(out, { accent2.r, accent2.g, accent2.b, 0.95f * SmoothAlpha(tagRim, aa) });
        const float notch = SdCircle(u, v, 0.0f, -0.36f, 0.055f);
        out = Blend(out, { bgBot.r, bgBot.g, bgBot.b, SmoothAlpha(notch, aa) });
        const float scopeRing = std::fabs(SdCircle(u, v, 0.0f, 0.08f, 0.30f)) - 0.038f;
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(scopeRing, aa) });
        float reticle = 1.0f;
        reticle = std::min(reticle, SdSegment(u, v, -0.44f, 0.08f, -0.14f, 0.08f, 0.026f));
        reticle = std::min(reticle, SdSegment(u, v,  0.14f, 0.08f,  0.44f, 0.08f, 0.026f));
        reticle = std::min(reticle, SdSegment(u, v,  0.00f, -0.30f, 0.00f, -0.06f, 0.026f));
        reticle = std::min(reticle, SdSegment(u, v,  0.00f,  0.22f, 0.00f,  0.48f, 0.026f));
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(reticle, aa) });
        const float centerDot = SdCircle(u, v, 0.0f, 0.08f, 0.055f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(centerDot, aa) });
    } else if (kind == EmblemKind::QW) {
        // QuakeWorld emblem: glowing globe meridians + iconic amber Quake nail
        const float globeRing = std::fabs(SdCircle(u, v, 0.0f, -0.02f, 0.54f)) - 0.042f;
        const float equator = SdSegment(u, v, -0.52f, -0.02f, 0.52f, -0.02f, 0.024f);
        const float meridianL = std::fabs(SdCircle(u - 0.30f, v, 0.0f, -0.02f, 0.58f)) - 0.022f;
        const float meridianR = std::fabs(SdCircle(u + 0.30f, v, 0.0f, -0.02f, 0.58f)) - 0.022f;
        const float insideGlobe = SdCircle(u, v, 0.0f, -0.02f, 0.54f);
        float globe = globeRing;
        if (insideGlobe < 0.02f) {
            globe = std::min({ globe, equator, meridianL, meridianR });
        }
        out = Blend(out, { accent.r, accent.g, accent.b, 0.85f * SmoothAlpha(globe, aa) });
        const float arc = std::fabs(SdCircle(u, v, 0.0f, -0.08f, 0.40f)) - 0.068f;
        if (!(v < -0.26f && std::fabs(u) < 0.24f)) {
            out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(arc, aa) });
        }
        const float nail = SdSegment(u, v, 0.0f, -0.32f, 0.0f, 0.56f, 0.068f);
        const float tip  = SdSegment(u, v, 0.0f,  0.46f, 0.0f, 0.64f, 0.036f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(std::min(nail, tip), aa) });
    } else if (kind == EmblemKind::Hexen2) {
        // Stylized medieval Serpent Rider "H2" crest: gothic twin pillars + cross-trident + crimson diamond
        const float shieldRing = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.60f)) - 0.045f;
        out = Blend(out, { rim.r, rim.g, rim.b, 0.85f * SmoothAlpha(shieldRing, aa) });
        const float leftPillar  = SdSegment(u, v, -0.26f, -0.44f, -0.26f, 0.46f, 0.075f);
        const float rightPillar = SdSegment(u, v,  0.26f, -0.44f,  0.26f, 0.46f, 0.075f);
        const float crossBar    = SdSegment(u, v, -0.26f, -0.02f,  0.26f, -0.02f, 0.065f);
        const float crownL      = SdSegment(u, v, -0.34f, -0.44f, -0.18f, -0.44f, 0.042f);
        const float crownR      = SdSegment(u, v,  0.18f, -0.44f,  0.34f, -0.44f, 0.042f);
        const float glyph = std::min({ leftPillar, rightPillar, crossBar, crownL, crownR });
        const Color glyphCol = Lerp(accent2, accent, grad);
        out = Blend(out, { glyphCol.r, glyphCol.g, glyphCol.b, SmoothAlpha(glyph, aa) });
        const float gem = (std::fabs(u) + std::fabs(v + 0.02f)) - 0.14f;
        out = Blend(out, { 0.92f, 0.16f, 0.18f, 0.95f * SmoothAlpha(gem, aa) });
    } else if (kind == EmblemKind::HexenWorld) {
        // HexenWorld emblem: arcane globe ring + gothic golden H pillars + crimson Siege diamond
        const float globeRing = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.58f)) - 0.042f;
        const float equator   = SdSegment(u, v, -0.56f, 0.0f, 0.56f, 0.0f, 0.022f);
        const float meridianL = std::fabs(SdCircle(u - 0.32f, v, 0.0f, 0.0f, 0.60f)) - 0.020f;
        const float meridianR = std::fabs(SdCircle(u + 0.32f, v, 0.0f, 0.0f, 0.60f)) - 0.020f;
        const float insideGlobe = SdCircle(u, v, 0.0f, 0.0f, 0.58f);
        float globe = globeRing;
        if (insideGlobe < 0.02f) {
            globe = std::min({ globe, equator, meridianL, meridianR });
        }
        out = Blend(out, { rim.r, rim.g, rim.b, 0.82f * SmoothAlpha(globe, aa) });
        const float leftPillar  = SdSegment(u, v, -0.25f, -0.40f, -0.25f, 0.42f, 0.068f);
        const float rightPillar = SdSegment(u, v,  0.25f, -0.40f,  0.25f, 0.42f, 0.068f);
        const float crossBar    = SdSegment(u, v, -0.25f,  0.00f,  0.25f, 0.00f, 0.058f);
        const float crownL      = SdSegment(u, v, -0.33f, -0.40f, -0.17f, -0.40f, 0.038f);
        const float crownR      = SdSegment(u, v,  0.17f, -0.40f,  0.33f, -0.40f, 0.038f);
        const float glyph = std::min({ leftPillar, rightPillar, crossBar, crownL, crownR });
        const Color glyphCol = Lerp(accent2, accent, grad * 0.45f);
        out = Blend(out, { glyphCol.r, glyphCol.g, glyphCol.b, SmoothAlpha(glyph, aa) });
        const float gem = (std::fabs(u) + std::fabs(v)) - 0.14f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.96f * SmoothAlpha(gem, aa) });
    } else if (kind == EmblemKind::Kmq2) {
        // KMQuake2 / Lazarus emblem: twin Q2 blades framed by an armored arc & cyan crown chevron
        const float outerArc = std::fabs(SdCircle(u, v, 0.0f, -0.02f, 0.56f)) - 0.068f;
        if (!(v < -0.28f && std::fabs(u) < 0.30f)) {
            const Color arcCol = Lerp(accent2, accent, grad);
            out = Blend(out, { arcCol.r, arcCol.g, arcCol.b, SmoothAlpha(outerArc, aa) });
        }
        const float chevL = SdSegment(u, v, -0.26f, -0.44f, 0.0f, -0.60f, 0.052f);
        const float chevR = SdSegment(u, v,  0.0f, -0.60f, 0.26f, -0.44f, 0.052f);
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(std::min(chevL, chevR), aa) });
        const float p1 = SdSegment(u, v, -0.15f, -0.34f, -0.15f, 0.52f, 0.072f);
        const float p2 = SdSegment(u, v,  0.15f, -0.34f,  0.15f, 0.52f, 0.072f);
        const Color pCol = Lerp(accent, accent2, 0.30f);
        out = Blend(out, { pCol.r, pCol.g, pCol.b, SmoothAlpha(std::min(p1, p2), aa) });
    } else {
        const float arcDist = std::fabs(SdCircle(u, v, 0.0f, -0.06f, 0.52f)) - 0.085f;
        const float topCut = (v < -0.26f && std::fabs(u) < 0.28f) ? 1.0f : 0.0f;
        if (topCut < 0.5f) {
            const Color arcCol = Lerp(accent2, accent, grad);
            out = Blend(out, { arcCol.r, arcCol.g, arcCol.b, SmoothAlpha(arcDist, aa) });
        }
        const float p1 = SdSegment(u, v, -0.15f, -0.46f, -0.15f, 0.52f, 0.075f);
        const float p2 = SdSegment(u, v,  0.15f, -0.46f,  0.15f, 0.52f, 0.075f);
        const float pillars = std::min(p1, p2);
        const Color pCol = (kind == EmblemKind::Q2RE) ? Lerp(accent2, accent, grad) : accent2;
        out = Blend(out, { pCol.r, pCol.g, pCol.b, SmoothAlpha(pillars, aa) });

        if (kind == EmblemKind::App) {
            const float bar = SdSegment(u, v, -0.34f, -0.52f, 0.34f, -0.52f, 0.045f);
            out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(bar, aa) });
        }
    }

    out.a *= plateAlpha;
    return out;
}

void RenderProceduralRGBA(EmblemKind kind, int size, uint8_t *out_rgba)
{
    const PaletteColors pal = GetPalette(kind);
    const float aa = 2.4f / static_cast<float>(size);
    const float invSize = 1.0f / static_cast<float>(size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            float r = 0, g = 0, b = 0, a = 0;
            for (int sy = 0; sy < 2; ++sy) {
                for (int sx = 0; sx < 2; ++sx) {
                    const float u = ((static_cast<float>(x) + 0.25f + 0.5f * sx) * invSize) * 2.0f - 1.0f;
                    const float v = ((static_cast<float>(y) + 0.25f + 0.5f * sy) * invSize) * 2.0f - 1.0f;
                    const Color c = SampleEmblem(kind, pal, u, v, aa);
                    r += c.r * c.a;
                    g += c.g * c.a;
                    b += c.b * c.a;
                    a += c.a;
                }
            }
            a *= 0.25f;
            if (a > 1e-5f) {
                r = std::clamp((r * 0.25f) / a, 0.0f, 1.0f);
                g = std::clamp((g * 0.25f) / a, 0.0f, 1.0f);
                b = std::clamp((b * 0.25f) / a, 0.0f, 1.0f);
            } else {
                r = g = b = 0.0f;
            }
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4u;
            out_rgba[idx + 0] = static_cast<uint8_t>(std::lround(r * 255.0f));
            out_rgba[idx + 1] = static_cast<uint8_t>(std::lround(g * 255.0f));
            out_rgba[idx + 2] = static_cast<uint8_t>(std::lround(b * 255.0f));
            out_rgba[idx + 3] = static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
        }
    }
}

#ifdef _WIN32
std::wstring Utf8ToWide(const std::string &utf8)
{
    if (utf8.empty())
        return {};
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.c_str(), -1, NULL, 0);
    if (needed <= 0)
        needed = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, NULL, 0);
    if (needed <= 1)
        return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), needed) <= 0)
        return {};
    return out;
}

bool ExtractWin32IconToRGBA(HICON hicon, int target_size, uint8_t *out_rgba)
{
    if (!hicon || target_size <= 0 || !out_rgba)
        return false;

    ICONINFO info{};
    if (!GetIconInfo(hicon, &info))
        return false;

    bool ok = false;
    BITMAP bm{};
    HBITMAP ref_bmp = info.hbmColor ? info.hbmColor : info.hbmMask;
    if (ref_bmp && GetObjectW(ref_bmp, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        int src_w = bm.bmWidth;
        int src_h = info.hbmColor ? bm.bmHeight : (bm.bmHeight / 2);
        if (src_w > 0 && src_h > 0 && src_w <= 1024 && src_h <= 1024) {
            HDC screen_dc = GetDC(NULL);
            HDC mem_dc = screen_dc ? CreateCompatibleDC(screen_dc) : NULL;
            if (screen_dc && mem_dc) {
                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = target_size;
                bi.bmiHeader.biHeight = -target_size; // top-down
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;

                void *bits = NULL;
                HBITMAP dib = CreateDIBSection(screen_dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
                if (dib && bits) {
                    HGDIOBJ old_obj = SelectObject(mem_dc, dib);
                    const size_t pixels = static_cast<size_t>(target_size) * static_cast<size_t>(target_size);
                    std::memset(bits, 0, pixels * 4u);
                    if (DrawIconEx(mem_dc, 0, 0, hicon, target_size, target_size, 0, NULL, DI_NORMAL)) {
                        const uint8_t *bgra = static_cast<const uint8_t *>(bits);
                        bool has_alpha = false;
                        bool has_color = false;
                        for (size_t i = 0; i < pixels; ++i) {
                            if (bgra[i * 4 + 3] != 0) has_alpha = true;
                            if (bgra[i * 4 + 0] || bgra[i * 4 + 1] || bgra[i * 4 + 2]) has_color = true;
                        }
                        if (has_alpha) {
                            // DrawIconEx(DI_NORMAL) on a zeroed 32bpp DIB produces premultiplied RGB;
                            // un-premultiply back to straight RGBA expected by SDL / ImGui / renderers.
                            for (size_t i = 0; i < pixels; ++i) {
                                const uint8_t a = bgra[i * 4 + 3];
                                if (a == 255) {
                                    out_rgba[i * 4 + 0] = bgra[i * 4 + 2];
                                    out_rgba[i * 4 + 1] = bgra[i * 4 + 1];
                                    out_rgba[i * 4 + 2] = bgra[i * 4 + 0];
                                    out_rgba[i * 4 + 3] = 255;
                                } else if (a > 0) {
                                    out_rgba[i * 4 + 0] = static_cast<uint8_t>(std::min<unsigned>(255u, (static_cast<unsigned>(bgra[i * 4 + 2]) * 255u + a / 2u) / a));
                                    out_rgba[i * 4 + 1] = static_cast<uint8_t>(std::min<unsigned>(255u, (static_cast<unsigned>(bgra[i * 4 + 1]) * 255u + a / 2u) / a));
                                    out_rgba[i * 4 + 2] = static_cast<uint8_t>(std::min<unsigned>(255u, (static_cast<unsigned>(bgra[i * 4 + 0]) * 255u + a / 2u) / a));
                                    out_rgba[i * 4 + 3] = a;
                                } else {
                                    out_rgba[i * 4 + 0] = 0;
                                    out_rgba[i * 4 + 1] = 0;
                                    out_rgba[i * 4 + 2] = 0;
                                    out_rgba[i * 4 + 3] = 0;
                                }
                            }
                            ok = true;
                        } else if (has_color) {
                            // Classic 1/4/8/24-bit icon without an alpha channel: capture color first,
                            // then extract exact transparency from the icon's AND mask via DI_MASK so
                            // opaque black pixels (0,0,0) stay opaque.
                            for (size_t i = 0; i < pixels; ++i) {
                                out_rgba[i * 4 + 0] = bgra[i * 4 + 2];
                                out_rgba[i * 4 + 1] = bgra[i * 4 + 1];
                                out_rgba[i * 4 + 2] = bgra[i * 4 + 0];
                                out_rgba[i * 4 + 3] = 255;
                            }
                            std::memset(bits, 0xFF, pixels * 4u);
                            bool applied_mask = false;
                            if (DrawIconEx(mem_dc, 0, 0, hicon, target_size, target_size, 0, NULL, DI_MASK)) {
                                size_t opaque_count = 0;
                                for (size_t i = 0; i < pixels; ++i) {
                                    if (bgra[i * 4 + 0] < 128)
                                        ++opaque_count;
                                }
                                if (opaque_count > 0) {
                                    for (size_t i = 0; i < pixels; ++i) {
                                        if (bgra[i * 4 + 0] >= 128) {
                                            out_rgba[i * 4 + 0] = 0;
                                            out_rgba[i * 4 + 1] = 0;
                                            out_rgba[i * 4 + 2] = 0;
                                            out_rgba[i * 4 + 3] = 0;
                                        }
                                    }
                                    applied_mask = true;
                                }
                            }
                            if (!applied_mask) {
                                for (size_t i = 0; i < pixels; ++i) {
                                    if (!out_rgba[i * 4 + 0] && !out_rgba[i * 4 + 1] && !out_rgba[i * 4 + 2])
                                        out_rgba[i * 4 + 3] = 0;
                                }
                            }
                            ok = true;
                        }
                    }
                    SelectObject(mem_dc, old_obj);
                    DeleteObject(dib);
                }
            }
            if (mem_dc) DeleteDC(mem_dc);
            if (screen_dc) ReleaseDC(NULL, screen_dc);
        }
    }

    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    return ok;
}

bool TryLoadInstallIconRGBA(const fntech2_game_profile_t *profile, const char *install_dir,
                            int size, uint8_t *out_rgba)
{
    if (!profile || !install_dir || !install_dir[0])
        return false;

    static const char *const kQ2Candidates[] = { "quake2.exe", "q2.ico", "quake2.ico", NULL };
    static const char *const kQ2TestCandidates[] = { "q2test.exe", "quake2.exe", NULL };
    static const char *const kQ2RECandidates[] = { "quake2ex_steam.exe", "quake2ex_gog.exe", "quake2ex_ms.exe", "quake2ex.exe", NULL };
    static const char *const kKmq2Candidates[] = { "kmquake2.exe", "kmq2.exe", "quake2.exe", "kmquake2.ico", "quake2.ico", NULL };
    static const char *const kQ1Candidates[] = { "winquake.exe", "glquake.exe", "quake.ico", NULL };
    static const char *const kQ1RECandidates[] = { "Quake_x64_steam.exe", "Quake_x64_gog.exe", "Quake_x64_ms.exe", "quake_x64.exe", NULL };
    static const char *const kQWCandidates[] = { "qwcl2.ico", "glqwcl.exe", "qwcl.exe", "ezquake.exe", "fteqw64.exe", "quake.ico", NULL };
    static const char *const kHexen2Candidates[] = { "h2.exe", "glh2.exe", "hexen2.exe", "h2mp.exe", "glh2mp.exe", "hexen2.ico", NULL };
    static const char *const kHexenWorldCandidates[] = { "glhwcl.exe", "hwcl.exe", "hwsv.exe", "h2.exe", "hexen2.ico", NULL };
    static const char *const kGBCandidates[] = { "gravitybone.exe", "kmquake2.exe", NULL };
    static const char *const kTFOLCandidates[] = { "thirtyflightsofloving.exe", "kmquake2.exe", NULL };
    static const char *const kAQtionCandidates[] = { "aqtion.exe", "q2pro.exe", "quake2.exe", NULL };
    static const char *const kDDayCandidates[] = { "dday.exe", "q2pro.exe", "quake2.exe", NULL };
    static const char *const kPB2Candidates[] = { "paintball2.exe", "dpball.ico", NULL };
    static const char *const kKingpinCandidates[] = { "kingpin.exe", "kingpin_demo.exe", "kingpin.ico", NULL };
    static const char *const kSiNCandidates[] = { "sin.exe", "singold.exe", "sin.ico", NULL };
    static const char *const kHeretic2Candidates[] = { "Heretic2.exe", "heretic2.exe", "heretic2.ico", NULL };
    static const char *const kDaikatanaCandidates[] = { "daikatana.exe", "daikatana.ico", NULL };
    static const char *const kAnachronoxCandidates[] = { "anox.exe", "anachronox.ico", NULL };
    static const char *const kUfoAICandidates[] = { "ufo.exe", "ufo.ico", "ufoai.ico", NULL };
    static const char *const kSoFCandidates[] = { "SoF.exe", "sof.exe", "sof.ico", NULL };

    const char *const *candidates = kQ2Candidates;
    switch (profile->id) {
    case FNTECH2_PROFILE_Q2_TEST:     candidates = kQ2TestCandidates; break;
    case FNTECH2_PROFILE_Q2RE:        candidates = kQ2RECandidates; break;
    case FNTECH2_PROFILE_KMQ2:        candidates = kKmq2Candidates; break;
    case FNTECH2_PROFILE_Q1:          candidates = kQ1Candidates; break;
    case FNTECH2_PROFILE_Q1RE:        candidates = kQ1RECandidates; break;
    case FNTECH2_PROFILE_QW:          candidates = kQWCandidates; break;
    case FNTECH2_PROFILE_HEXEN2:      candidates = kHexen2Candidates; break;
    case FNTECH2_PROFILE_HEXENWORLD:  candidates = kHexenWorldCandidates; break;
    case FNTECH2_PROFILE_GRAVITYBONE: candidates = kGBCandidates; break;
    case FNTECH2_PROFILE_TFOL:        candidates = kTFOLCandidates; break;
    case FNTECH2_PROFILE_AQTION:      candidates = kAQtionCandidates; break;
    case FNTECH2_PROFILE_DDAY:        candidates = kDDayCandidates; break;
    case FNTECH2_PROFILE_PAINTBALL2:  candidates = kPB2Candidates; break;
    case FNTECH2_PROFILE_KINGPIN:     candidates = kKingpinCandidates; break;
    case FNTECH2_PROFILE_SIN:         candidates = kSiNCandidates; break;
    case FNTECH2_PROFILE_HERETIC2:    candidates = kHeretic2Candidates; break;
    case FNTECH2_PROFILE_DAIKATANA:   candidates = kDaikatanaCandidates; break;
    case FNTECH2_PROFILE_ANACHRONOX:  candidates = kAnachronoxCandidates; break;
    case FNTECH2_PROFILE_UFOAI:       candidates = kUfoAICandidates; break;
    case FNTECH2_PROFILE_SOF:         candidates = kSoFCandidates; break;
    default:                          candidates = kQ2Candidates; break;
    }

    std::string base(install_dir);
    while (!base.empty() && (base.back() == '/' || base.back() == '\\'))
        base.pop_back();

    for (int i = 0; candidates[i]; ++i) {
        std::string full = base + "\\" + candidates[i];
        std::wstring wfull = Utf8ToWide(full);
        if (wfull.empty())
            continue;
        DWORD attrs = GetFileAttributesW(wfull.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
            continue;

        HICON hicon = NULL;
        const size_t len = full.size();
        if (len >= 4 && _stricmp(full.c_str() + len - 4, ".ico") == 0) {
            hicon = (HICON)LoadImageW(NULL, wfull.c_str(), IMAGE_ICON, size, size, LR_LOADFROMFILE);
        } else {
            HICON large_icon = NULL;
            HICON small_icon = NULL;
            UINT extracted = ExtractIconExW(wfull.c_str(), 0, &large_icon, &small_icon, 1);
            if (extracted != UINT_MAX && extracted > 0) {
                hicon = (size <= 20 && small_icon) ? small_icon : (large_icon ? large_icon : small_icon);
                if (hicon != large_icon && large_icon) DestroyIcon(large_icon);
                if (hicon != small_icon && small_icon) DestroyIcon(small_icon);
            }
        }

        if (hicon) {
            bool ok = ExtractWin32IconToRGBA(hicon, size, out_rgba);
            DestroyIcon(hicon);
            if (ok)
                return true;
        }
    }

    return false;
}
#endif

uint8_t ToByte(float v)
{
    return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

} // namespace

extern "C" {

fntech2_game_icon_source_t Com_GameIcon_RenderRGBA(const fntech2_game_profile_t *profile,
                                                   int mode,
                                                   const char *install_dir,
                                                   int size,
                                                   uint8_t *out_rgba)
{
    if (!out_rgba || size <= 0 || size > 512)
        return FNTECH2_ICON_SRC_NONE;

    if (mode <= FNTECH2_ICON_MODE_ENGINE || !profile) {
        RenderProceduralRGBA(EmblemKind::App, size, out_rgba);
        return FNTECH2_ICON_SRC_ENGINE;
    }

#ifdef _WIN32
    if (mode == FNTECH2_ICON_MODE_INSTALL &&
        TryLoadInstallIconRGBA(profile, install_dir, size, out_rgba)) {
        return FNTECH2_ICON_SRC_INSTALL;
    }
#else
    (void)install_dir;
#endif

    RenderProceduralRGBA(EmblemKindForProfile(profile), size, out_rgba);
    return FNTECH2_ICON_SRC_BUILTIN;
}

void Com_GameIcon_GetProfileTheme(const fntech2_game_profile_t *profile,
                                  fntech2_console_theme_t *out_theme)
{
    if (!out_theme)
        return;

    const PaletteColors pal = GetPalette(EmblemKindForProfile(profile));
    out_theme->bg_rgb[0]      = ToByte(pal.bgBot.r);
    out_theme->bg_rgb[1]      = ToByte(pal.bgBot.g);
    out_theme->bg_rgb[2]      = ToByte(pal.bgBot.b);
    out_theme->caption_rgb[0] = ToByte(pal.bgTop.r);
    out_theme->caption_rgb[1] = ToByte(pal.bgTop.g);
    out_theme->caption_rgb[2] = ToByte(pal.bgTop.b);
    out_theme->accent_rgb[0]  = ToByte(pal.accent.r);
    out_theme->accent_rgb[1]  = ToByte(pal.accent.g);
    out_theme->accent_rgb[2]  = ToByte(pal.accent.b);
    out_theme->text_rgb[0]    = ToByte(pal.accent2.r);
    out_theme->text_rgb[1]    = ToByte(pal.accent2.g);
    out_theme->text_rgb[2]    = ToByte(pal.accent2.b);
}

void Com_GameIcon_FormatWindowTitle(const fntech2_game_profile_t *profile,
                                    int mode,
                                    bool dedicated,
                                    char *out,
                                    size_t out_size)
{
    if (!out || out_size == 0)
        return;

    const char *base = dedicated ? "fnTech2 Dedicated" : "fnTech2";
    if (mode > FNTECH2_ICON_MODE_ENGINE && profile && profile->title && profile->title[0]) {
        std::snprintf(out, out_size, "%s - %s", base, profile->title);
    } else {
        std::snprintf(out, out_size, "%s", base);
    }
    out[out_size - 1] = '\0';
}

void Com_GameIcon_FormatAppId(const fntech2_game_profile_t *profile,
                              int mode,
                              char *out,
                              size_t out_size)
{
    if (!out || out_size == 0)
        return;

    if (mode > FNTECH2_ICON_MODE_ENGINE && profile && profile->key && profile->key[0]) {
        std::snprintf(out, out_size, "fntech2-%s", profile->key);
    } else {
        std::snprintf(out, out_size, "fntech2");
    }
    out[out_size - 1] = '\0';
}

} // extern "C"
