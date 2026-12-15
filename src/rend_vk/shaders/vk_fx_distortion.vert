#version 450

/*
 * REND-22: Vulkan Depth-Validated Refractive FX Distortion vertex shader (1:1 parity with OpenGL).
 */

#define FX_DISTORT_MODE_RIBBON         0u
#define FX_DISTORT_MODE_RING_BILLBOARD 1u
#define FX_DISTORT_MODE_SURFACE_RING   2u
#define FX_DISTORT_FLAG_NO_NEAR_FADE   (1u << 2u)

struct EfxDistInst {
    vec4 p0_s0;
    vec4 p1_s1;
    vec4 params;
    vec4 tint_meta;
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

layout(std430, set = 0, binding = 10) readonly buffer EfxDistBatch {
    EfxDistInst b_dist[];
};

layout(location = 0) out vec3 v_world_pos;
layout(location = 1) out float v_eye_depth;
layout(location = 2) out vec4 v_uv_params;
layout(location = 3) out vec4 v_distort_arg;
layout(location = 4) out vec4 v_axis_basis;
layout(location = 5) out vec3 v_sheen_tint;
layout(location = 6) flat out uint v_packed_meta;

const vec2 k_fx_corners[6] = vec2[6](
    vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),
    vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)
);

void main() {
    EfxDistInst inst = b_dist[gl_InstanceIndex];
    vec4 p0_s0 = inst.p0_s0; vec4 p1_s1 = inst.p1_s1;
    vec4 params = inst.params; vec4 tint_meta = inst.tint_meta;

    vec2 corner = k_fx_corners[gl_VertexIndex % 6];
    vec2 local_uv = corner * 0.5 + 0.5;
    uint pkd = floatBitsToUint(tint_meta.w);
    uint mode = pkd & 0xFu;
    float a0 = float((pkd >> 4u) & 0xFFu) * (1.0 / 255.0);
    float a1 = float((pkd >> 12u) & 0xFFu) * (1.0 / 255.0);
    uint flags = (pkd >> 20u) & 0xFFFu;
    vec3 cam_org = u_efx.cam_org.xyz;
    vec3 cam_right = normalize(u_efx.cam_right.xyz);
    vec3 cam_up = normalize(u_efx.cam_up.xyz);
    vec3 cam_fwd = normalize(u_efx.cam_fwd.xyz);
    float z_near = max(u_efx.efx_screen.z, 0.5);

    vec3 world_pos = p0_s0.xyz;
    float strength = params.x;
    float age = clamp(params.y, 0.0, 1.0);
    float fade_a = a0;
    float inv_soft = params.w;
    float rib_roll = params.z;
    vec4 basis = vec4(1.0, 0.0, 0.0, 1.0);
    bool valid = true;

    if (mode == FX_DISTORT_MODE_RIBBON) {
        vec3 p0 = p0_s0.xyz; vec3 p1 = p1_s1.xyz;
        vec3 sv = p1 - p0;
        float sl = length(sv);
        if (sl < 1e-4) { valid = false; } else {
            float t = local_uv.x;
            vec3 anc = mix(p0, p1, t);
            vec3 mid = (p0 + p1) * 0.5;
            vec3 tang = sv / sl;
            vec3 mtc = cam_org - mid;
            float md = length(mtc);
            vec3 vdir = md > 1e-4 ? (mtc / md) : vec3(0.0, 0.0, 1.0);
            float ad = max(length(cam_org - anc), z_near);
            float hw = clamp(mix(p0_s0.w, p1_s1.w, t), 0.35, max(ad * 0.24, 1.0));
            vec3 side = cross(tang, vdir);
            float sidelen = length(side);
            side = sidelen > 1e-4 ? (side / sidelen) : cam_right;
            world_pos = anc + side * (corner.y * hw);
            rib_roll = mix(params.z, params.w, t);
            fade_a = mix(a0, a1, t);
            if ((flags & FX_DISTORT_FLAG_NO_NEAR_FADE) == 0u)
                fade_a *= clamp((ad - 12.0) / 24.0, 0.0, 1.0);
            vec2 vs = vec2(dot(side, cam_right), dot(side, cam_up));
            float vsl = length(vs);
            vec2 sd = vsl > 1e-4 ? (vs / vsl) : vec2(0.0, 1.0);
            basis = vec4(sd, -sd.y, sd.x);
            inv_soft = 0.125;
        }
    } else if (mode == FX_DISTORT_MODE_RING_BILLBOARD) {
        float cr = cos(params.z), sr = sin(params.z);
        basis = vec4(cr, sr, -sr, cr);
        vec3 center = p0_s0.xyz;
        float cd = dot(center - cam_org, cam_fwd);
        if (cd <= z_near * 0.5) { valid = false; } else {
            float hs = min(max(p0_s0.w, 0.5), max(cd * 0.38, 2.0));
            vec3 ax = cam_right * cr + cam_up * sr;
            vec3 ay = -cam_right * sr + cam_up * cr;
            world_pos = center + ax * (corner.x * hs) + ay * (corner.y * hs);
            if ((flags & FX_DISTORT_FLAG_NO_NEAR_FADE) == 0u)
                fade_a *= clamp((cd - 10.0) / 22.0, 0.0, 1.0);
        }
    } else {
        vec3 center = p0_s0.xyz;
        float rad = max(p0_s0.w, 0.5);
        vec3 nrm = p1_s1.xyz;
        float nl = length(nrm);
        nrm = nl > 1e-4 ? (nrm / nl) : vec3(0.0, 0.0, 1.0);
        vec3 ra = abs(nrm.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 tang = normalize(cross(ra, nrm));
        vec3 bitang = cross(nrm, tang);
        float cr = cos(params.z), sr = sin(params.z);
        vec3 ax = tang * cr + bitang * sr;
        vec3 ay = -tang * sr + bitang * cr;
        basis = vec4(dot(ax, cam_right), dot(ax, cam_up), dot(ay, cam_right), dot(ay, cam_up));
        world_pos = center + nrm * 2.5 + ax * (corner.x * rad) + ay * (corner.y * rad);
        inv_soft = 0.65;
    }

    if (!valid) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        v_world_pos = vec3(0.0); v_eye_depth = 0.0; v_uv_params = vec4(0.0);
        v_distort_arg = vec4(0.0); v_axis_basis = vec4(1.0, 0.0, 0.0, 1.0);
        v_sheen_tint = vec3(0.0); v_packed_meta = 0u;
        return;
    }

    vec4 clip = u_efx.view_proj * vec4(world_pos, 1.0);
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;

    v_world_pos = world_pos;
    v_eye_depth = max(dot(world_pos - cam_org, cam_fwd), z_near);
    v_uv_params = vec4(local_uv, inv_soft, age);
    v_distort_arg = vec4(strength, fade_a, rib_roll, 0.0);
    v_axis_basis = basis;
    v_sheen_tint = tint_meta.rgb;
    v_packed_meta = pkd;
}
