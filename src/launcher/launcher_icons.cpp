/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_icons.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fntech2::launcher {

namespace {

struct Color {
    float r, g, b, a;
};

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
    Q1
};

Color SampleEmblem(EmblemKind kind, float u, float v, float aa)
{
    // u, v in [-1, 1]
    Color bgTop, bgBot, accent, accent2, rim;
    switch (kind) {
    case EmblemKind::App:
        bgTop = { 0.14f, 0.16f, 0.21f, 1.0f };
        bgBot = { 0.08f, 0.09f, 0.13f, 1.0f };
        accent = { 0.94f, 0.56f, 0.13f, 1.0f };
        accent2 = { 1.00f, 0.78f, 0.36f, 1.0f };
        rim = { 0.94f, 0.56f, 0.13f, 0.45f };
        break;
    case EmblemKind::Q2:
        bgTop = { 0.24f, 0.16f, 0.09f, 1.0f };
        bgBot = { 0.10f, 0.07f, 0.05f, 1.0f };
        accent = { 0.93f, 0.58f, 0.16f, 1.0f };
        accent2 = { 0.98f, 0.79f, 0.40f, 1.0f };
        rim = { 0.93f, 0.58f, 0.16f, 0.50f };
        break;
    case EmblemKind::Q2Demo:
        bgTop = { 0.20f, 0.17f, 0.12f, 1.0f };
        bgBot = { 0.09f, 0.08f, 0.06f, 1.0f };
        accent = { 0.85f, 0.65f, 0.28f, 1.0f };
        accent2 = { 0.95f, 0.83f, 0.52f, 1.0f };
        rim = { 0.85f, 0.65f, 0.28f, 0.45f };
        break;
    case EmblemKind::Q2Test:
        bgTop = { 0.14f, 0.19f, 0.16f, 1.0f };
        bgBot = { 0.07f, 0.10f, 0.09f, 1.0f };
        accent = { 0.46f, 0.84f, 0.56f, 1.0f };
        accent2 = { 0.76f, 0.95f, 0.80f, 1.0f };
        rim = { 0.46f, 0.84f, 0.56f, 0.45f };
        break;
    case EmblemKind::Q2RE:
        bgTop = { 0.12f, 0.17f, 0.24f, 1.0f };
        bgBot = { 0.06f, 0.08f, 0.12f, 1.0f };
        accent = { 0.96f, 0.66f, 0.18f, 1.0f };
        accent2 = { 0.36f, 0.78f, 0.98f, 1.0f };
        rim = { 0.36f, 0.78f, 0.98f, 0.55f };
        break;
    case EmblemKind::GravityBone:
        bgTop = { 0.12f, 0.17f, 0.28f, 1.0f };
        bgBot = { 0.07f, 0.09f, 0.16f, 1.0f };
        accent = { 0.94f, 0.36f, 0.24f, 1.0f };
        accent2 = { 0.96f, 0.86f, 0.62f, 1.0f };
        rim = { 0.94f, 0.36f, 0.24f, 0.55f };
        break;
    case EmblemKind::TFOL:
        bgTop = { 0.24f, 0.11f, 0.16f, 1.0f };
        bgBot = { 0.10f, 0.06f, 0.11f, 1.0f };
        accent = { 0.96f, 0.72f, 0.26f, 1.0f };
        accent2 = { 0.96f, 0.42f, 0.48f, 1.0f };
        rim = { 0.96f, 0.72f, 0.26f, 0.55f };
        break;
    case EmblemKind::AQtion:
        bgTop = { 0.16f, 0.14f, 0.16f, 1.0f };
        bgBot = { 0.06f, 0.06f, 0.08f, 1.0f };
        accent = { 0.90f, 0.20f, 0.18f, 1.0f };
        accent2 = { 0.86f, 0.90f, 0.94f, 1.0f };
        rim = { 0.90f, 0.20f, 0.18f, 0.58f };
        break;
    case EmblemKind::DDay:
        bgTop = { 0.18f, 0.22f, 0.13f, 1.0f };
        bgBot = { 0.08f, 0.10f, 0.06f, 1.0f };
        accent = { 0.93f, 0.91f, 0.82f, 1.0f };
        accent2 = { 0.84f, 0.70f, 0.34f, 1.0f };
        rim = { 0.84f, 0.70f, 0.34f, 0.55f };
        break;
    case EmblemKind::Paintball2:
        bgTop = { 0.10f, 0.16f, 0.26f, 1.0f };
        bgBot = { 0.05f, 0.07f, 0.13f, 1.0f };
        accent = { 0.18f, 0.82f, 0.98f, 1.0f };
        accent2 = { 0.98f, 0.78f, 0.16f, 1.0f };
        rim = { 0.18f, 0.82f, 0.98f, 0.58f };
        break;
    case EmblemKind::Kingpin:
        bgTop = { 0.22f, 0.08f, 0.09f, 1.0f };
        bgBot = { 0.07f, 0.04f, 0.05f, 1.0f };
        accent = { 0.92f, 0.20f, 0.18f, 1.0f };
        accent2 = { 0.96f, 0.76f, 0.28f, 1.0f };
        rim = { 0.96f, 0.76f, 0.28f, 0.62f };
        break;
    case EmblemKind::Q1:
        bgTop = { 0.26f, 0.16f, 0.10f, 1.0f };
        bgBot = { 0.09f, 0.05f, 0.03f, 1.0f };
        accent = { 0.76f, 0.45f, 0.20f, 1.0f };
        accent2 = { 0.94f, 0.74f, 0.44f, 1.0f };
        rim = { 0.82f, 0.52f, 0.24f, 0.56f };
        break;
    }

    const float plate = SdRoundedBox(u, v, 0.92f, 0.92f, 0.24f);
    const float plateAlpha = SmoothAlpha(plate, aa);
    if (plateAlpha <= 0.0f) return { 0, 0, 0, 0 };

    const float grad = std::clamp(0.5f * (v + 1.0f), 0.0f, 1.0f);
    Color out = Lerp(bgTop, bgBot, grad);
    out.a = plateAlpha;

    // Subtle radial highlight
    const float glow = std::max(0.0f, 1.0f - std::sqrt(u * u + (v + 0.35f) * (v + 0.35f)) * 0.85f);
    out = Blend(out, { accent.r, accent.g, accent.b, glow * 0.18f * plateAlpha });

    // Inner bevel border
    const float rimDist = std::fabs(plate + 0.04f) - 0.025f;
    out = Blend(out, { rim.r, rim.g, rim.b, rim.a * SmoothAlpha(rimDist, aa) * plateAlpha });

    if (kind == EmblemKind::GravityBone) {
        // Spy aperture / camera viewfinder reticle + slanted dossier bar
        const float ring = std::fabs(SdCircle(u, v, 0.0f, -0.02f, 0.44f)) - 0.055f;
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(ring, aa) });
        const float core = SdCircle(u, v, 0.0f, -0.02f, 0.17f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(core, aa) });
        // Corner viewfinder brackets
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
        // Mid-century 45 RPM LP record + golden label + cinematic play/flight notch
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
        // Diagonal vinyl sheen
        const float sheen = SdSegment(u, v, -0.45f, -0.45f, -0.24f, -0.24f, 0.025f);
        out = Blend(out, { 1.0f, 0.96f, 0.88f, 0.45f * SmoothAlpha(sheen, aa) });
    } else if (kind == EmblemKind::AQtion) {
        // Tactical sniper scope ring + steel crosshairs + crimson laser sight dot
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
        // WWII Allied invasion star-in-circle emblem on olive drab armor plate
        const float ring = std::fabs(SdCircle(u, v, 0.0f, 0.0f, 0.56f)) - 0.055f;
        out = Blend(out, { accent.r, accent.g, accent.b, 0.94f * SmoothAlpha(ring, aa) });
        const float px = u;
        const float py = -v;
        const float len = std::sqrt(px * px + py * py);
        const float kTwoPi = 6.283185307f;
        const float sector = kTwoPi * 0.2f;
        const float ang = std::atan2(px, py);
        const float folded = std::fabs(std::fmod(ang + kTwoPi + sector * 0.5f, sector) - sector * 0.5f);
        const float qx = len * std::sin(folded);
        const float qy = len * std::cos(folded);
        const float ax = 0.0f, ay = 0.45f;
        const float bx = 0.175f * std::sin(sector * 0.5f);
        const float by = 0.175f * std::cos(sector * 0.5f);
        const float ex = bx - ax, ey = by - ay;
        const float elen = std::sqrt(ex * ex + ey * ey);
        const float nx = -ey / elen, ny = ex / elen;
        const float starDist = (qx - ax) * nx + (qy - ay) * ny;
        const Color starCol = Lerp(accent, accent2, grad * 0.35f);
        out = Blend(out, { starCol.r, starCol.g, starCol.b, SmoothAlpha(starDist, aa) });
    } else if (kind == EmblemKind::Paintball2) {
        // Multi-team paintball splat + crisp central paintball sphere highlight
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
        crown = std::min(crown, SdSegment(u, v, -0.52f,  0.32f,  0.52f,  0.32f, 0.068f)); // base band
        crown = std::min(crown, SdSegment(u, v, -0.52f,  0.30f, -0.56f, -0.24f, 0.058f)); // left prong
        crown = std::min(crown, SdSegment(u, v, -0.56f, -0.24f, -0.22f,  0.04f, 0.055f)); // left valley
        crown = std::min(crown, SdSegment(u, v, -0.22f,  0.04f,  0.00f, -0.44f, 0.062f)); // center-left spire
        crown = std::min(crown, SdSegment(u, v,  0.00f, -0.44f,  0.22f,  0.04f, 0.062f)); // center-right spire
        crown = std::min(crown, SdSegment(u, v,  0.22f,  0.04f,  0.56f, -0.24f, 0.055f)); // right valley
        crown = std::min(crown, SdSegment(u, v,  0.56f, -0.24f,  0.52f,  0.30f, 0.058f)); // right prong
        const Color gold = Lerp(accent2, { 0.74f, 0.48f, 0.14f, 1.0f }, grad * 0.75f);
        out = Blend(out, { gold.r, gold.g, gold.b, SmoothAlpha(crown, aa) });
        // Crown tip studs
        float tips = SdCircle(u, v, 0.00f, -0.48f, 0.085f);
        tips = std::min(tips, SdCircle(u, v, -0.57f, -0.28f, 0.070f));
        tips = std::min(tips, SdCircle(u, v,  0.57f, -0.28f, 0.070f));
        out = Blend(out, { accent2.r, accent2.g, accent2.b, SmoothAlpha(tips, aa) });
        // Crimson centerpiece jewel & underline bar
        const float jewel = SdCircle(u, v, 0.00f, 0.16f, 0.105f);
        out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(jewel, aa) });
        const float bar = SdSegment(u, v, -0.46f, 0.50f, 0.46f, 0.50f, 0.042f);
        out = Blend(out, { accent.r, accent.g, accent.b, 0.90f * SmoothAlpha(bar, aa) });
    } else if (kind == EmblemKind::Q1) {
        // Iconic Quake (1996) forged bronze crescent + single tapered iron nail
        const float arcDist = std::fabs(SdCircle(u, v, 0.0f, -0.05f, 0.52f)) - 0.095f;
        const float topCut = (v < -0.25f && std::fabs(u) < 0.30f) ? 1.0f : 0.0f;
        if (topCut < 0.5f) {
            const Color arcCol = Lerp(accent2, accent, grad);
            out = Blend(out, { arcCol.r, arcCol.g, arcCol.b, SmoothAlpha(arcDist, aa) });
        }
        // Tapered central nail spike extending below the crescent
        const float nailRadius = std::clamp(0.095f - (v + 0.35f) * 0.055f, 0.025f, 0.10f);
        const float nail = SdSegment(u, v, 0.0f, -0.34f, 0.0f, 0.68f, nailRadius);
        const float nailCap = SdSegment(u, v, -0.14f, -0.34f, 0.14f, -0.34f, 0.045f);
        const float spike = std::min(nail, nailCap);
        const Color spikeCol = Lerp(accent2, accent, std::clamp((v + 0.4f) * 0.7f, 0.0f, 1.0f));
        out = Blend(out, { spikeCol.r, spikeCol.g, spikeCol.b, SmoothAlpha(spike, aa) });
    } else {
        // Industrial id Tech 2 emblem: forged crescent arc + twin vertical pillars ("II")
        const float arcDist = std::fabs(SdCircle(u, v, 0.0f, -0.06f, 0.52f)) - 0.085f;
        // Open top gap for classic crescent silhouette
        const float topCut = (v < -0.26f && std::fabs(u) < 0.28f) ? 1.0f : 0.0f;
        if (topCut < 0.5f) {
            const Color arcCol = Lerp(accent2, accent, grad);
            out = Blend(out, { arcCol.r, arcCol.g, arcCol.b, SmoothAlpha(arcDist, aa) });
        }
        // Twin vertical pillars ("II")
        const float p1 = SdSegment(u, v, -0.15f, -0.46f, -0.15f, 0.52f, 0.075f);
        const float p2 = SdSegment(u, v,  0.15f, -0.46f,  0.15f, 0.52f, 0.075f);
        const float pillars = std::min(p1, p2);
        const Color pCol = (kind == EmblemKind::Q2RE) ? Lerp(accent2, accent, grad) : accent2;
        out = Blend(out, { pCol.r, pCol.g, pCol.b, SmoothAlpha(pillars, aa) });

        // Top crossbar accent for fnTech2 app emblem
        if (kind == EmblemKind::App) {
            const float bar = SdSegment(u, v, -0.34f, -0.52f, 0.34f, -0.52f, 0.045f);
            out = Blend(out, { accent.r, accent.g, accent.b, SmoothAlpha(bar, aa) });
        }
    }

    out.a *= plateAlpha;
    return out;
}

IconImage RenderEmblem(EmblemKind kind, int size)
{
    IconImage img;
    if (size <= 0) return img;
    img.width = size;
    img.height = size;
    img.rgba.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u);

    const float aa = 2.4f / static_cast<float>(size);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            // 2x2 supersampling for crisp edges
            float r = 0, g = 0, b = 0, a = 0;
            for (int sy = 0; sy < 2; ++sy) {
                for (int sx = 0; sx < 2; ++sx) {
                    const float u = ((static_cast<float>(x) + 0.25f + 0.5f * sx) / static_cast<float>(size)) * 2.0f - 1.0f;
                    const float v = ((static_cast<float>(y) + 0.25f + 0.5f * sy) / static_cast<float>(size)) * 2.0f - 1.0f;
                    const Color c = SampleEmblem(kind, u, v, aa);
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
            img.rgba[idx + 0] = static_cast<unsigned char>(std::lround(r * 255.0f));
            img.rgba[idx + 1] = static_cast<unsigned char>(std::lround(g * 255.0f));
            img.rgba[idx + 2] = static_cast<unsigned char>(std::lround(b * 255.0f));
            img.rgba[idx + 3] = static_cast<unsigned char>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
        }
    }
    return img;
}

} // namespace

IconImage RenderAppIcon(int size)
{
    return RenderEmblem(EmblemKind::App, size);
}

IconImage RenderProfileIcon(const fntech2_game_profile_t *profile, int size)
{
    if (!profile) return RenderEmblem(EmblemKind::App, size);
    switch (profile->id) {
    case FNTECH2_PROFILE_Q2:          return RenderEmblem(EmblemKind::Q2, size);
    case FNTECH2_PROFILE_Q2_DEMO:     return RenderEmblem(EmblemKind::Q2Demo, size);
    case FNTECH2_PROFILE_Q2_TEST:     return RenderEmblem(EmblemKind::Q2Test, size);
    case FNTECH2_PROFILE_Q2RE:        return RenderEmblem(EmblemKind::Q2RE, size);
    case FNTECH2_PROFILE_GRAVITYBONE: return RenderEmblem(EmblemKind::GravityBone, size);
    case FNTECH2_PROFILE_TFOL:        return RenderEmblem(EmblemKind::TFOL, size);
    case FNTECH2_PROFILE_AQTION:      return RenderEmblem(EmblemKind::AQtion, size);
    case FNTECH2_PROFILE_DDAY:        return RenderEmblem(EmblemKind::DDay, size);
    case FNTECH2_PROFILE_PAINTBALL2:  return RenderEmblem(EmblemKind::Paintball2, size);
    case FNTECH2_PROFILE_KINGPIN:     return RenderEmblem(EmblemKind::Kingpin, size);
    case FNTECH2_PROFILE_Q1:          return RenderEmblem(EmblemKind::Q1, size);
    case FNTECH2_PROFILE_Q1RE:        return RenderEmblem(EmblemKind::Q1, size);
    default:                          return RenderEmblem(EmblemKind::App, size);
    }
}

} // namespace fntech2::launcher
