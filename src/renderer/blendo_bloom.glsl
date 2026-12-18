// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// The two games accumulate a reduced copy of the *display* image, independently
// per channel. Two additive reductions saturate before the darkening passes.
// A five-tap footprint approximates the intermediate bilinear reduction.
vec3 blendo_seed(sampler2D scene, vec2 uv, vec2 step_uv, bool standalone) {
    vec2 d = step_uv * 0.25;
    vec3 c = texture(scene, uv).rgb;
    c += (texture(scene, uv + d).rgb + texture(scene, uv - d).rgb +
          texture(scene, uv + vec2(d.x, -d.y)).rgb +
          texture(scene, uv + vec2(-d.x, d.y)).rgb) * 0.25;
    c = clamp(c, 0.0, 1.0);
    vec3 square = c * c;
    return standalone ? c * square * square : c * square;
}

vec3 blendo_bloom(sampler2D scene, vec2 uv, vec4 settings) {
    bool standalone = settings.w < 0.0;
    vec2 delta = settings.xy;
    vec3 seed = blendo_seed(scene, uv, delta, standalone);
    // Accumulate the inverse of screen blending. Most TFoL frames have no
    // extra spread. Its scripted flashes can progressively enable more taps.
    float strength = standalone ? 0.18 : 0.6 * settings.w;
    float cutoff = standalone ? 0.08 : 0.68;
    if (strength * 0.9 < cutoff)
        return seed * settings.z;

    vec3 remaining = 1.0 - seed;
    for (int j = -3; j <= 2; ++j) {
        for (int i = -3; i <= 2; ++i) {
            vec2 p = vec2(float(i), float(j));
            vec2 dist = abs(p + 0.5) - 0.5;
            float weight = max(0.0, 0.9 - 0.3 * (dist.x + dist.y));
            if (dist.x == 1.0 && dist.y == 1.0)
                weight = 0.4;
            float gain = weight * strength;
            if (gain >= cutoff) {
                vec3 sample_rgb = clamp(texture(scene, uv + p * delta).rgb * 2.0, 0.0, 1.0);
                vec3 sq = sample_rgb * sample_rgb;
                remaining *= 1.0 - min(gain, 1.0) * sample_rgb * sq * (standalone ? sq : vec3(1.0));
            }
        }
    }
    return (1.0 - remaining) * settings.z;
}
