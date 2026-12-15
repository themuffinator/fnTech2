#version 450

layout(std140, set = 2, binding = 1) uniform ShadowPages {
    layout(offset = 80)    vec4 view_origin;
    layout(offset = 11520) vec4 fx_params;
    layout(offset = 11776) vec4 r11_sun_dir;
    layout(offset = 11792) vec4 r11_sun_color;
    layout(offset = 12320) vec4 liquid_bounds;
    layout(offset = 12448) mat4 liquid_inv_view_proj;
    layout(offset = 12512) vec4 liquid_vol_min[8];
    layout(offset = 12640) vec4 liquid_vol_max[8];
    layout(offset = 12768) vec4 liquid_vol_info;
};
layout(set = 2, binding = 13) uniform sampler2DArray liquid_atlas_sampler;
layout(set = 3, binding = 2)  uniform sampler2D liquid_depth_sampler;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;
#ifdef VK_WORLD_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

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

void main() {
#ifdef VK_WORLD_BLOOM_MRT
    out_bloom = vec4(0.0);
#endif
    vec2 uv = clamp(in_uv, liquid_bounds.xy, liquid_bounds.zw);
    float raw_d = texture(liquid_depth_sampler, uv).r;
    if (raw_d >= 0.99995) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    // Negative-Y world viewport maps ndc.y = +1 to v = 0 and gl_Position.z = (clip.z + clip.w) * 0.5.
    vec4 clip = vec4(in_uv.x * 2.0 - 1.0, 1.0 - in_uv.y * 2.0, raw_d * 2.0 - 1.0, 1.0);
    vec4 w4 = liquid_inv_view_proj * clip;
    if (abs(w4.w) < 1e-6) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 wp = w4.xyz / w4.w;
    vec3 dpx = dFdx(wp);
    vec3 dpy = dFdy(wp);
    vec3 cr = cross(dpx, dpy);
    float cl2 = dot(cr, cr);
    vec3 N = (cl2 > 1e-10) ? (cr * inversesqrt(cl2)) : vec3(0.0, 0.0, 1.0);
    if (dot(N, view_origin.xyz - wp) < 0.0) {
        N = -N;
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
    if (best_depth < 0.0) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 L = (r11_sun_color.a > 0.001) ? normalize(-r11_sun_dir.xyz) : normalize(vec3(0.22, 0.18, 0.96));
    float ndl = pow(max(dot(N, L), 0.0), 0.85);
    float surf_fade = smoothstep(0.0, 6.0, best_depth);
    float deep_atten = exp(-best_depth * 0.0075);
    float cam_d = length(view_origin.xyz - wp);
    float dist_fade = 1.0 - smoothstep(420.0, 1180.0, cam_d);
    float w = ndl * surf_fade * deep_atten * dist_fade * liquid_vol_info.w;
    vec3 caus = (w > 0.002) ? sample_domain_caustics(wp, L, fx_params.y, best_kind) * (w * 0.82) : vec3(0.0);
    out_color = vec4(caus, 1.0);
}
