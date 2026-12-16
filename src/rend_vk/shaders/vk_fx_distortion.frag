#version 450

/*
 * REND-22: Vulkan Depth-Validated Refractive FX Distortion fragment shader (1:1 parity with OpenGL).
 */

#define FX_DISTORT_MODE_RIBBON         0u
#define FX_DISTORT_FLAG_SOFT_DEPTH     (1u << 0u)
#define FX_DISTORT_FLAG_CHROMATIC      (1u << 1u)
#define FX_DISTORT_FLAG_DOUBLE_RING    (1u << 3u)

layout(set = 0, binding = 6) uniform sampler2D u_refract;
layout(set = 0, binding = 7) uniform sampler2D u_liquid_depth;

layout(std140, set = 0, binding = 8) uniform EfxUniforms {
    mat4 view_proj;
    vec4 cam_org;
    vec4 cam_fwd;
    vec4 cam_right;
    vec4 cam_up;
    vec4 efx_params;
    vec4 efx_viewmodel;
    vec4 efx_screen;
    vec4 liquid_bounds;
    vec4 liquid_surface;
    vec4 view_flags;
} u_efx;

layout(std140, set = 1, binding = 1) uniform ShadowPages {
    layout(offset = 96)    vec4 shadow_fog_color_density;
    layout(offset = 144)   vec4 shadow_fog_params;
    layout(offset = 11600) vec4 present_world;
};

layout(location = 0) in vec3 v_world_pos;
layout(location = 1) in float v_eye_depth;
layout(location = 2) in vec4 v_uv_params;
layout(location = 3) in vec4 v_distort_arg;
layout(location = 4) in vec4 v_axis_basis;
layout(location = 5) in vec3 v_sheen_tint;
layout(location = 6) flat in uint v_packed_meta;

layout(location = 0) out vec4 o_color;
#ifdef VK_FX_BLOOM_MRT
layout(location = 1) out vec4 o_bloom;
#endif

vec3 efx_srgb_to_lin(vec3 c) {
    vec3 a = max(c, vec3(0.0));
    return mix(a * (1.0 / 12.92), pow((a + 0.055) * (1.0 / 1.055), vec3(2.4)),
               step(vec3(0.04045), a));
}

float efx_lin_depth(float zn, float zf, float d) {
    return (2.0 * zn * zf) / max(zf + zn - (d * 2.0 - 1.0) * (zf - zn), 1e-4);
}

vec3 dist_sample_safe(vec2 base_uv, vec2 ofs, float min_raw_d) {
    vec2 cuv = clamp(base_uv + ofs, u_efx.liquid_bounds.xy, u_efx.liquid_bounds.zw);
    float rd = texture(u_liquid_depth, cuv).r;
    if (rd <= 0.2505 || rd < min_raw_d) {
        vec2 huv = clamp(base_uv + ofs * 0.4, u_efx.liquid_bounds.xy, u_efx.liquid_bounds.zw);
        float hrd = texture(u_liquid_depth, huv).r;
        cuv = (hrd <= 0.2505 || hrd < min_raw_d) ? base_uv : huv;
    }
    return textureLod(u_refract, cuv, 0.0).rgb;
}

void main() {
    uint pkd = v_packed_meta;
    uint mode = pkd & 0xFu;
    uint flags = (pkd >> 20u) & 0xFFFu;
    vec2 luv = v_uv_params.xy;
    float age = clamp(v_uv_params.w, 0.0, 1.0);
    float fade_a = clamp(v_distort_arg.y, 0.0, 1.0);
    if (fade_a <= 0.003) discard;
    if (mode == FX_DISTORT_MODE_RIBBON) {
        float qy = luv.y * 2.0 - 1.0;
        if (qy * qy >= 1.0) discard;
    } else {
        vec2 qp = luv * 2.0 - 1.0;
        float r2 = dot(qp, qp);
        if (r2 >= 1.0 || r2 < 1e-6) discard;
    }

    float u_time = u_efx.cam_org.w;
    float zn = max(u_efx.efx_screen.z, 0.5);
    float zf = max(u_efx.efx_screen.w, zn + 16.0);
    vec2 base_uv = clamp(gl_FragCoord.xy * u_efx.efx_screen.xy,
                         u_efx.liquid_bounds.xy, u_efx.liquid_bounds.zw);
    float raw_base_d = texture(u_liquid_depth, base_uv).r;
    if (raw_base_d <= 0.2505) discard;
    float scene_d = efx_lin_depth(zn, zf, raw_base_d);
    float ddiff = scene_d - v_eye_depth;
    if (ddiff <= 0.0) discard;

    float soft_fade = 1.0;
    if ((flags & FX_DISTORT_FLAG_SOFT_DEPTH) != 0u && v_uv_params.z > 0.0 && u_efx.efx_params.x > 1e-4) {
        soft_fade = clamp((ddiff * v_uv_params.z) / u_efx.efx_params.x, 0.0, 1.0);
        soft_fade = soft_fade * soft_fade * (3.0 - 2.0 * soft_fade);
    }

    vec2 dn = vec2(0.0); float mask = 0.0; float sheen = 0.0;
    if (mode == FX_DISTORT_MODE_RIBBON) {
        float y = luv.y * 2.0 - 1.0; float y2 = y * y;
        float u = v_distort_arg.z;
        vec2 sdir = v_axis_basis.xy;
        vec2 adir = vec2(-sdir.y, sdir.x);
        float cyl = sin(y * 3.14159265) * (1.0 - y2);
        float w1 = sin(u * 8.5 - u_time * 14.0 + y * 3.2);
        float w2 = sin(u * 16.5 + u_time * 18.5 - y * 5.2) * 0.55;
        float w3 = cos(u * 6.0 - u_time * 10.5 + y * 4.0);
        float sw = clamp(1.0 - age * 1.35, 0.0, 1.0);
        float hw = 0.45 + 0.55 * smoothstep(0.06, 0.55, age);
        dn = sdir * (cyl * (1.05 * sw + 0.36) + (w1 + w2) * 0.44 * hw) +
             adir * ((w3 - w2 * 0.65) * 0.28 * hw);
        float renv = pow(clamp(1.0 - y2, 0.0, 1.0), 1.25);
        mask = clamp(renv * fade_a * soft_fade, 0.0, 1.0);
        sheen = abs(cyl) * sw * renv * 0.14;
    } else {
        vec2 p = luv * 2.0 - 1.0; float r = length(p);
        vec2 sr = p.x * v_axis_basis.xy + p.y * v_axis_basis.zw;
        float srl = length(sr);
        vec2 rdir = srl > 1e-4 ? (sr / srl) : (p / r);
        float rc = mix(0.22, 0.76, sqrt(age));
        float rw = mix(0.22, 0.11, age);
        float d1 = (r - rc) / max(rw, 0.03);
        float e1 = exp(-d1 * d1 * 2.2);
        float slope = -d1 * e1;
        float renv = exp(-d1 * d1 * 1.35);
        if ((flags & FX_DISTORT_FLAG_DOUBLE_RING) != 0u) {
            float d2 = (r - rc * 0.62) / max(rw * 0.85, 0.03);
            float e2 = exp(-d2 * d2 * 2.8) * (1.0 - age);
            slope += -0.45 * d2 * e2; renv += 0.38 * e2;
        }
        float ang = atan(p.y, p.x);
        float rm = 0.86 + 0.14 * sin(ang * 5.0 + v_distort_arg.z * 2.0 + u_time * 8.0);
        float ef = smoothstep(1.0, 0.70, r) * smoothstep(0.0, 0.08, r);
        dn = rdir * (slope * rm * ef);
        mask = clamp(renv * ef * fade_a * soft_fade, 0.0, 1.0);
        sheen = exp(-d1 * d1 * 4.5) * ef * (1.0 - age) * 0.16;
    }
    if (mask < 0.004) discard;

    vec2 edge_d = min(base_uv - u_efx.liquid_bounds.xy, u_efx.liquid_bounds.zw - base_uv);
    float efade = smoothstep(0.0, 0.025, min(edge_d.x, edge_d.y));
    vec2 focal = u_efx.liquid_surface.zw;
    float edist = max(v_eye_depth, 36.0);
    float max_uv = max(u_efx.efx_viewmodel.w, 0.025);
    /* Vulkan negative-Y viewport: +world_up corresponds to -screen_v */
    vec2 ofs = clamp(vec2(dn.x, -dn.y) * (v_distort_arg.x * mask * efade) * focal / edist,
                     vec2(-max_uv), vec2(max_uv));
    float min_d = max(v_eye_depth - 1.5, zn);
    float min_raw_d = ((zn + zf) - (2.0 * zn * zf) / min_d) / max(zf - zn, 1e-4) * 0.5 + 0.5;
    vec3 refr;
    if ((flags & FX_DISTORT_FLAG_CHROMATIC) != 0u && u_efx.efx_viewmodel.z > 0.001 && dot(ofs, ofs) > 1e-7) {
        float chr = u_efx.efx_viewmodel.z * clamp(1.0 - age * 0.65, 0.0, 1.0);
        vec2 uv_r = clamp(base_uv + ofs * (1.0 + chr), u_efx.liquid_bounds.xy, u_efx.liquid_bounds.zw);
        float rd_r = texture(u_liquid_depth, uv_r).r;
        if (rd_r <= 0.2505 || rd_r < min_raw_d) {
            refr = dist_sample_safe(base_uv, ofs, min_raw_d);
        } else {
            refr.r = textureLod(u_refract, uv_r, 0.0).r;
            refr.g = dist_sample_safe(base_uv, ofs, min_raw_d).g;
            refr.b = dist_sample_safe(base_uv, ofs * (1.0 - chr), min_raw_d).b;
        }
    } else {
        refr = dist_sample_safe(base_uv, ofs, min_raw_d);
    }

    float ba = smoothstep(0.0, 0.12, mask);
    vec3 st = (present_world.x > 0.5) ? efx_srgb_to_lin(v_sheen_tint) : v_sheen_tint;
    vec3 srgb = st * (sheen * soft_fade * fade_a);
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    if ((fog_flags & 1u) != 0u && shadow_fog_color_density.a > 1e-6) {
        float sfd = shadow_fog_color_density.a * length(v_world_pos - u_efx.cam_org.xyz);
        srgb *= exp(-(sfd * sfd));
    }
    o_color = vec4(refr * ba + srgb, ba);
#ifdef VK_FX_BLOOM_MRT
    o_bloom = vec4(srgb * (0.45 * u_efx.view_flags.z), 0.0);
#endif
}
