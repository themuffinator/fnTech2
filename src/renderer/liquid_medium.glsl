// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later
// Reconstruct opaque positions once. DST_COLOR + SRC_COLOR gives a neutral
// multiplier of one at 0.5, so wet surfaces can darken as well as brighten.
vec3 sample_domain_caustics(vec3 wp, vec3 L, float t, float kind) {
    vec3 ref_a = (abs(L.z) < 0.95) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 cx = normalize(cross(ref_a, L));
    vec3 cy = cross(L, cx);
    vec2 uv = vec2(dot(wp, cx), dot(wp, cy)) * 0.0085;
    vec2 dw1 = texture(liquid_atlas_sampler, vec3(uv * 0.65 + vec2(t * 0.032, -t * 0.024), 2.0)).ba * 2.0 - 1.0;
    vec2 dw2 = texture(liquid_atlas_sampler, vec3(uv * 1.15 + vec2(-t * 0.028, t * 0.036), 2.0)).ba * 2.0 - 1.0;
    vec2 u1 = uv + dw1 * 0.075 + vec2(t * 0.045, t * 0.026);
    vec2 u2 = mat2(0.83147, 0.55557, -0.55557, 0.83147) * (uv * 1.38) + dw2 * 0.065 + vec2(-t * 0.038, t * 0.042);
    float cr = texture(liquid_atlas_sampler, vec3(u1 + vec2(0.006, 0.0), 2.0)).r +
               texture(liquid_atlas_sampler, vec3(u2 - vec2(0.005, 0.0), 2.0)).r;
    float cg = texture(liquid_atlas_sampler, vec3(u1, 2.0)).r +
               texture(liquid_atlas_sampler, vec3(u2, 2.0)).r;
    float cb = texture(liquid_atlas_sampler, vec3(u1 - vec2(0.006, 0.0), 2.0)).r +
               texture(liquid_atlas_sampler, vec3(u2 + vec2(0.005, 0.0), 2.0)).r;
    vec3 c = pow(clamp(vec3(cr, cg, cb) * 0.62, 0.0, 1.5), vec3(1.45));
    vec3 tint = (kind > 2.5) ? vec3(0.65, 0.14, 0.12)
              : ((kind > 0.5) ? vec3(0.42, 1.0, 0.25) : vec3(0.76, 0.94, 1.0));
    return c * tint;
}

// Only affect fragments near a real contact line. A horizontal slab above a
// pool and geometry seen through a gap are not automatically wetted.
vec3 bank_response(vec3 wp, vec3 N) {
    float best = 1.0;
    vec3 contact = vec3(0.0);
    for (int i = 0; i < 16; ++i) {
        if (float(i) >= bank_info.x) break;
        vec4 data = bank_edges[2 * i + 1];
        float h = wp.z - data.x;
        bool lava = abs(data.y - 2.0) < 0.25;
        bool slime = abs(data.y - 1.0) < 0.25;
        if (h < -4.0 || h > (lava ? 88.0 : (slime ? 38.0 : 24.0))) continue;
        vec4 e = bank_edges[2 * i];
        vec2 d = e.zw - e.xy;
        vec2 p = wp.xy - e.xy;
        p -= d * clamp(dot(p,d) * data.w, 0.0, 1.0);
        float h_scale = lava ? 0.00013 : (slime ? 0.00068 : 0.0017);
        float error = dot(p,p) * 0.065 + h * h * h_scale;
        if (error < best) {
            contact = vec3(h, data.y, data.z);
            best = error;
        }
    }
    if (best >= 1.0) return vec3(1.0);
    vec2 uv = vec2(wp.x + wp.y, wp.z) * vec2(0.016, 0.023);
    vec2 stain = textureLod(liquid_atlas_sampler, vec3(uv, 2.0), 0.0).ba;
    float band = 1.0 - smoothstep(0.06, 0.38 + stain.x * 0.60, best);
    band *= (1.0 - smoothstep(0.62, 0.98, abs(N.z))) * (0.54 + 0.46 * stain.y);
    if (abs(contact.y - 2.0) < 0.25) {
        float flicker = sin(MEDIUM_TIME * 0.74 + stain.y * 5.0);
        return 1.0 + vec3(0.56, 0.28, 0.048) * band * (1.0 + 0.18 * flicker);
    }
    if (abs(contact.y - 1.0) < 0.25) {
        float pulse = sin(MEDIUM_TIME * 1.15 + stain.y * 4.5);
        return 1.0 + vec3(0.06, 0.42, 0.04) * band * (0.85 + 0.15 * pulse);
    }
    vec3 tint = contact.y < 0.5 ? vec3(0.63, 0.70, 0.73) : vec3(0.82, 0.46, 0.39);
    return mix(vec3(1.0), tint, band);
}

void main() {
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(0.5);
#endif
    vec2 uv = clamp(in_uv, liquid_bounds.xy, liquid_bounds.zw);
    float raw_d = texture(liquid_depth_sampler, uv).r;
    if (raw_d >= 0.99995) {
        out_color = vec4(0.5);
        return;
    }
    vec4 clip = vec4(in_uv.x * 2.0 - 1.0, MEDIUM_Y * (in_uv.y * 2.0 - 1.0), raw_d * 2.0 - 1.0, 1.0);
    vec4 w4 = liquid_inv_view_proj * clip;
    if (abs(w4.w) < 1e-6) {
        out_color = vec4(0.5);
        return;
    }
    vec3 wp = w4.xyz / w4.w;
    vec3 dpx = dFdx(wp);
    vec3 dpy = dFdy(wp);
    vec3 cr = cross(dpx, dpy);
    float cl2 = dot(cr, cr);
    vec3 N = (cl2 > 1e-10) ? (cr * inversesqrt(cl2)) : vec3(0.0, 0.0, 1.0);
    if (dot(N, MEDIUM_EYE - wp) < 0.0) {
        N = -N;
    }
    vec3 wall = bank_response(wp, N);
    if (bank_info.w > 0.5) {
        // Integrate only to the water/air interface. Looking out through
        // Snell's window must not tint the entire distance to the far wall.
        vec3 ray = wp - MEDIUM_EYE;
        float path = length(ray) * min(1.0, bank_info.z / max(ray.z, 0.001));
        vec3 sigma = bank_info.w < 1.5 ? vec3(0.009, 0.0036, 0.0025) :
                     bank_info.w < 2.5 ? vec3(0.024, 0.008, 0.032) :
                     bank_info.w < 3.5 ? vec3(0.009, 0.029, 0.051) : vec3(0.007, 0.035, 0.048);
        vec3 transmission = exp(-sigma * min(path, 460.0));
        wall *= mix(vec3(0.09), vec3(1.0), transmission);
    }
    int cnt = min(int(liquid_vol_info.x + 0.5), 8);
    float best_depth = -1.0;
    float best_kind = 0.0;
    for (int i = 0; i < 8; ++i) {
        if (i >= cnt) break;
        vec3 vmin = liquid_vol_min[i].xyz;
        vec3 vmax = liquid_vol_max[i].xyz;
        if (wp.x >= vmin.x - 1.0 && wp.x <= vmax.x + 1.0 &&
            wp.y >= vmin.y - 1.0 && wp.y <= vmax.y + 1.0 &&
            wp.z >= vmin.z && wp.z < vmax.z - 0.5) {
            float db = vmax.z - wp.z;
            if (best_depth < 0.0 || db < best_depth) {
                best_depth = db;
                best_kind = liquid_vol_min[i].w;
            }
        }
    }
    if (best_depth < 0.0 || liquid_vol_info.w <= 0.0) {
        out_color = vec4(wall, 1.0) * 0.5;
        return;
    }
    vec3 L = (r11_sun_color.a > 0.001) ? normalize(-r11_sun_dir.xyz) : normalize(vec3(0.22, 0.18, 0.96));
    float ndl = pow(max(dot(N, L), 0.0), 0.85);
    float surf_fade = smoothstep(0.0, 6.0, best_depth);
    float density = best_kind < 0.5 ? 0.0075 : 0.025;
    float deep_atten = exp(-best_depth * density);
    // Preserve authored indoor lighting. Extinction suppresses sharp
    // caustics in turbid liquids and the grazing sun contributes less.
    float incident = r11_sun_color.a > 0.001 ? clamp(L.z * r11_sun_color.a, 0.15, 1.0) : 0.60;
    deep_atten *= incident * (best_kind < 0.5 ? 1.0 : 0.28);
    float cam_d = length(MEDIUM_EYE - wp);
    float dist_fade = 1.0 - smoothstep(420.0, 1180.0, cam_d);
    float w = ndl * surf_fade * deep_atten * dist_fade * liquid_vol_info.w;
    vec3 caus = (w > 0.002) ? sample_domain_caustics(wp, L, MEDIUM_TIME, best_kind) * (w * 0.82) : vec3(0.0);
    out_color = vec4(wall * (1.0 + caus), 1.0) * 0.5;
}
