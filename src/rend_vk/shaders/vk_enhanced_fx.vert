#version 450

/*
 * REND-22: Vulkan Enhanced FX & Gore FX vertex shader (exact 1:1 parity with OpenGL).
 */

#define FX_MODE_BILLBOARD        0u
#define FX_MODE_VELOCITY_STRETCH 1u
#define FX_MODE_SURFACE_RING     2u
#define FX_MODE_RIBBON_SEGMENT   3u
#define FX_MODE_AXIS_CARD        4u
#define FX_FLAG_PROCEDURAL_RING  (1u << 5u)
#define FX_FLAG_NO_NEAR_FADE     (1u << 7u)
#define FX_FLAG_VIEW_MODEL       (1u << 12u)
#define FX_FLAG_WET_BLOOD        (1u << 13u)

struct EfxInst {
    vec4 p0_s0;
    vec4 p1_s1;
    vec4 color0;
    vec4 emissive_fade;
    vec3 meta_xyz;
    uint meta_bits;
};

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

layout(std430, set = 0, binding = 9) readonly buffer EfxBatch {
    EfxInst b_efx[];
};

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out float v_eye_depth;
layout(location = 2) out vec4 v_uv_params;
layout(location = 3) out vec4 v_base_color;
layout(location = 4) out vec4 v_emissive;
layout(location = 5) out vec4 v_roll_ribbon;
layout(location = 6) flat out uint v_packed_meta;

const vec2 k_fx_corners[6] = vec2[6](
    vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),
    vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)
);

vec3 efx_vs_srgb_to_lin(vec3 c) {
    vec3 a = max(c, vec3(0.0));
    return mix(a * (1.0 / 12.92), pow((a + 0.055) * (1.0 / 1.055), vec3(2.4)),
               step(vec3(0.04045), a));
}

void main() {
    EfxInst inst = b_efx[gl_InstanceIndex];
    vec4 p0_s0 = inst.p0_s0;
    vec4 p1_s1 = inst.p1_s1;
    vec4 color0 = inst.color0;
    vec4 emissive_fade = inst.emissive_fade;
    vec3 meta = inst.meta_xyz;
    vec2 corner = k_fx_corners[gl_VertexIndex % 6];

    uint pkd = inst.meta_bits;
    uint mode = pkd & 0xFu;
    uint flags = ((pkd >> 20u) & 0xFFFu) | (((pkd >> 18u) & 0x3u) << 12u);
    bool is_vm = (flags & FX_FLAG_VIEW_MODEL) != 0u;
    vec2 local_uv = corner * 0.5 + 0.5;
    vec3 cam_org = u_efx.cam_org.xyz;
    vec3 cam_right = normalize(u_efx.cam_right.xyz);
    vec3 cam_up = normalize(u_efx.cam_up.xyz);
    vec3 cam_fwd = normalize(u_efx.cam_fwd.xyz);
    float z_near = max(u_efx.efx_screen.z, 0.5);

    vec3 world_pos = p0_s0.xyz;
    bool is_lin = (u_efx.liquid_surface.x > 0.5);
    vec3 base_rgb = is_lin ? efx_vs_srgb_to_lin(color0.rgb) : color0.rgb;
    float opacity = color0.a;
    vec3 emissive_rgb = max(emissive_fade.rgb, vec3(0.0));
    if (is_lin) {
        float eg = max(max(emissive_rgb.r, emissive_rgb.g), max(emissive_rgb.b, 1.0));
        emissive_rgb = efx_vs_srgb_to_lin(emissive_rgb / eg) * (eg * 1.25);
    }
    float flip_blend = emissive_fade.a;
    float inv_soft = meta.y;
    float cos_r = 1.0, sin_r = 0.0;
    float ribbon_u = local_uv.x;
    float sphere_r = 0.0;
    bool valid = true;

    if (mode == FX_MODE_BILLBOARD) {
        float roll = meta.x;
        cos_r = cos(roll); sin_r = sin(roll);
        vec3 center = p0_s0.xyz;
        float cdepth = dot(center - cam_org, cam_fwd);
        if (cdepth <= z_near * 0.5) {
            valid = false;
        } else {
            float max_r = max(cdepth * (is_vm ? 0.65 : 0.40), 2.0);
            float hs = min(p0_s0.w, max_r);
            sphere_r = hs;
            vec3 ax = cam_right * cos_r + cam_up * sin_r;
            vec3 ay = -cam_right * sin_r + cam_up * cos_r;
            world_pos = center + ax * (corner.x * hs) + ay * (corner.y * hs);
            if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {
                float nf = clamp((cdepth - 8.0) / 20.0, 0.0, 1.0);
                opacity *= nf; emissive_rgb *= nf;
            }
        }
    } else if (mode == FX_MODE_VELOCITY_STRETCH) {
        vec3 center = p0_s0.xyz;
        vec3 to_cam = cam_org - center;
        float tc_len = length(to_cam);
        float want_hw = max(p0_s0.w, 0.25);
        float hw = max(want_hw, tc_len * 0.0035);
        float cov = clamp(want_hw / hw, 0.0, 1.0);
        opacity *= cov; emissive_rgb *= cov;
        vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);
        vec3 vvec = p1_s1.xyz;
        vec3 vproj = vvec - vdir * dot(vvec, vdir);
        float vplen = length(vproj);
        vec3 ax = vplen > 1e-4 ? (vproj / vplen) : cam_right;
        float hlen = max(hw * max(p1_s1.w, 1.0), vplen);
        if ((flags & FX_FLAG_WET_BLOOD) != 0u) hlen = min(hlen, hw * 4.2);
        vec3 ay = cross(vdir, ax);
        float aylen = length(ay);
        ay = aylen > 1e-4 ? (ay / aylen) : cam_up;
        vec2 ax2 = vec2(dot(ax, cam_right), dot(ax, cam_up));
        float ax2l = length(ax2);
        if (ax2l > 1e-4) { cos_r = ax2.x / ax2l; sin_r = ax2.y / ax2l; }
        world_pos = center + ax * (corner.x * hlen) + ay * (corner.y * hw);
        if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {
            float cd = dot(center - cam_org, cam_fwd);
            float nf = clamp((cd - 6.0) / 16.0, 0.0, 1.0);
            opacity *= nf; emissive_rgb *= nf;
        }
    } else if (mode == FX_MODE_SURFACE_RING) {
        vec3 center = p0_s0.xyz;
        float rad = max(p0_s0.w, 0.5);
        vec3 nrm = p1_s1.xyz;
        float nlen = length(nrm);
        nrm = nlen > 1e-4 ? (nrm / nlen) : vec3(0.0, 0.0, 1.0);
        vec3 ref_a = abs(nrm.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 tang = normalize(cross(ref_a, nrm));
        vec3 bitang = cross(nrm, tang);
        float roll = meta.x;
        cos_r = cos(roll); sin_r = sin(roll);
        vec3 ax = tang * cos_r + bitang * sin_r;
        vec3 ay = -tang * sin_r + bitang * cos_r;
        float lift = p1_s1.w * 2.2;
        world_pos = center + nrm * lift + ax * (corner.x * rad) + ay * (corner.y * rad);
        if (p1_s1.w > 0.5) {
            inv_soft = 0.65;
        } else {
            vec3 to_cam = cam_org - center;
            float tc_len = length(to_cam);
            vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);
            bool pring = (flags & FX_FLAG_PROCEDURAL_RING) != 0u;
            float df = smoothstep(pring ? 0.04 : 0.10, pring ? 0.22 : 0.42, abs(dot(nrm, vdir)));
            opacity *= df; emissive_rgb *= df; sphere_r = 2.2;
        }
    } else if (mode == FX_MODE_AXIS_CARD) {
        vec3 bpos = p0_s0.xyz;
        float clen = max(p0_s0.w, 0.25);
        vec3 adir = p1_s1.xyz;
        float alen = length(adir);
        adir = alen > 1e-4 ? (adir / alen) : vec3(1.0, 0.0, 0.0);
        float hw = max(p1_s1.w, 0.25);
        vec3 ref_a = abs(adir.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 ou = normalize(cross(ref_a, adir));
        vec3 ov = cross(adir, ou);
        float roll = meta.x;
        cos_r = cos(roll); sin_r = sin(roll);
        vec3 cside = ou * cos_r + ov * sin_r;
        vec3 cnorm = -ou * sin_r + ov * cos_r;
        vec3 mpos = bpos + adir * (clen * 0.5);
        vec3 to_cam = cam_org - mpos;
        float tc_len = length(to_cam);
        vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);
        float fac = is_vm ? smoothstep(0.01, 0.14, abs(dot(cnorm, vdir)))
                          : smoothstep(0.06, 0.36, abs(dot(cnorm, vdir)));
        opacity *= fac; emissive_rgb *= fac;
        world_pos = bpos + adir * (local_uv.x * clen) + cside * (corner.y * hw);
        if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {
            float cd = dot(mpos - cam_org, cam_fwd);
            float nf = clamp((cd - 6.0) / 16.0, 0.0, 1.0);
            opacity *= nf; emissive_rgb *= nf;
        }
    } else {
        vec3 p0 = p0_s0.xyz; vec3 p1 = p1_s1.xyz;
        vec3 svec = p1 - p0;
        float slen = length(svec);
        if (slen < 1e-4) {
            valid = false;
        } else {
            float t = local_uv.x;
            vec3 anchor = mix(p0, p1, t);
            vec3 mid = (p0 + p1) * 0.5;
            vec3 tang = svec / slen;
            vec3 mtc = cam_org - mid;
            float mdist = length(mtc);
            vec3 vdir = mdist > 1e-4 ? (mtc / mdist) : vec3(0.0, 0.0, 1.0);
            float adist = max(length(cam_org - anchor), z_near);
            float min_hw = max(0.20, adist * 0.0040);
            float max_hw = max(adist * (is_vm ? 0.55 : 0.14), 0.6);
            float want_hw = mix(p0_s0.w, p1_s1.w, t);
            float hw = clamp(want_hw, min_hw, max_hw);
            float cov = clamp(want_hw / max(hw, 1e-4), 0.0, 1.0);
            vec3 side = cross(tang, vdir);
            float sidelen = length(side);
            side = sidelen > 1e-4 ? (side / sidelen) : cam_right;
            float end_on = smoothstep(0.08, 0.30, sidelen);
            vec2 tg2 = vec2(dot(tang, cam_right), dot(tang, cam_up));
            float tg2l = length(tg2);
            if (tg2l > 1e-4) { cos_r = tg2.x / tg2l; sin_r = tg2.y / tg2l; }
            world_pos = anchor + side * (corner.y * hw);
            ribbon_u = mix(meta.x, meta.y, t);
            float a0 = color0.a; float a1 = emissive_fade.a;
            opacity = mix(a0, a1, t) * cov * end_on;
            float es = a0 > 1e-4 ? clamp(a1 / a0, 0.0, 1.0) : 0.0;
            emissive_rgb *= mix(1.0, es, t) * cov * end_on;
            if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {
                float nf = clamp((adist - 16.0) / 26.0, 0.0, 1.0);
                opacity *= nf; emissive_rgb *= nf;
            }
            flip_blend = 0.0; inv_soft = 0.25;
        }
    }

    if (!valid) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        v_world_pos = vec3(0.0); v_eye_depth = 0.0;
        v_uv_params = vec4(0.0); v_base_color = vec4(0.0);
        v_emissive = vec4(0.0); v_roll_ribbon = vec4(1.0, 0.0, 0.0, 0.0);
        v_packed_meta = 0u;
        return;
    }

    vec4 clip = u_efx.view_proj * vec4(world_pos, 1.0);
    if (is_vm && u_efx.efx_viewmodel.x > 0.001) {
        clip.x *= u_efx.efx_viewmodel.x;
        clip.y *= u_efx.efx_viewmodel.y;
    }
    if (is_vm && u_efx.view_flags.x < 0.5 && u_efx.view_flags.w < 0.5) {
        clip.z = (clip.z + clip.w) * 0.125;
    } else {
        clip.z = (clip.z + clip.w) * 0.5;
    }
    gl_Position = clip;

    v_world_pos = world_pos;
    v_eye_depth = max(dot(world_pos - cam_org, cam_fwd), z_near);
    v_uv_params = vec4(local_uv, inv_soft, meta.z);
    v_base_color = vec4(base_rgb, opacity);
    v_emissive = vec4(emissive_rgb, flip_blend);
    v_roll_ribbon = vec4(cos_r, sin_r, ribbon_u, sphere_r);
    v_packed_meta = pkd;
}
