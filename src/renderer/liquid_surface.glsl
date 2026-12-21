// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// Shared by the OpenGL world shader and VK_WORLD_LIQUID. Projection matrices
// use GL clip space in both backends. LIQ_SCREEN_Y accounts for texture origin.
float liq_sg_fresnel(float f0, float ndv) {
    return f0 + (1.0 - f0) * exp2((-5.55473 * ndv - 6.98316) * ndv);
}
float liq_env_fresnel(float f0, float rough, float ndv) {
    float fmax = max(1.0 - rough, f0);
    return f0 + (fmax - f0) * exp2((-5.55473 * ndv - 6.98316) * ndv);
}
float liq_ggx_spec(vec3 N, vec3 V, vec3 L, float rough, float f0) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0001) return 0.0;
    float ndv = max(dot(N, V), 0.001);
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.0016);
    float a2 = a * a;
    float denom = (ndh * ndh) * (a2 - 1.0) + 1.0;
    float D = a2 / max(3.14159265 * denom * denom, 1e-10);
    float D4 = min(D * 0.25, 32.0);
    float k = a * 0.5;
    float gv = ndv * (1.0 - k) + k;
    float gl = ndl * (1.0 - k) + k;
    float V_vis = 1.0 / max(gv * gl, 1e-4);
    float F = liq_sg_fresnel(f0, vdh);
    return D4 * V_vis * F * ndl;
}
#ifdef LIQ_ATLAS
void liq_eval_wave_octaves(vec2 uv0, float t, float speed, float qual,
                           int kind, out vec2 n_xy, out float h_val) {
    const mat2 R33 = mat2(0.83147, 0.55557, -0.55557, 0.83147);
    float kfreq = (kind == 2) ? 0.78 : ((kind == 1) ? 0.74 : 1.0);
    float kspd  = (kind == 2) ? 0.35 : ((kind == 1) ? 0.30 : 1.0);
    vec2 u = uv0 * (0.66 * kfreq);
    float ts = t * speed * kspd;
    vec4 s0 = texture(liquid_atlas_sampler, vec3(u * 1.00 + vec2( ts * 0.042,  ts * 0.028), 0.0));
    vec2 n0 = s0.xy * 2.0 - 1.0;
    vec2 u1 = R33 * u;
    vec4 s1 = texture(liquid_atlas_sampler, vec3(u1 * 1.72 + vec2(-ts * 0.056,  ts * 0.044), 0.0));
    vec2 n1 = transpose(R33) * (s1.xy * 2.0 - 1.0);
    vec2 acc_n = n0 * 0.48 + n1 * 0.34;
    float acc_h = s0.a * 0.55 + s1.a * 0.45;
    if (qual >= 1.5) {
        vec2 u2 = R33 * u1;
        mat2 R67 = R33 * R33;
        vec4 s2 = texture(liquid_atlas_sampler, vec3(u2 * 3.42 + vec2( ts * 0.078, -ts * 0.062), 0.0));
        vec2 n2 = transpose(R67) * (s2.xy * 2.0 - 1.0);
        vec2 u3 = R33 * u2;
        mat2 R101 = R67 * R33;
        vec4 s3 = texture(liquid_atlas_sampler, vec3(u3 * 6.31 + vec2(-ts * 0.095, -ts * 0.084), 0.0));
        vec2 n3 = transpose(R101) * (s3.xy * 2.0 - 1.0);
        acc_n = n0 * 0.48 + n1 * 0.30 + n2 * 0.16 + n3 * 0.10;
        acc_h = s0.a * 0.42 + s1.a * 0.30 + s2.a * 0.18 + s3.a * 0.10;
    }
    n_xy = acc_n * 1.48;
    h_val = acc_h * 2.0 - 1.0;
}

#else
void liq_eval_wave_octaves(vec2 uv0, float t, float speed, float qual,
                           int kind, out vec2 n_xy, out float h_val) {
    float ts = t * speed;
    n_xy = vec2(sin(uv0.x * 12.0 + ts), cos(uv0.y * 12.0 - ts)) * 0.35;
    h_val = sin(uv0.x * 8.0 + uv0.y * 7.0 + ts) * 0.5;
}
#endif

// Stretch the normals along gravity, independent of texture axes. The
// faster second layer tears the broad sheet into descending ribbons.
void liq_fall_normal(vec3 pos, vec3 tangent, inout vec2 slope, inout float aeration) {
#ifdef LIQ_ATLAS
    float t = liquid_wave.x * liquid_wave.w * liquid_surface.y;
    vec2 axis = length(tangent.xy) > 0.1 ? normalize(tangent.xy) : vec2(1.0, 0.0);
    vec4 film = liq_sheet(pos);
    vec2 uv = vec2(dot(pos.xy, axis) * 0.014, pos.z * 0.0026);
    uv += vec2(film.w * 0.024, (film.z - 1.0) * 0.049);
    vec4 sheet = texture(liquid_atlas_sampler, vec3(uv + vec2(0.0, t * 0.29), 0.0));
    vec4 strands = texture(liquid_atlas_sampler, vec3(uv * vec2(2.73, 1.68)
                    + vec2(sheet.r * 0.047, t * 0.62), 0.0));
    vec4 broken = texture(liquid_atlas_sampler, vec3(uv * vec2(2.5, 3.3)
                  + vec2(strands.r * 0.054, t * 1.16), 1.0));
    slope = (sheet.rg + strands.rg - 1.0) * vec2(0.77, 0.26)
          + (broken.ba - 0.5) * 0.22 + vec2(film.w, 1.0-film.z) * 0.21;
    aeration = smoothstep(0.35, 0.79, mix(sheet.a, strands.a, 0.39)
                          + 0.19 * broken.r - 0.05 + (film.z - 1.0) * 0.32);
#endif
}

// Water character follows local illumination and authored flow. Sample the
// broad field in world units so highlights never jump at a texture seam.
float liq_exposure(vec3 lit, bool linear_color, bool flowing) {
    float energy = dot(max(lit, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    float exposed = smoothstep(0.13, 0.54, linear_color ? sqrt(energy) : energy);
    return flowing ? max(exposed, 0.78) : exposed;
}

float liq_shore(vec3 wp, int kind, float fallback) {
    float best = 36.0 * 36.0;
    for (int i = 0; i < 16; ++i) {
        if (float(i) >= bank_info.x) break;
        vec4 data = bank_edges[2 * i + 1];
        if (abs(data.x - wp.z) > 5.0 || abs(data.y - float(kind)) > 0.25) continue;
        vec4 e = bank_edges[2 * i];
        vec2 d = e.zw - e.xy;
        vec2 p = wp.xy - e.xy;
        p -= d * clamp(dot(p,d) * data.w, 0.0, 1.0);
        best = min(best, dot(p,p));
    }
    return mix(sqrt(best), fallback, smoothstep(324.0, 1296.0, best));
}

// Keep subpixel wave slopes in the specular lobe instead of letting individual
// highlights flicker on and off. The cap preserves the material's gloss.
float liq_roughness(int kind, vec3 n) {
    float r = kind == 1 ? 0.27 : (kind == 3 ? 0.06 : (kind == 4 ? 0.04 : 0.055));
    if (liquid_optics.w < 1.5) return r;
    vec3 dx = dFdx(n), dy = dFdy(n);
    float variance = min(0.0036, 0.12 * (dot(dx, dx) + dot(dy, dy)));
    return sqrt(sqrt(r * r * r * r + variance));
}

vec2 liq_project_slope(vec3 slope) {
    return vec2(dot(slope, liquid_view_right.xyz),
                LIQ_SCREEN_Y * dot(slope, liquid_view_up.xyz));
}

// Fog the environment once. Planar and screen-space captures, like the
// transmitted scene or the fallback lit surface, already contain scene fog.
vec3 liq_composite(vec3 transmitted, vec3 reflection, vec4 planar, float weight,
                   vec3 glints, float lighting) {
    reflection = mix(reflection, planar.rgb, planar.a);
    // A reflected lamp should retain its hue even at grazing angles.
    float peak = max(glints.r, max(glints.g, glints.b));
    glints /= 1.0 + max(peak - 0.20, 0.0) * 1.45;
    return mix(transmitted, reflection, weight) + glints * lighting;
}

#ifdef LIQ_REFRACT
float liq_depth(vec2 uv) {
    float zn = ripple_params[0].x, zf = liquid_flags.z;
    float z = textureLod(liquid_depth_sampler, clamp(uv, liquid_bounds.xy, liquid_bounds.zw), 0.0).r;
    return zn * zf / max(zn + (1.0 - z) * (zf - zn), 0.00001);
}

// Validate the entire RGB group together. Never keep a blurred mip when the
// displaced tap was rejected: its footprint can still straddle a foreground wall.
vec2 liquid_valid_refract_uv(vec2 base, vec2 offset, float front, float base_depth,
                             float dispersion, float path_scale, float blur_rate,
                             out float thickness, out float lod) {
    vec2 px = ripple_params[1].xy;
    vec2 margin = min(base - liquid_bounds.xy, liquid_bounds.zw - base);
    vec2 extent = margin / max(abs(offset) * (1.0 + dispersion) + px, px);
    vec2 uv = base + offset * smoothstep(0.0, 1.5, min(extent.x, extent.y));
    lod = 0.0;
    thickness = base_depth * path_scale;
    if (liquid_flags.x < 0.5) return uv;
    float scene = liq_depth(uv);
    float delta = scene - front;
    if (delta < 0.0 || (abs(delta - base_depth) > 220.0 && base_depth < 160.0))
        return base;

    // The depth min covers the dispersed taps and the trilinear filter region.
    // Retain crisp shallow detail and let suspended matter soften long paths.
    float path = delta * path_scale;
    float blur = min(log2(1.0 + path * blur_rate), liquid_view_up.w);
    vec2 spread = (uv - base) * dispersion;
    vec2 radius = px * max(1.0, exp2(blur)) + abs(spread);
    vec2 limit = min(uv - liquid_bounds.xy, liquid_bounds.zw - uv);
    float nearest = min(min(liq_depth(uv - radius), liq_depth(uv + radius)),
                        min(liq_depth(uv - vec2(radius.x, -radius.y)),
                            liq_depth(uv + vec2(radius.x, -radius.y))));
    if (dispersion > 0.0 && any(greaterThan(abs(spread), px * 0.5)))
        nearest = min(nearest, min(liq_depth(uv - spread), liq_depth(uv + spread)));
    if (nearest < front - 0.5) return base;
    float clearance = smoothstep(0.0, 5.0, min(nearest, scene) - front);
    vec2 room = limit / radius;
    lod = blur * clearance * smoothstep(0.75, 1.5, min(room.x, room.y));
    thickness = mix(thickness, path, clearance);
    return mix(base, uv, clearance);
}

vec2 liq_project_ray(vec4 clip) {
    vec2 ndc = clip.xy / max(clip.w, 0.0001);
    vec2 coord = vec2(ndc.x, LIQ_SCREEN_Y * ndc.y) * 0.5 + 0.5;
    vec2 half_px = ripple_params[1].xy * 0.5;
    return mix(liquid_bounds.xy - half_px, liquid_bounds.zw + half_px, coord);
}

vec3 liq_eval_ssr(vec3 wp, vec3 R, float rough, out float confidence) {
    confidence = 0.0;
    if (liquid_flags.x < 0.5 || rough >= 0.4) return vec3(0.0);
    // Advance homogeneous coordinates directly. Perspective clip.w is the
    // positive eye depth, avoiding a projection and depth inversion at each tap.
    vec4 start = liquid_view_proj * vec4(wp, 1.0);
    vec4 ray = liquid_view_proj * vec4(R, 0.0);
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float step_len = 12.0, lo = 2.0 + jitter * 8.0, hi = 0.0, gap = 0.0;
    vec2 hit = vec2(0.0);
    for (int i = 0; i < 14; ++i) {
        float t = lo + step_len;
        vec4 clip = start + ray * t;
        if (clip.w <= ripple_params[0].x || t > 560.0) break;
        vec2 uv = liq_project_ray(clip);
        if (any(lessThan(uv, liquid_bounds.xy)) || any(greaterThan(uv, liquid_bounds.zw))) break;
        gap = clip.w - liq_depth(uv);
        float max_thick = 24.0 + step_len * 0.45;
        if (gap >= 0.0 && gap <= max_thick) {
            hi = t;
            hit = uv;
            break;
        }
        lo = t;
        step_len *= 1.20;
    }
    if (hi <= 0.0) return vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        float mid = (lo + hi) * 0.5;
        vec4 clip = start + ray * mid;
        vec2 uv = liq_project_ray(clip);
        float d = clip.w - liq_depth(uv);
        if (d >= 0.0) { hi = mid; hit = uv; gap = d; } else { lo = mid; }
    }
    vec2 edge = min(hit - liquid_bounds.xy, liquid_bounds.zw - hit) /
                max(liquid_bounds.zw - liquid_bounds.xy, vec2(0.0001));
    // Fade false crossings at silhouettes, the viewport edge, backward rays and the trace limit.
    confidence = smoothstep(0.0, 0.10, min(edge.x, edge.y)) *
                 smoothstep(-0.65, -0.05, ray.w) *
                 (1.0 - smoothstep(3.0, 8.0 + step_len * 0.12, gap)) *
                 (1.0 - smoothstep(280.0, 500.0, hi)) *
                 (1.0 - smoothstep(0.25, 0.4, rough));
    float lod = min(rough * 3.5 + hi * 0.0018, liquid_view_up.w);
    return textureLod(refract_sampler, hit, lod).rgb;
}

// The distorted UV and mip must agree for all three color channels. Offset
// only the difference between the flat and perturbed Snell rays: the scene
// copy already contains the unperturbed view. Limit travel in deep water.
vec3 liq_refract(vec2 base, float front, float depth, float path_scale, vec3 V,
                 vec3 ng, vec3 normal, int kind, bool exiting, out float thickness) {
    vec3 facing = dot(ng, V) < 0.0 ? -ng : ng;
    float eta = exiting ? 1.3333 : (kind == 1 ? 0.70 : 0.75);
    vec3 flat_ray = refract(-V, facing, eta);
    vec3 wave_ray = refract(-V, normal, eta);
    vec3 bend = wave_ray - flat_ray;
    if (exiting && (dot(wave_ray, wave_ray) < 0.5 || dot(flat_ray, flat_ray) < 0.5))
        bend = (normal - facing) * 0.45;
    float travel = min(depth * path_scale * 0.24, exiting ? 6.0 : 14.0);
    vec2 offset = liq_project_slope(bend) * liquid_surface.zw *
                  (liquid_wave.y * travel / max(front, 1.0));
    offset *= min(1.0, liquid_optics.x / max(length(offset), 0.00001));
    float dispersion = (kind == 0 || kind == 4) ? liquid_optics.y : 0.0;
    float blur = exiting ? 0.0 : (kind == 1 ? 0.090 : (kind == 3 ? 0.11 : 0.018));
    float lod;
    vec2 uv = liquid_valid_refract_uv(base, offset, front, depth, dispersion,
                                      path_scale, blur, thickness, lod);
    vec3 scene = textureLod(refract_sampler, uv, lod).rgb;
    vec2 shift = (uv - base) * dispersion;
    if (any(greaterThan(abs(shift), ripple_params[1].xy * 0.02))) {
        scene.r = textureLod(refract_sampler, uv - shift, lod).r;
        scene.b = textureLod(refract_sampler, uv + shift, lod).b;
    }
    return scene;
}

#ifdef LIQ_ATLAS
// Explicit gradients keep the foam filtered even when only a few fragments in
// a quad are close to shore. Warp with a smooth field, never with cell edges.
vec4 liq_sample_foam(vec2 uv, vec2 dx, vec2 dy, float t, bool four_cell) {
    vec2 drift = vec2(0.023, -0.015) * t;
    vec4 a = textureGrad(liquid_atlas_sampler, vec3(uv + drift, 1.0), dx, dy);
    vec4 b = textureGrad(liquid_atlas_sampler, vec3(uv * 1.79 - drift.yx, 1.0), dx * 1.79, dy * 1.79);
    if (!four_cell) return mix(a, b, 0.38);
    vec4 c = textureGrad(liquid_atlas_sampler, vec3(uv * 0.61 - drift * 0.53, 1.0), dx * 0.61, dy * 0.61);
    vec4 d = textureGrad(liquid_atlas_sampler, vec3(uv * 2.67 + drift.yx, 1.0), dx * 2.67, dy * 2.67);
    return mix(mix(a, b, 0.35), mix(c, d, 0.32), 0.42);
}

vec3 liq_foam(vec3 rgb, int kind, float contact, float soft_z, vec2 uv, vec3 waves,
              vec3 normal, vec3 T, vec3 B, vec3 light, float fog, vec3 scatter,
              bool linear_color, inout vec3 emission) {
    float t = liquid_wave.x * liquid_wave.w;
    vec2 coords = uv * 1.54;
    vec2 dx = dFdx(coords), dy = dFdy(coords);
    float crest = smoothstep(0.43, 0.82, waves.x + min(abs(waves.y), waves.z) * 0.80);
    float lap = sin(t * 1.9 + (uv.x + uv.y) * 3.1) * 1.35;
    float width = max(8.5 + lap + waves.x * 4.2 + crest * 3.0, 2.0);
    float shore = liquid_flags.x > 0.5 ? 1.0 - smoothstep(0.0, width, contact) : 0.0;
    // Elevation can be static head under a waterfall. Only a local source
    // of bubbles (compression, shear or impact) should whiten that water.
    float trail = smoothstep(0.025, 0.56, waves.z);
    float breaking = trail * smoothstep(0.035, 0.24, abs(waves.y));
    float coverage = min(shore + crest * 0.36 + trail * 0.88 + breaking * 0.22, 1.0);
    if (coverage < 0.005) return rgb;

    vec2 curl = textureGrad(liquid_atlas_sampler, vec3(coords * 0.33 + t * vec2(0.008, -0.013), 2.0),
                            dx * 0.33, dy * 0.33).ba - 0.5;
    bool detailed = ripple_params[1].w > 0.5;
    vec4 cells = liq_sample_foam(coords + curl * 0.072, dx, dy, t, detailed);
    // Break up continuous bands at long, straight brush boundaries.
    float patchiness = smoothstep(0.10, 0.52, cells.g + curl.x * 0.30);
    float lace = smoothstep(0.22, 0.58, cells.r + cells.g * 0.28 + coverage * 0.05);
    lace *= mix(0.28, 1.0, patchiness) * (kind == 1 ? 0.72 : 1.0);
    // Keep openings in the film, even at full density. Fine bubbles sit
    // on the advected envelope rather than filling its entire silhouette.
    float bubbles = smoothstep(0.20, 0.51, cells.r + cells.g * 0.42 + curl.y * 0.19);
    lace = max(lace, trail * (0.055 + 0.90 * bubbles) * (0.46 + patchiness * 0.54));
    float weight = clamp(coverage * lace * soft_z * liquid_surface.x, 0.0, 0.8);
    vec3 tint = kind == 1 ? vec3(0.46, 0.94, 0.28) :
                (kind == 3 ? vec3(0.42, 0.09, 0.08) : vec3(0.86, 0.92, 0.95));
    if (linear_color) tint = pow(tint, vec3(2.2));
    vec3 illum = kind == 1 ? vec3(0.95) : clamp(light, vec3(linear_color ? 0.018 : 0.13), vec3(1.15));
    if (detailed) {
        if (kind == 0)
            illum = max(illum, vec3(linear_color ? 0.22 : 0.48) * trail);
        vec2 slope = (cells.ba * 2.0 - 1.0) * 0.52;
        vec3 n = normalize(normal + T * slope.x + B * slope.y);
        vec3 L = r11_sun_color.a > 0.001 ? normalize(-r11_sun_dir.xyz) : vec3(0.0, 0.0, 1.0);
        illum *= 0.74 + 0.36 * max(dot(n, L), 0.0);
    }
    if (kind == 1) emission += tint * (weight * 0.44);
    return mix(rgb, tint * illum * fog + scatter, weight);
}
#endif

// Beer-Lambert extinction applies behind the interface. The opaque scene
// already includes the air between the viewer and the liquid.
vec3 liq_absorb(vec3 rgb, float depth, int kind, float luma, bool linear_color,
                float fog, vec3 scatter, vec2 world_uv, vec2 parallax, inout vec3 emission) {
    vec3 sigma = kind == 1 ? vec3(0.026, 0.0075, 0.036) :
                 kind == 3 ? vec3(0.007, 0.048, 0.056) :
                 kind == 4 ? vec3(0.003, 0.002, 0.0015) : vec3(0.0105, 0.0038, 0.0024);
    vec3 tint = kind == 1 ? vec3(0.05, 0.30, 0.035) :
                kind == 3 ? vec3(0.095, 0.008, 0.008) :
                kind == 4 ? vec3(0.08, 0.05, 0.16) : vec3(0.085, 0.28, 0.34);
    float light = (kind == 1 || kind == 4) ? 1.0 : clamp(luma * 1.20, 0.16, 1.35);
    if (linear_color) tint = pow(tint, vec3(2.2));
    float density = (kind == 1) ? 0.0155 : ((kind == 3) ? 0.0185 : 0.0058);
    float path = min(depth, 512.0) * liquid_optics.z;
    if (kind == 1 && liquid_optics.w >= 1.5)
        density *= 2.25;
    vec3 trans = exp(-path * sigma);
    float visibility = exp(-path * density);
    vec3 under = mix(tint * (light * fog) + scatter, mix(min(rgb, scatter), rgb, trans), visibility);
#ifdef LIQ_ATLAS
    if (kind == 1 && liquid_optics.w >= 1.5) {
        float t = liquid_wave.x * liquid_wave.w;
        vec2 uv1 = (world_uv - parallax * 14.0) * 0.0095 + vec2(0.018, -0.013) * t;
        vec2 curl = texture(liquid_atlas_sampler, vec3(uv1 * 0.8, 2.0)).ba * 2.0 - 1.0;
        vec2 mud = texture(liquid_atlas_sampler, vec3(uv1 + curl * 0.08, 2.0)).rg;
        if (liquid_optics.w >= 3.5) {
            vec2 uv2 = (world_uv - parallax * 34.0) * 0.0145 + vec2(-0.015, 0.021) * t;
            mud = mud * 0.62 + texture(liquid_atlas_sampler, vec3(uv2 - curl * 0.06, 2.0)).rg * 0.55;
        }
        float mask = smoothstep(2.0, 22.0, depth) * (1.0 - 0.55 * visibility);
        vec3 acid = linear_color ? vec3(0.14, 0.95, 0.08) : vec3(0.32, 0.98, 0.20);
        // Suspended matter is a volume, not the fine web of light on the floor.
        vec2 cloud = texture(liquid_atlas_sampler, vec3(uv1 * 0.52 + curl * 0.065, 3.0)).ba;
        float plume = smoothstep(0.19, 0.81, cloud.y + curl.x * 0.15);
        float grit = mix(mud.r, mud.g, 0.62);
        acid *= (0.045 + 0.32 * plume + 0.16 * grit * plume) * mask;
        under += acid * fog;
        emission += acid * 0.32;
    }
#endif
    return under;
}

#ifdef LIQ_ATLAS
// A slow film collects at the bank. Quicker rising gas pockets stretch the
// film, break it, then leave a short-lived ring. Fade subpixel rings away.
vec3 liq_sludge(vec3 rgb, vec2 xy, float shore, float wake, float t, bool linear_color,
                float fog, vec3 scatter, inout vec3 emission) {
    vec2 u = xy * 0.0038 + vec2(0.006, -0.004) * t;
    vec2 curl = texture(liquid_atlas_sampler, vec3(u, 2.0)).ba - 0.5;
    vec2 eddy = texture(liquid_atlas_sampler, vec3(u * 2.37 - curl * 0.17, 2.0)).ba;
    float film = texture(liquid_atlas_sampler, vec3(u * 1.63 + curl * 0.21 + eddy * 0.063, 3.0)).a;
    float edge = 1.0 - smoothstep(1.0, 22.0, shore);
    float coverage = smoothstep(0.46, 0.66, film * 0.56 + eddy.x * 0.44 + curl.y * 0.27 + edge * 0.18 - abs(wake));
    float pocket = 0.0, rim = 0.0;
    if (liquid_optics.w >= 2.5) {
        vec2 grid = xy / 31.0 + t * vec2(0.04, -0.015);
        vec2 cell = floor(grid);
        vec3 seed = fract(vec3(cell.xyx) * vec3(0.1031, 0.11369, 0.13787));
        seed += dot(seed, seed.yzx + 19.19);
        vec3 rnd = fract((seed.xxy + seed.yxx) * seed.zyx);
        float phase = fract(t * (0.24 + rnd.z * 0.23) + rnd.x);
        vec2 dp = fract(grid) - 0.5 + (rnd.xy - 0.5) * 0.46;
        float r = length(dp);
        float aa = max(length(fwidth(grid)) * 0.52, 0.008);
        float radius = smoothstep(0.55, 0.90, phase) * (0.053 + rnd.y * 0.069)
                     + smoothstep(0.90, 1.0, phase) * 0.12;
        float life = smoothstep(0.54, 0.75, phase) * (1.0 - smoothstep(0.90, 1.0, phase))
                   * (1.0 - smoothstep(0.04, 0.11, aa));
        float glint = max(dot(dp, vec2(-0.6, 0.8)) / max(0.01, r), 0.0);
        rim = (1.0 - smoothstep(0.0, aa + 0.022, abs(r - radius))) * life
            * (0.08 + 0.58 * glint * glint);
        pocket = (1.0 - smoothstep(radius - aa, radius + aa, r)) * life;
    }
    vec3 scum = mix(vec3(0.14, 0.22, 0.045), vec3(0.47, 0.57, 0.10), eddy.y * 0.74);
    if (linear_color) scum = pow(scum, vec3(2.2));
    vec3 gas = vec3(0.38, 0.94, 0.12) * rim;
    emission += gas * 0.22;
    return mix(rgb, scum * fog + scatter, coverage * 0.75) * (1.0 - 0.55 * pocket) + gas * fog;
}
#endif

struct LiquidInterface {
    vec3 pos;
    vec3 V;
    vec3 ng;
    vec3 N;
    vec3 T;
    vec3 B;
    vec2 uv;
    vec3 heights; // ambient wave, simulated elevation, transported foam
    int kind;
    bool linear_color;
    bool exiting;
    float exposure;
    bool fall;
};

vec3 liq_resolve(LiquidInterface s, vec2 base, vec4 surface, vec3 env, vec4 planar,
                 float fresnel, float rough, vec3 glints, float fog, vec3 scatter,
                 inout vec3 emission) {
    float front = 1.0 / max(gl_FragCoord.w, 0.000001);
    float scale = length(s.pos - LIQ_EYE) / max(front, 0.001);
    float depth = liquid_flags.x > 0.5 ? max(liq_depth(base) - front, 0.0) : 64.0;
    float soft_z = smoothstep(0.0, 3.5, depth * scale);
    float contact = depth * scale * max(abs(dot(s.V, s.ng)), 0.18);
    if (abs(s.ng.z) > 0.99 && bank_info.x > 0.5)
        contact = liq_shore(s.pos, s.kind, contact);
    float thickness;
    vec3 under = liq_refract(base, front, depth, scale, s.V, s.ng, s.N, s.kind, s.exiting, thickness);
    float luma = dot(surface.rgb, vec3(0.2126, 0.7152, 0.0722));
    vec3 reflection = env * fog + scatter;
    float weight = clamp(fresnel, 0.0, 0.96);
    if (s.fall) {
        // A thin sheet transmits the background. Avoid treating the entire
        // empty room behind it as a deep column of water, and soften the
        // bottom plunge seam where the vertical sheet meets the pool.
        float froth = s.heights.x;
        float impact = 1.0 - smoothstep(0.0, 23.0, depth * scale);
        float seam = smoothstep(0.0, 5.5, depth * scale);
        vec3 foam = (vec3(0.60, 0.80, 0.84) * (0.085 + min(0.58, luma)) + env * 0.20);
        vec3 sheet = mix(surface.rgb, foam, froth * 0.73 + impact * 0.28);
        sheet = mix(sheet, planar.rgb, planar.a * 0.28);
        float alpha = clamp((0.13 + froth * 0.56 + impact * 0.26) * mix(0.26, 1.0, seam), 0.0, 0.94);
        return mix(under, sheet * fog + scatter, alpha) + glints * fog * 0.28;
    }
    if (s.exiting) {
        // Snell's window: sin(theta_c) = n_air / n_water. Compute physical
        // internal Fresnel inside the window and smoothly enter total internal
        // reflection across the antialiased critical angle band.
        float ndv = clamp(dot(s.N, s.V), 0.0, 1.0);
        float eta_in = s.kind == 1 ? 1.40 : 1.3333;
        float critical = s.kind == 1 ? 0.714 : 0.66144;
        float band = clamp(fwidth(ndv), 0.025, 0.085);
        float sin2_t = min(1.0, max(0.0, 1.0 - ndv * ndv) * eta_in * eta_in);
        float cos_t = sqrt(max(1.0 - sin2_t, 0.0));
        float f0_in = s.kind == 1 ? 0.032 : 0.02;
        float f_in = f0_in + (1.0 - f0_in) * pow(1.0 - cos_t, 5.0);
        float tir = 1.0 - smoothstep(critical - band, critical + band, ndv);
        weight = clamp(mix(f_in, 0.92, tir), 0.02, 0.94);
        vec3 tint = s.kind == 1 ? vec3(0.06, 0.28, 0.05) :
                    (s.kind == 3 ? vec3(0.10, 0.015, 0.015) : vec3(0.06, 0.22, 0.28));
        if (s.linear_color) tint = pow(tint, vec3(2.2));
        reflection = (tint * max(luma, 0.45) + surface.rgb * 0.18) * fog + scatter;
    } else {
        if (liquid_optics.z > 0.001 && liquid_flags.x > 0.5) {
            vec2 parallax = vec2(dot(s.V, s.T), dot(s.V, s.B)) / (abs(dot(s.V, s.ng)) + 0.38);
            if (s.kind == 0 && liquid_optics.w >= 1.5)
                thickness *= mix(1.34, 0.77, s.exposure);
            under = liq_absorb(under, thickness, s.kind, luma, s.linear_color, fog,
                               scatter, s.uv, parallax, emission);
        }
        float a = clamp(surface.a, 0.0, 1.0);
        float tint = s.kind == 1 ? clamp(a * 0.48, 0.14, 0.52) :
                     s.kind == 3 ? clamp(a * 0.55, 0.18, 0.58) :
                     s.kind == 4 ? clamp(a * 0.35, 0.08, 0.40) : clamp(a * 0.28, 0.06, 0.30);
        under = mix(under, surface.rgb * fog + scatter, tint * soft_z);
        // Subtle local wave sheen keeps dim indoor water readable when no strong
        // sky/planar/RT reflection dominates the surface.
        if (s.kind == 0 && planar.a < 0.5) {
            float graze = pow(1.0 - clamp(dot(s.N, s.V), 0.0, 1.0), 3.0);
            float crest_sheen = 0.12 + 0.18 * clamp(s.heights.x, 0.0, 1.0);
            reflection += surface.rgb * (graze * crest_sheen * (1.0 - planar.a) * fog);
        }
    }
    if (ripple_params[0].z > 0.5 && planar.a < 0.98 && weight > 0.01) {
        float confidence;
        vec3 ssr = liq_eval_ssr(s.pos, reflect(-s.V, s.N), rough, confidence);
        reflection = mix(reflection, ssr, confidence);
    }
    vec3 result = liq_composite(under, reflection, planar, weight * soft_z, glints, soft_z * fog);

#ifdef LIQ_ATLAS
    if (!s.exiting && s.kind == 1 && liquid_optics.w >= 1.5 && abs(s.ng.z) > 0.70)
        result = liq_sludge(result, s.uv, contact, s.heights.y, liquid_wave.x * liquid_wave.w,
                            s.linear_color, fog, scatter, emission);
    if (!s.exiting && liquid_optics.w >= 1.5 && s.kind != 4 && liquid_surface.x > 0.001) {
        vec3 light = surface.rgb * 1.15 + env * 0.22;
        float activity = s.kind == 0 ? mix(0.35, 0.92, s.exposure) : 1.0;
        activity = min(1.0, activity + s.heights.z * 5.0);
        result = liq_foam(result, s.kind, contact, soft_z * activity, s.uv * (liquid_wave.z * 0.145),
                          s.heights, s.N, s.T, s.B, light, fog, scatter, s.linear_color, emission);
    }
#endif
    return result;
}

vec3 liq_lava_edge(vec3 color, vec2 base, inout vec3 emission) {
    if (liquid_flags.x > 0.5 && liquid_optics.w >= 1.5) {
        float depth = liq_depth(base) - 1.0 / max(gl_FragCoord.w, 0.000001);
        float rim = 1.0 - smoothstep(0.0, 9.0, depth);
        vec3 glow = vec3(1.0, 0.26, 0.035) * rim * smoothstep(0.08, 0.72, emission.r);
        color += glow * 0.48;
        emission += glow * 0.36;
    }
    return color;
}
#endif

#ifdef LIQ_PLANAR
vec4 liq_planar(vec2 uv, vec3 V, vec3 ng, vec3 normal, float strength, int kind) {
    // The reflection camera mirrors the vertical axis. Perturb the reflected
    // ray in that frame and reduce travel at the edge, keeping the valid
    // unperturbed sample instead of switching to the sky in a screen border.
    vec3 delta = reflect(reflect(-V, normal) - reflect(-V, ng), ng);
    vec2 offset = liq_project_slope(delta) * liquid_surface.zw * 0.14;
    vec2 border = min(uv, 1.0 - uv);
    offset *= min(1.0, 0.055 / max(length(offset), 0.00001));
    offset *= smoothstep(vec2(0.0), abs(offset) * 1.5 + 0.003, border);
    vec2 tc = clamp(uv + offset, vec2(0.001), vec2(0.999));
    float valid = smoothstep(-0.02, 0.0, min(border.x, border.y));
    float weight = valid * clamp(strength, 0.0, 1.0) * (kind == 1 ? 0.36 : 1.0);
    return vec4(textureLod(reflect_sampler, tc, 0.0).rgb, weight);
}
#endif

// Flow along texture space while the larger basalt plates move in world
// space. Two phases make the reset invisible. Use the smooth curl channels
// instead of the crust normals, which change abruptly at the fissures.
vec3 liq_lava(vec2 world_uv, vec2 base_uv, vec2 flow, float wave, vec3 base,
              vec3 V, vec3 ng, vec3 T, vec3 B, vec3 slope, vec3 env, bool linear_color,
              out vec3 normal, out float crust, out vec3 emission) {
    vec3 lit = base;
    vec4 rock = vec4(0.5, 0.5, 0.55, 0.5);
    float hearth = 0.5;
    float t = liquid_wave.x * liquid_wave.w;
#ifdef LIQ_ATLAS
    vec2 uv = world_uv / 96.0;
    if (liquid_optics.w >= 1.5) {
        vec2 phase = fract(t * 0.20 + vec2(0.0, 0.5)) - 0.5;
        float blend = smoothstep(0.0, 0.5, abs(phase.x));
        vec2 curl = texture(liquid_atlas_sampler, vec3(uv * 0.47 + t * vec2(0.010, -0.008), 2.0)).ba - 0.5;
        vec2 velocity = curl * 0.80 + flow * 0.55;
        vec2 a = velocity * phase.x, b = velocity * phase.y;
        base = mix(LIQ_BASE(base_uv - a * 0.24).rgb, LIQ_BASE(base_uv - b * 0.24).rgb, blend);
        // Keep the bulk flow coherent over several plates, with a slower
        // cooling front than the small moving cracks in the crust.
        uv = uv * 0.48 + curl * 0.043 - flow * (0.02 * t);
        hearth = texture(liquid_atlas_sampler, vec3(uv * 0.63 + t * 0.008, 2.0)).b;
        rock = mix(texture(liquid_atlas_sampler, vec3(uv - a * 0.32, 3.0)),
                   texture(liquid_atlas_sampler, vec3(uv - b * 0.32, 3.0)), blend);
    } else {
        rock = texture(liquid_atlas_sampler, vec3(uv + flow * (t * 0.05), 3.0));
    }
#endif
    vec2 crust_slope = (rock.rg * 2.0 - 1.0) * 0.62;
    normal = normalize(ng + T * crust_slope.x + B * crust_slope.y + slope * 0.16);
    if (dot(normal, V) < 0.0) normal = -normal;
    vec3 srgb = linear_color ? pbr_lin_to_srgb(max(base, vec3(0.0))) : clamp(base, 0.0, 1.0);
    float heat = clamp(dot(srgb, vec3(0.64, 0.28, 0.08)) * 1.20, 0.0, 1.0);
    float pulse = sin(t * 1.15 + rock.a * 6.2831853 + wave * 2.0);
    float cracks = 1.0 - rock.b;
    float fissure = heat * 0.94 + cracks * 0.40 + (rock.a - 0.5) * 0.22 + pulse * 0.056 + wave * 0.08 - 0.20;
    if (liquid_optics.w >= 1.5) {
        float cycle = sin(0.74 * t + hearth * 5.0 + rock.a * 7.0);
        fissure = cracks * 0.60 + heat * 0.26 + (hearth - 0.5) * 0.56
                + (rock.a - 0.44) * 0.55 + cycle * 0.08 + pulse * 0.035;
    }
    float molten = smoothstep(0.13, 0.81, fissure);
    float vein = smoothstep(0.57, 0.95, fissure) * (0.30 + 0.70 * cracks);
    crust = 1.0 - molten;
    vec3 basalt = base * (linear_color ? vec3(0.14, 0.042, 0.014) : vec3(0.20, 0.085, 0.042))
                + (linear_color ? vec3(0.010, 0.0018, 0.0005) : vec3(0.055, 0.014, 0.006));
    float fresnel = liq_env_fresnel(0.035, 0.78, clamp(dot(normal, V), 0.0, 1.0));
    basalt *= (0.45 + 0.55 * max(normal.z, 0.0)) * (0.55 + rock.a);
    if (liquid_optics.w >= 1.5) {
        vec3 stone = mix(vec3(0.031, 0.022, 0.019), vec3(0.17, 0.095, 0.066), rock.a);
        if (!linear_color) stone = pbr_lin_to_srgb(stone);
        basalt = stone * (0.36 + 0.64 * max(normal.z, 0.0)) * (0.58 + min(lit, vec3(1.3)));
    }
    basalt += env * vec3(1.0, 0.58, 0.32) * (fresnel * 0.24);
    vec3 magma = linear_color ? vec3(0.76, 0.052, 0.003) : vec3(0.86, 0.18, 0.024);
    vec3 hot = linear_color ? vec3(1.70, 0.28, 0.015) : vec3(1.20, 0.46, 0.068);
    vec3 core = linear_color ? vec3(2.20, 0.50, 0.038) : vec3(1.40, 0.65, 0.13);
    vec3 tint = clamp(base * (linear_color ? 1.90 : 1.38), vec3(0.42, 0.10, 0.025), vec3(1.48, 1.15, 0.88));
    vec3 glow = mix(magma, hot, pow(molten, 1.30)) * mix(vec3(1.0), tint, 0.62) + core * (vein * 0.45);
    if (liquid_optics.w >= 1.5)
        glow += (linear_color ? vec3(0.61, 0.86, 0.21) : vec3(0.34, 0.47, 0.14)) * vein * vein;
    emission = glow * (smoothstep(0.48, 0.95, molten) * 0.50 + vein * 0.34);
    if (liquid_optics.w >= 1.5) emission *= 0.54;
    return mix(basalt, glow, molten);
}
