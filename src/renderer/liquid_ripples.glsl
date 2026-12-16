// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// One sampler shared by vertex displacement and shading. Each quadrant
// contains a bounded world-space heightfield with dry cells at exact rest.
// Use the column's original height to exclude pools on another floor.
vec4 liq_ripple(vec3 wp, vec3 ng) {
    vec4 sample_sum = vec4(0.0);
    if (bank_info.y < 0.5 || abs(ng.z) < 0.7) return sample_sum;
    for (int i = 0; i < 4; ++i) {
        vec4 grid = pool_grids[i];
        if (grid.z <= 0.0 || abs(wp.z - grid.w) > 5.0) continue;
        vec2 uv = (wp.xy - grid.xy) * grid.z;
        vec2 border = min(uv, 1.0 - uv);
        if (min(border.x, border.y) < 0.005) continue;
        vec2 tile = vec2(float(i & 1), float(i >> 1));
        vec4 r = textureLod(liquid_ripple_sampler, (uv + tile) * 0.5, 0.0);
        sample_sum += vec4(r.rgb * 2.0 - 256.0 / 255.0, r.a);
    }
    return sample_sum * vec4(1.85, 1.85, 1.0, 1.0);
}

// The CPU advances an 8x8 film on each of the four closest sheets. The
// same bilinear sample drives vertex motion, normal variation and aeration.
float liq_cell(int i) {
    return sheet_flux[i / 4][i & 3];
}

vec4 liq_sheet(vec3 p) {
    for (int i = 0; i < 4; i++) {
        vec4 height = sheet_bounds[2*i+1];
        if (height.y <= height.x) break;
        vec4 edge = sheet_bounds[2*i];
        vec2 span = edge.zw - edge.xy;
        float side = dot(p.xy - edge.xy, span) / max(1.0, dot(span, span));
        float drop = (height.y - p.z) / (height.y - height.x);
        // The discharge stamp is six world units in front of the brush.
        float plane = dot(p.xy - edge.xy, height.zw) + 6.0;
        if (side < -0.05 || side > 1.05 || drop < 0.0 || drop > 1.0 || abs(plane) > 5.0)
            continue;
        vec2 cell = clamp(vec2(side, drop), 0.0, 1.0) * 7.0;
        ivec2 ij = min(ivec2(cell), ivec2(6));
        vec2 f = cell - vec2(ij);
        int base = i * 64 + ij.y * 8 + ij.x;
        float a = mix(liq_cell(base), liq_cell(base+8), f.y);
        float b = mix(liq_cell(base+1), liq_cell(base+9), f.y);
        float flux = mix(a, b, f.x);
        return vec4(height.zw * (0.7 + 2.6 * (flux - 1.0)), flux, b-a);
    }
    return vec4(0.0, 0.0, 1.0, 0.0);
}
