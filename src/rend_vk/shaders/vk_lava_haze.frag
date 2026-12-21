#version 450

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    layout(offset = 80)    vec4 view_origin;
    layout(offset = 96)    vec4 shadow_fog_color_density;
    layout(offset = 112)   vec4 shadow_heightfog_start;
    layout(offset = 144)   vec4 shadow_fog_params;
    layout(offset = 11520) vec4 fx_params;
    layout(offset = 11600) vec4 present_world;
    layout(offset = 12288) vec4 liquid_optics;
    layout(offset = 12320) vec4 liquid_bounds;
    layout(offset = 12448) mat4 liquid_inv_view_proj;
    layout(offset = 12784) vec4 liquid_haze_grid;
    layout(offset = 12800) vec4 liquid_haze_params;
};
layout(set = 2, binding = 13) uniform sampler2DArray liquid_atlas_sampler;
layout(set = 3, binding = 0)  uniform sampler2D refract_sampler;
layout(set = 3, binding = 2)  uniform sampler2D liquid_depth_sampler;
layout(set = 3, binding = 3)  uniform sampler2D liquid_haze_sampler;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;
#ifdef VK_WORLD_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

vec3 haze_reconstruct_world(vec2 tc, float raw_d) {
    // Negative-Y world viewport maps ndc.y = +1 to v = 0 and gl_Position.z = (clip.z + clip.w) * 0.5.
    vec4 clip = vec4(tc.x * 2.0 - 1.0, 1.0 - tc.y * 2.0, raw_d * 2.0 - 1.0, 1.0);
    vec4 w4 = liquid_inv_view_proj * clip;
    return w4.xyz / max(abs(w4.w), 1e-6) * ((w4.w >= 0.0) ? 1.0 : -1.0);
}

void main() {
    float str = liquid_haze_params.w;
    if (str <= 0.001 || liquid_haze_grid.z <= 0.0 || liquid_haze_grid.w <= 0.0) {
        discard;
    }
    vec2 uv = clamp(in_uv, liquid_bounds.xy, liquid_bounds.zw);
    float raw_d = texture(liquid_depth_sampler, uv).r;
    vec3 cam_pos = view_origin.xyz;
    vec3 wp = haze_reconstruct_world(in_uv, min(raw_d, 0.999));
    vec3 to_p = wp - cam_pos;
    float len_p = length(to_p);
    if (len_p < 1e-4) {
        discard;
    }
    vec3 ray_dir = to_p / len_p;
    float t_scene = (raw_d >= 0.99995) ? 2048.0 : len_p;

    vec3 bmin = vec3(liquid_haze_grid.xy, liquid_haze_params.x);
    vec3 bmax = vec3(liquid_haze_grid.xy + 1.0 / liquid_haze_grid.zw,
                     liquid_haze_params.x + liquid_haze_params.y + liquid_haze_params.z);
    vec3 inv_d = 1.0 / mix(ray_dir, vec3(1e-6), lessThan(abs(ray_dir), vec3(1e-6)));
    vec3 t_a = (bmin - cam_pos) * inv_d;
    vec3 t_b = (bmax - cam_pos) * inv_d;
    vec3 t_lo = min(t_a, t_b);
    vec3 t_hi = max(t_a, t_b);
    float t_enter = max(max(t_lo.x, t_lo.y), t_lo.z);
    float t_exit  = min(min(t_hi.x, t_hi.y), t_hi.z);
    float t0 = max(t_enter, 12.0);
    float t1 = min(t_exit, t_scene);
    if (t1 <= t0 + 0.5) {
        discard;
    }

    float t_end = min(t1, t0 + 768.0);
    int steps = (liquid_optics.w >= 2.5) ? 14 : 10;
    float dt = (t_end - t0) / float(steps);
    float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec2 accum_disp = vec2(0.0);
    float accum_dens = 0.0;
    float accum_glow = 0.0;
    float t_first_hit = t_end;
    float max_h = max(liquid_haze_params.z, 1.0);
    float rise1 = fx_params.y * 1.15;
    float rise2 = fx_params.y * 1.85;

    for (int i = 0; i < 14; ++i) {
        if (i >= steps) break;
        float t = t0 + (float(i) + jit) * dt;
        vec3 p = cam_pos + ray_dir * t;
        vec2 guv = (p.xy - liquid_haze_grid.xy) * liquid_haze_grid.zw;
        if (guv.x <= 0.0 || guv.x >= 1.0 || guv.y <= 0.0 || guv.y >= 1.0) continue;
        vec4 hc = texture(liquid_haze_sampler, guv);
        float plume_h = hc.g * max_h;
        float base_z = liquid_haze_params.x + hc.r * liquid_haze_params.y;
        float h = p.z - base_z;
        if (plume_h > 2.0 && h >= 0.5 && h <= plume_h) {
            float v_bot  = smoothstep(0.5, 9.0, h);
            float v_alt  = pow(clamp(1.0 - h / max_h, 0.0, 1.0), 1.35);
            float v_ceil = smoothstep(0.0, 12.0, plume_h - h);
            float dist_a = 1.0 - smoothstep(560.0, 1180.0, t);
            float local_d = hc.b * v_bot * v_alt * v_ceil * dist_a;
            if (local_d > 0.002) {
                t_first_hit = min(t_first_hit, t);
                vec2 t_uv1 = vec2((p.x + p.y) * 0.0085 + sin(p.z * 0.032 - rise1) * 0.14,
                                  p.z * 0.0115 - rise1 * 0.34);
                vec2 t_uv2 = vec2((p.x - p.y) * 0.0145 - cos(p.z * 0.048 - rise2) * 0.12,
                                  p.z * 0.0210 - rise2 * 0.48);
                vec2 n1 = texture(liquid_atlas_sampler, vec3(t_uv1, 0.0)).rg * 2.0 - 1.0;
                vec2 n2 = texture(liquid_atlas_sampler, vec3(t_uv2, 2.0)).ba * 2.0 - 1.0;
                vec2 wave = n1 * 0.65 + n2 * 0.45;
                float step_w = local_d * (dt / 108.0) * (0.75 + 0.52 * sin(rise1 * 0.64 + dot(p.xy, vec2(0.037, 0.024))));
                accum_disp += wave * (step_w * clamp(150.0 / max(t, 45.0), 0.38, 1.65));
                accum_dens += step_w;
                float low_heat = clamp(1.0 - h / 78.0, 0.0, 1.0);
                accum_glow += step_w * low_heat * low_heat;
            }
        }
    }

    if (accum_dens <= 0.003) {
        discard;
    }

    float behind_len = clamp((t_scene - t_first_hit) / 26.0, 0.0, 1.0);
    vec2 disp_uv = vec2(accum_disp.x, -accum_disp.y) * (0.0145 * str * behind_len);
    float dlen = length(disp_uv);
    float max_disp = 0.0165 * str;
    if (dlen > max_disp && dlen > 1e-6) {
        disp_uv *= max_disp / dlen;
    }

    vec2 uv_s = clamp(uv + disp_uv, liquid_bounds.xy, liquid_bounds.zw);
    float tap_d = texture(liquid_depth_sampler, uv_s).r;
    if (tap_d < 0.99995 && tap_d < raw_d) {
        float t_tap = length(haze_reconstruct_world(uv_s, tap_d) - cam_pos);
        if (t_tap < t_first_hit - 3.0) {
            vec2 uv_h = clamp(uv + disp_uv * 0.38, liquid_bounds.xy, liquid_bounds.zw);
            float tap_hd = texture(liquid_depth_sampler, uv_h).r;
            if (tap_hd < 0.99995 && tap_hd < raw_d) {
                float t_htap = length(haze_reconstruct_world(uv_h, tap_hd) - cam_pos);
                uv_s = (t_htap < t_first_hit - 3.0) ? uv : uv_h;
            } else {
                uv_s = uv_h;
            }
        }
    }

    vec3 scene_col = textureLod(refract_sampler, uv_s, 0.0).rgb;
    float haze_fog_t = 1.0;
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    if ((fog_flags & 1u) != 0u && shadow_fog_color_density.a > 1e-6) {
        float fd = shadow_fog_color_density.a * t_first_hit;
        haze_fog_t *= exp(-(fd * fd));
    }
    if ((fog_flags & 2u) != 0u && shadow_fog_params.x > 1e-6 && shadow_fog_params.y > 1e-6) {
        vec3 p_hit = cam_pos + ray_dir * t_first_hit;
        float h_eye = cam_pos.z - shadow_heightfog_start.w;
        float h_pos = p_hit.z - shadow_heightfog_start.w;
        float h_k = shadow_fog_params.y;
        float h_m = clamp(-h_k * min(h_eye, h_pos), -80.0, 40.0);
        float h_u = h_k * abs(p_hit.z - cam_pos.z);
        float h_rat = (h_u > 1e-3) ? ((1.0 - exp(-h_u)) / h_u) : (1.0 - h_u * (0.5 - h_u * (1.0 / 6.0)));
        float h_ext = 1.0 - exp(-max(t_first_hit * exp(h_m) * h_rat, 0.0));
        haze_fog_t *= 1.0 - (1.0 - exp(-(shadow_fog_params.x * t_first_hit))) * h_ext;
    }
    bool is_lin = (present_world.x > 0.5);
    float glow_amt = clamp(1.0 - exp(-accum_glow * 0.48 * str), 0.0, 0.20) * haze_fog_t;
    vec3 heat_tint = is_lin ? vec3(0.48, 0.068, 0.006) : vec3(0.65, 0.20, 0.038);
    vec3 out_rgb = scene_col + heat_tint * glow_amt;
    float haze_a = clamp(smoothstep(0.003, 0.035, accum_dens), 0.0, 1.0) * mix(0.35, 1.0, haze_fog_t);
    out_color = vec4(out_rgb, haze_a);
#ifdef VK_WORLD_BLOOM_MRT
    // SRC_ALPHA, ONE_MINUS_SRC_ALPHA with alpha=0 leaves lava bloom MRT untouched.
    out_bloom = vec4(0.0);
#endif
}
