#version 450

layout(std140, set = 0, binding = 0) uniform Sky3DFrameUBO {
    mat4 view_proj;
    vec4 cam_org;
    vec4 sun_dir;
    vec4 sun_color;
    vec4 amb_sky;
    vec4 amb_ground;
    vec4 sky_fog;
    vec4 sky_fog2;
    vec4 light_pos[4];
    vec4 light_col[4];
} frame;

layout(std140, set = 1, binding = 0) uniform Sky3DDrawUBO {
    mat4 model;
    mat4 normal_mat;
    vec4 uv_xform;
    vec4 uv_rot;
    vec4 base_color;
    vec4 emissive_factor;
    vec4 mat_params;
    vec4 mat_flags;
} draw;

layout(set = 2, binding = 0) uniform sampler2D u_albedo;
layout(set = 2, binding = 1) uniform sampler2D u_normal;
layout(set = 2, binding = 2) uniform sampler2D u_mr;
layout(set = 2, binding = 3) uniform sampler2D u_occ;
layout(set = 2, binding = 4) uniform sampler2D u_emissive;

layout(location = 0) in vec3 in_world_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec4 in_tangent;
layout(location = 3) in vec2 in_uv;

layout(location = 0) out vec4 out_color;
#ifdef VK_SKY3D_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

vec3 s3d_srgb_to_lin(vec3 c) {
    vec3 lo = c / 12.92;
    vec3 hi = pow((max(c, vec3(0.0)) + 0.055) / 1.055, vec3(2.4));
    return mix(lo, hi, step(vec3(0.04045), c));
}

vec3 s3d_lin_to_srgb(vec3 c) {
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
    return mix(lo, hi, step(vec3(0.0031308), c));
}

vec3 s3d_eval_ggx(vec3 N, vec3 V, vec3 L, vec3 albedo, float rough, float metal, vec3 radiance) {
    float ndl = max(dot(N, L), 0.0);
    if (ndl <= 0.0) return vec3(0.0);
    float ndv = max(dot(N, V), 0.001);
    vec3 H = normalize(V + L);
    float ndh = max(dot(N, H), 0.0);
    float vdh = max(dot(V, H), 0.0);
    float a = max(rough * rough, 0.02);
    float a2 = a * a;
    float denom = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / max(3.14159265 * denom * denom, 1e-5);
    float k = (rough + 1.0);
    k = (k * k) * 0.125;
    float G = (ndv / (ndv * (1.0 - k) + k)) * (ndl / (ndl * (1.0 - k) + k));
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 F = f0 + (vec3(1.0) - f0) * pow(1.0 - vdh, 5.0);
    vec3 spec = (D * G * F) / max(4.0 * ndv * ndl, 1e-4);
    vec3 kd = (vec3(1.0) - F) * (1.0 - metal);
    return (kd * albedo * 0.31830989 + spec) * radiance * ndl;
}

void main() {
    vec4 tex = texture(u_albedo, in_uv);
    vec4 bc = vec4(s3d_srgb_to_lin(tex.rgb), tex.a) * draw.base_color;
    if (draw.mat_flags.y > 0.5 && bc.a < draw.mat_params.w) discard;
    vec3 em = draw.emissive_factor.rgb * draw.emissive_factor.w;
    if (draw.uv_rot.w > 0.5) {
        em *= s3d_srgb_to_lin(texture(u_emissive, in_uv).rgb);
    }
    vec3 col = vec3(0.0);
    if (draw.mat_flags.x > 0.5) {
        col = bc.rgb + em;
    } else {
        vec3 N = normalize(in_normal);
        if (!gl_FrontFacing) N = -N;
        if (draw.mat_flags.z > 0.5) {
            vec3 T = normalize(in_tangent.xyz - N * dot(N, in_tangent.xyz));
            vec3 B = cross(N, T) * in_tangent.w;
            vec3 tn = texture(u_normal, in_uv).xyz * 2.0 - 1.0;
            tn.xy *= draw.mat_params.z;
            N = normalize(T * tn.x + B * tn.y + N * tn.z);
        }
        float rough = draw.mat_params.x;
        float metal = draw.mat_params.y;
        if (draw.uv_rot.y > 0.5) {
            vec4 mr = texture(u_mr, in_uv);
            rough *= mr.g;
            metal *= mr.b;
        }
        rough = clamp(rough, 0.04, 1.0);
        metal = clamp(metal, 0.0, 1.0);
        float ao = (draw.uv_rot.z > 0.5) ? texture(u_occ, in_uv).r : 1.0;
        vec3 V = normalize(frame.cam_org.xyz - in_world_pos);
        vec3 sun_rad = frame.sun_color.rgb * frame.sun_dir.w;
        col += s3d_eval_ggx(N, V, normalize(frame.sun_dir.xyz), bc.rgb, rough, metal, sun_rad);
        int nlights = int(frame.sun_color.w + 0.5);
        for (int i = 0; i < 4; ++i) {
            if (i >= nlights) break;
            vec3 to_l = frame.light_pos[i].xyz - in_world_pos;
            float d2 = max(dot(to_l, to_l), 1.0);
            float d = sqrt(d2);
            float atten = 1.0 / d2;
            if (frame.light_pos[i].w > 0.001) {
                float r = clamp(1.0 - pow(d / frame.light_pos[i].w, 4.0), 0.0, 1.0);
                atten *= r * r;
            }
            col += s3d_eval_ggx(N, V, to_l / d, bc.rgb, rough, metal, frame.light_col[i].rgb * (frame.light_col[i].w * atten));
        }
        vec3 hemi = mix(frame.amb_ground.rgb, frame.amb_sky.rgb, N.z * 0.5 + 0.5);
        vec3 f0 = mix(vec3(0.04), bc.rgb, metal);
        vec3 Fv = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - max(dot(N, V), 0.0), 5.0);
        vec3 R = reflect(-V, N);
        vec3 env_r = mix(frame.amb_ground.rgb, frame.amb_sky.rgb * 1.45, clamp(R.z * 0.5 + 0.5, 0.0, 1.0));
        col += (bc.rgb * (1.0 - metal) * hemi + Fv * env_r) * ao;
        col += em;
    }
    if (frame.sky_fog.w > 0.0) {
        float dist = max(length(in_world_pos - frame.cam_org.xyz) - frame.sky_fog2.x, 0.0);
        float ff = 1.0 - exp(-dist * frame.sky_fog.w);
        col = mix(col, frame.sky_fog.rgb, clamp(ff, 0.0, 1.0));
    }
    if (frame.amb_ground.w > 0.001) {
        col = mix(col, frame.sky_fog2.yzw, clamp(frame.amb_ground.w, 0.0, 1.0));
    }
    if (frame.cam_org.w > 0.5 && frame.cam_org.w < 1.5) {
        col = mix(col, vec3(0.0, 1.0, 0.65), 0.22);
    }
    vec3 out_rgb = col;
    if (frame.amb_sky.w < 0.5) {
        out_rgb = s3d_lin_to_srgb(col / (vec3(1.0) + max(col, vec3(0.0))));
    }
    out_color = vec4(out_rgb, bc.a);
#ifdef VK_SKY3D_BLOOM_MRT
    float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    vec3 bloom = (em * 0.65) + col * smoothstep(1.1, 2.5, luma) * 0.45;
    out_bloom = vec4(bloom, bc.a);
#endif
}
