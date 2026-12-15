#version 450

#define VK_SHADOW_MAX_PAGES 64
#define VK_SHADOW_MAX_DLIGHTS 64
#define VK_SHADOW_RESOLUTION_POOL_COUNT 7

struct vol_local_t {
    vec4 center_radius;
    vec4 half_extents_pad;
    vec4 axis_x_density;
    vec4 axis_y_flags;
    vec4 axis_z_aniso;
    vec4 color_scatter;
};

struct shadow_page_t {
    mat4 matrix;
    vec4 params;
    vec4 location;
};

struct shadow_dlight_t {
    vec4 position_radius;
    vec4 color_intensity;
    vec4 cone;
    vec4 shadow_pages0;
    vec4 shadow_pages1;
};

layout(push_constant) uniform RayPush {
    vec4 target_size; /* xy = half-res target dims, zw = inv half-res dims */
} ray_push;

layout(std140, set = 0, binding = 0) uniform VolumetricsBlock {
    vec4 v_grid_dims;
    vec4 v_depth_params;
    vec4 v_view_origin;
    vec4 v_view_forward;
    vec4 v_view_right;
    vec4 v_view_up;
    vec4 v_prev_origin;
    vec4 v_prev_forward;
    vec4 v_prev_right;
    vec4 v_prev_up;
    vec4 v_jitter_params;
    vec4 v_media_global;
    vec4 v_media_height;
    vec4 v_media_height2;
    vec4 v_media_height_end;
    vec4 v_map_fog_params;
    vec4 v_media_underwater;
    vec4 v_media_underwater2;
    vec4 v_sun_dir_int;
    vec4 v_sun_color_active;
    vec4 v_sky_ambient_pad;
    vec4 v_limits_debug;
    vec4 v_counts_params;
    vec4 v_viewport_depth;
    vol_local_t v_volumes[16];
};

layout(set = 0, binding = 1) uniform sampler2D u_scene_depth;

layout(set = 1, binding = 0) uniform sampler2DArray shadow_sampler[VK_SHADOW_RESOLUTION_POOL_COUNT];
layout(std140, set = 1, binding = 1) uniform ShadowPages {
    vec4 shadow_global;
    vec4 shadow_sun;
    vec4 shadow_moment_tuning;
    vec4 shadow_glowmap_tuning;
    vec4 shadow_dlight_count;
    vec4 view_origin;
    vec4 shadow_fog_color_density;
    vec4 shadow_heightfog_start;
    vec4 shadow_heightfog_end;
    vec4 shadow_fog_params;
    vec4 cluster_view_right;
    vec4 cluster_view_up;
    vec4 cluster_view_forward;
    vec4 cluster_view_origin;
    vec4 cluster_viewport;
    vec4 cluster_depth;
    shadow_page_t shadow_pages[VK_SHADOW_MAX_PAGES];
    shadow_dlight_t shadow_dlights[VK_SHADOW_MAX_DLIGHTS];
    vec4 fx_params;
    mat4 reflect_vp;
    vec4 present_world;
    vec4 depth_fade_params;
    vec4 ripple_pos[4];
    vec4 ripple_params[4];
    vec4 r11_lighting;
    vec4 r11_sun_dir;
    vec4 r11_sun_color;
    vec4 r11_sky_ambient;
    vec4 r11_gi_mins;
    vec4 r11_gi_inv_size;
    vec4 r11_view_dir;
    vec4 r12_vol;
    vec4 r12_vol2;
    vec4 r12_vol_depth;
    vec4 r10_pbr;
    vec4 r10_pbr2;
    vec4 r16_pbr_ext;
    vec4 r18_shadow_fx;
    vec4 r15_cookies;
    vec4 r14_ssr;
};
layout(set = 1, binding = 12) uniform sampler2DArray light_cookie_atlas;
layout(std430, set = 1, binding = 5) readonly buffer LightTable {
    shadow_dlight_t lights[];
} light_table;
layout(std430, set = 1, binding = 6) readonly buffer ShadowPageTable {
    shadow_page_t pages[];
} shadow_page_table;

layout(location = 0) out vec4 o_color;

vec3 vol_eval_cookie(shadow_dlight_t lt, vec3 light_to_pos) {
    if (r15_cookies.x < 0.5) return vec3(1.0);
    int pkd = int(floor(lt.shadow_pages1.w + 0.5));
    int cidx = (pkd >> 1) & 31;
    if (cidx <= 0 || float(cidx) >= r15_cookies.y) return vec3(1.0);
    float d = length(light_to_pos);
    if (d <= 1e-4) return vec3(1.0);
    vec3 dir = light_to_pos / d;
    float rot = float((pkd >> 6) & 63) * (6.28318530718 / 64.0);
    if (cidx == 4) rot += r15_cookies.z * 1.8;
    vec2 uv;
    if (lt.cone.w != 0.0 && cidx != 3 && cidx != 4 && cidx != 7) {
        vec3 fwd = normalize(lt.cone.xyz);
        vec3 up_ref = (abs(fwd.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 right = normalize(cross(fwd, up_ref));
        vec3 up = cross(right, fwd);
        float z = max(dot(dir, fwd), 0.05);
        float tan_h = sqrt(max(1.0 - lt.cone.w * lt.cone.w, 0.01)) / max(lt.cone.w, 0.08);
        vec2 p = vec2(dot(dir, right), dot(dir, up)) / (z * tan_h);
        float c = cos(rot), s = sin(rot);
        p = vec2(p.x * c - p.y * s, p.x * s + p.y * c);
        uv = clamp(p * 0.5 + vec2(0.5), vec2(0.01), vec2(0.99));
    } else {
        float c = cos(rot), s = sin(rot);
        vec3 rdir = vec3(dir.x * c - dir.y * s, dir.x * s + dir.y * c, dir.z);
        vec3 a = abs(rdir);
        vec2 oct = rdir.xy / max(a.x + a.y + a.z, 1e-5);
        if (rdir.z < 0.0) oct = (vec2(1.0) - abs(oct.yx)) * vec2(oct.x >= 0.0 ? 1.0 : -1.0, oct.y >= 0.0 ? 1.0 : -1.0);
        uv = clamp(oct * 0.5 + vec2(0.5), vec2(0.004), vec2(0.996));
    }
    return textureLod(light_cookie_atlas, vec3(uv, float(cidx)), 0.0).rgb;
}

float vol_hash31(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

float vol_noise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = vol_hash31(i + vec3(0.0, 0.0, 0.0));
    float n100 = vol_hash31(i + vec3(1.0, 0.0, 0.0));
    float n010 = vol_hash31(i + vec3(0.0, 1.0, 0.0));
    float n110 = vol_hash31(i + vec3(1.0, 1.0, 0.0));
    float n001 = vol_hash31(i + vec3(0.0, 0.0, 1.0));
    float n101 = vol_hash31(i + vec3(1.0, 0.0, 1.0));
    float n011 = vol_hash31(i + vec3(0.0, 1.0, 1.0));
    float n111 = vol_hash31(i + vec3(1.0, 1.0, 1.0));
    float nx00 = mix(n000, n100, f.x);
    float nx10 = mix(n010, n110, f.x);
    float nx01 = mix(n001, n101, f.x);
    float nx11 = mix(n011, n111, f.x);
    float nxy0 = mix(nx00, nx10, f.y);
    float nxy1 = mix(nx01, nx11, f.y);
    return mix(nxy0, nxy1, f.z);
}

vec4 vol_eval_media(vec3 wpos) {
    float noise_mod = 1.0;
    if (v_media_height2.z > 0.001) {
        vec3 np = wpos * v_media_height2.w + vec3(v_view_origin.w * 0.10, v_view_origin.w * 0.06, -v_view_origin.w * 0.05);
        float n = vol_noise3(np) * 0.65 + vol_noise3(np * 2.07 + vec3(7.3, 1.9, 4.1)) * 0.35;
        noise_mod = mix(1.0, 0.50 + n * 1.00, v_media_height2.z);
    }

    bool fog_replace = (v_map_fog_params.x > 0.5);
    float map_noise = fog_replace ? mix(1.0, noise_mod, 0.45) : noise_mod;
    float sigma_t = v_media_global.a * map_noise;
    vec3 sigma_s = v_media_global.rgb * sigma_t;

    if (v_media_height.a > 0.00001 && v_media_height2.y > 0.00001) {
        float h = max(wpos.z - v_media_height2.x, 0.0);
        float hd = v_media_height.a * exp(-min(v_media_height2.y * h, 80.0)) * map_noise;
        float h_span = v_media_height_end.w - v_media_height2.x;
        float h_frac = (abs(h_span) > 1e-4)
            ? clamp((wpos.z - v_media_height2.x) / h_span, 0.0, 1.0)
            : 0.0;
        vec3 h_col = mix(v_media_height.rgb, v_media_height_end.rgb, h_frac);
        if (v_map_fog_params.w > 1.5) {
            vec3 hc = max(h_col, vec3(0.0));
            h_col = mix(hc * (1.0 / 12.92),
                        pow((hc + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)),
                        step(vec3(0.04045), hc));
        }
        sigma_t += hd;
        sigma_s += h_col * hd;
    }

    if (v_media_underwater.a > 0.004) {
        float uw_d = v_media_underwater2.x * v_media_underwater.a * mix(1.0, noise_mod, 0.55);
        sigma_t += uw_d;
        sigma_s += v_media_underwater.rgb * uw_d;
    }

    int vol_cnt = int(v_counts_params.y + 0.5);
    for (int i = 0; i < 16; ++i) {
        if (i >= vol_cnt) break;
        vec3 delta = wpos - v_volumes[i].center_radius.xyz;
        float br = v_volumes[i].center_radius.w;
        if (dot(delta, delta) > br * br) continue;
        vec3 local_p = vec3(
            dot(delta, v_volumes[i].axis_x_density.xyz),
            dot(delta, v_volumes[i].axis_y_flags.xyz),
            dot(delta, v_volumes[i].axis_z_aniso.xyz));
        vec3 he = max(v_volumes[i].half_extents_pad.xyz, vec3(1.0));
        vec3 q = abs(local_p) / he;
        float m = max(q.x, max(q.y, q.z));
        if (m >= 1.0) continue;
        float feather = clamp(v_volumes[i].half_extents_pad.w, 0.05, 1.0);
        float mask = smoothstep(1.0, max(1.0 - feather, 0.0), m);
        float ld = v_volumes[i].axis_x_density.w * mask * noise_mod;
        sigma_t += ld;
        sigma_s += v_volumes[i].color_scatter.rgb * (ld * v_volumes[i].color_scatter.w);
    }

    return vec4(max(sigma_s, vec3(0.0)), max(sigma_t, 0.0));
}

float vol_near_ramp(float dist) {
    float t = clamp(dist * (1.0 / 48.0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

vec3 vol_soft_ceiling(vec3 x, float lim) {
    float l = max(lim, 0.001);
    return l * (vec3(1.0) - exp(-max(x, vec3(0.0)) / l));
}

float vol_multi_transmittance(float tau) {
    float t = max(tau, 0.0);
    return 0.65 * exp(-t) + 0.35 * exp(-0.25 * t);
}

float vol_hg_phase(float cos_theta, float g) {
    float g2 = g * g;
    float d = max(1.0 + g2 - 2.0 * g * cos_theta, 0.0001);
    return (1.0 - g2) / (12.5663706 * d * sqrt(d));
}

float vol_lin_depth(float raw_d) {
    float zn = v_viewport_depth.z;
    float zf = v_viewport_depth.w;
    float z = raw_d * 2.0 - 1.0;
    return (2.0 * zn * zf) / max(zf + zn - z * (zf - zn), 1e-5);
}

float vol_sample_pool_depth(int pool, float layer, vec2 uv) {
    switch (pool) {
        case 0: return textureLod(shadow_sampler[0], vec3(uv, layer), 0.0).r;
        case 1: return textureLod(shadow_sampler[1], vec3(uv, layer), 0.0).r;
        case 2: return textureLod(shadow_sampler[2], vec3(uv, layer), 0.0).r;
        case 3: return textureLod(shadow_sampler[3], vec3(uv, layer), 0.0).r;
        case 4: return textureLod(shadow_sampler[4], vec3(uv, layer), 0.0).r;
        case 5: return textureLod(shadow_sampler[5], vec3(uv, layer), 0.0).r;
        default: return textureLod(shadow_sampler[6], vec3(uv, layer), 0.0).r;
    }
}

float vol_page_bias(shadow_page_t sp, float clip_w) {
    float raw_bias = sp.params.z;
    float near_z = sp.location.z;
    float inv_range = sp.location.w;
    if (inv_range > 0.0 && raw_bias > 0.0) {
        float persp_scale = near_z / max(clip_w * clip_w, near_z * near_z);
        return clamp(raw_bias * persp_scale * 2.5, 0.00001, 0.004);
    }
    return clamp(max(raw_bias * 2.5, 0.0006), 0.0006, 0.008);
}

float vol_sample_shadow_page(int page, vec3 wpos) {
    if (page < 0 || page >= int(shadow_global.x + 0.5)) return 1.0;
    shadow_page_t sp = shadow_page_table.pages[page];
    vec4 clip = sp.matrix * vec4(wpos, 1.0);
    if (clip.w <= 0.0001) return 1.0;
    vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);
    if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;
    int pool = clamp(int(sp.location.y + 0.5), 0, VK_SHADOW_RESOLUTION_POOL_COUNT - 1);
    int packed_l = max(int(sp.location.x + 0.5), 0);
    float layer = float(packed_l & 511);
    float d_map = vol_sample_pool_depth(pool, layer, clamp(tc.xy, vec2(0.0005), vec2(0.9995)));
    int dyn_l = (packed_l >> 9) - 1;
    if (dyn_l >= 0) {
        d_map = min(d_map, vol_sample_pool_depth(pool, float(dyn_l), clamp(tc.xy, vec2(0.0005), vec2(0.9995))));
    }
    float bias = vol_page_bias(sp, clip.w);
    return (tc.z - bias <= d_map) ? 1.0 : 0.0;
}

float vol_sun_shadow(vec3 wpos) {
    if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;
    int first_p = int(shadow_sun.x + 0.5);
    int cnt = int(shadow_sun.y + 0.5);
    for (int i = 0; i < 4; ++i) {
        if (i >= cnt) break;
        int p = first_p + i;
        if (p < 0 || p >= int(shadow_global.x + 0.5)) continue;
        shadow_page_t sp = shadow_page_table.pages[p];
        vec4 clip = sp.matrix * vec4(wpos, 1.0);
        if (clip.w <= 0.0001) continue;
        vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);
        if (any(lessThan(tc, vec3(0.01))) || any(greaterThan(tc, vec3(0.99)))) continue;
        int pool = clamp(int(sp.location.y + 0.5), 0, VK_SHADOW_RESOLUTION_POOL_COUNT - 1);
        int packed_l = max(int(sp.location.x + 0.5), 0);
        float layer = float(packed_l & 511);
        float d_map = vol_sample_pool_depth(pool, layer, clamp(tc.xy, vec2(0.0005), vec2(0.9995)));
        float bias = vol_page_bias(sp, clip.w);
        return (tc.z - bias <= d_map) ? 1.0 : 0.0;
    }
    return 1.0;
}

float vol_light_shadow(shadow_dlight_t lt, vec3 wpos) {
    float kind = lt.shadow_pages1.z;
    if (kind < 0.5) return 1.0;
    float page_f;
    if (kind < 1.5) {
        vec3 d = wpos - lt.position_radius.xyz;
        vec3 ad = abs(d);
        int face = (ad.x >= ad.y && ad.x >= ad.z) ? (d.x >= 0.0 ? 0 : 1)
                 : (ad.y >= ad.z) ? (d.y >= 0.0 ? 2 : 3) : (d.z >= 0.0 ? 4 : 5);
        page_f = (face < 4) ? lt.shadow_pages0[face] : lt.shadow_pages1[face - 4];
    } else {
        page_f = lt.shadow_pages0.x;
    }
    if (page_f < 0.0) return 1.0;
    return vol_sample_shadow_page(int(page_f + 0.5), wpos);
}

void main() {
    vec2 v_tc = clamp(gl_FragCoord.xy * ray_push.target_size.zw, vec2(0.0005), vec2(0.9995));
    float raw_d = texture(u_scene_depth, v_tc).r;
    if (raw_d <= 0.305) {
        o_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    bool is_sky = (raw_d >= 0.9998);
    float scene_z_raw = is_sky ? v_depth_params.y : vol_lin_depth(raw_d);
    float scene_z = min(scene_z_raw, v_depth_params.y);
    float t_start = v_depth_params.x;
    float t_end = max(scene_z, t_start + 1.0);
    vec2 ndc = v_tc * 2.0 - 1.0;
    vec3 ray_vec = v_view_forward.xyz
                 + v_view_right.xyz * (ndc.x * v_view_right.w)
                 + v_view_up.xyz * (ndc.y * v_prev_origin.w * v_view_up.w);
    float ray_len = length(ray_vec);
    vec3 vdir = ray_vec / max(ray_len, 1e-4);

    int steps = clamp(int(v_counts_params.z + 0.5), 8, 16);
    int debug_mode = int(v_limits_debug.w + 0.5);
    bool ignore_shadows = (debug_mode == 2);
    bool fog_replace = (v_map_fog_params.x > 0.5) && (debug_mode == 0);
    if (is_sky && fog_replace) {
        o_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float ign = (debug_mode > 0)
        ? 0.5
        : fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(v_grid_dims.w * 5.588238), vec2(0.06711056, 0.00583715))));
    float g = v_media_underwater2.w;
    float intensity = v_media_underwater2.z;
    int num_l = int(shadow_dlight_count.x + 0.5);
    int max_l = min(int(v_counts_params.x + 0.5), min(num_l, VK_SHADOW_MAX_DLIGHTS));

    vec3 accum_scatter = vec3(0.0);
    float accum_tau = 0.0;
    float dt = (t_end - t_start) / float(steps);
    float ds = dt * ray_len;

    for (int s = 0; s < 16; ++s) {
        if (s >= steps) break;
        float tz = t_start + (float(s) + ign) * dt;
        vec3 wpos = v_view_origin.xyz + ray_vec * tz;
        float dist = tz * ray_len;
        float ramp = vol_near_ramp(dist);
        vec4 media = vol_eval_media(wpos);
        vec3 sigma_s = fog_replace ? media.rgb : (media.rgb * ramp);
        float sigma_t = fog_replace ? media.a : (media.a * ramp);
        vec3 hero_sum = vec3(0.0);
        vec3 fill_sum = vec3(0.0);
        if (dot(sigma_s, sigma_s) > 1e-12) {
            if (v_sun_color_active.w > 0.5 && v_sun_dir_int.w > 0.001) {
                float sun_vis = ignore_shadows ? 1.0 : vol_sun_shadow(wpos);
                float phase = vol_hg_phase(dot(vdir, -v_sun_dir_int.xyz), g) * 4.0;
                hero_sum += v_sun_color_active.rgb * (v_sun_dir_int.w * phase * sun_vis);
            }
            fill_sum += v_sky_ambient_pad.rgb * v_sky_ambient_pad.w;
            bool use_ssbo = (cluster_view_origin.w > 0.5);
            for (int i = 0; i < VK_SHADOW_MAX_DLIGHTS; ++i) {
                if (i >= max_l) break;
                shadow_dlight_t lt = use_ssbo ? light_table.lights[i] : shadow_dlights[i];
                vec3 to_l = lt.position_radius.xyz - wpos;
                float d2 = dot(to_l, to_l);
                float rad = max(lt.position_radius.w, 1.0);
                if (d2 >= rad * rad) continue;
                float dl = sqrt(d2);
                float nd = dl / rad;
                float win = max(1.0 - nd * nd, 0.0);
                float soft = max(rad * 0.28, 32.0);
                float atten = (win * win) * (soft * soft) / (d2 + soft * soft) * 1.4;
                vec3 ldir = to_l / max(dl, 1e-4);
                if (lt.cone.w != 0.0) {
                    float mag = -dot(ldir, lt.cone.xyz);
                    float spot = clamp((mag - clamp(lt.cone.w, -1.0, 0.9999)) / max(1.0 - lt.cone.w, 0.0001), 0.0, 1.0);
                    if (spot <= 0.0) continue;
                    atten *= spot;
                }
                float phase = vol_hg_phase(dot(vdir, ldir), g) * 4.0;
                bool is_shadowed = (lt.shadow_pages1.z > 0.5);
                float vis = (is_shadowed && !ignore_shadows) ? vol_light_shadow(lt, wpos) : 1.0;
                vec3 cookie_c = vol_eval_cookie(lt, wpos - lt.position_radius.xyz);
                vec3 contrib = max(lt.color_intensity.rgb, vec3(0.0)) * cookie_c * (max(lt.color_intensity.a, 0.0) * atten * phase * vis);
                if (is_shadowed) hero_sum += contrib;
                else             fill_sum += contrib * 0.45;
            }
        }
        vec3 lit = vol_soft_ceiling(hero_sum * intensity, v_limits_debug.x)
                 + vol_soft_ceiling(fill_sum * intensity, v_limits_debug.y);
        float seg_tau = sigma_t * ds;
        float seg_trans = exp(-seg_tau);
        float integ_w = (sigma_t > 1e-5) ? ((1.0 - seg_trans) / sigma_t) : ds;
        float trans_before = fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau);
        vec3 seg_src = fog_replace ? (sigma_s * (vec3(1.0) + lit * ramp)) : (sigma_s * lit);
        accum_scatter += trans_before * seg_src * integ_w;
        accum_tau += seg_tau;
    }

    float total_lim = fog_replace ? max(v_limits_debug.z, 3.0) : v_limits_debug.z;
    vec3 capped = vol_soft_ceiling(accum_scatter, total_lim);
    float trans = clamp(fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau), 0.0, 1.0);
    if (fog_replace && !is_sky && v_map_fog_params.y > 1e-6 && scene_z_raw > v_depth_params.y) {
        float extra_d = (scene_z_raw - v_depth_params.y) * ray_len;
        float extra_t = exp(-v_map_fog_params.y * extra_d);
        capped += trans * (1.0 - extra_t) * v_media_global.rgb;
        trans *= extra_t;
    }
    if (is_sky && debug_mode == 0 && !fog_replace) {
        trans = mix(1.0, trans, 0.35);
        capped *= 0.65;
    }
    o_color = vec4(capped, trans);
}
