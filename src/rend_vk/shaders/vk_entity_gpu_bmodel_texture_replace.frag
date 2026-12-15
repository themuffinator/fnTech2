#version 450

#define VK_ENTITY_VERTEX_INTENSITY 32u
#define VK_FOG_GLOBAL 1u
#define VK_FOG_HEIGHT 2u
// Q2RE fog model: distance fog uses the Euclidean eye distance.
#define VK_FOG_RADIAL 8u

layout(constant_id = 1) const int RETRO_3D_SPEC = 0;

layout(set = 0, binding = 0) uniform sampler2D tex_sampler;

// This deliberately mirrors the leading std140 fields of the generic entity
// shadow block. The no-fog variant stops after intensity, while the fog-aware
// variant retains the fields used by the exact generic fog equation.
layout(std140, set = 2, binding = 1) uniform ShadowPages {
    vec4 shadow_global;
    vec4 shadow_sun;
    vec4 shadow_moment_tuning;
    vec4 shadow_glowmap_tuning;
#ifndef VK_ENTITY_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG
    vec4 shadow_dlight_count;
    vec4 view_origin;
    vec4 shadow_fog_color_density;
    vec4 shadow_heightfog_start;
    vec4 shadow_heightfog_end;
    vec4 shadow_fog_params;
#endif
};

layout(location = 0) in vec2 in_uv;
layout(location = 3) flat in uint in_flags;
#ifndef VK_ENTITY_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG
layout(location = 4) in vec3 in_world_pos;
#endif
layout(location = 13) noperspective in vec2 in_uv_affine;

layout(location = 0) out vec4 out_color;
#ifdef VK_ENTITY_BLOOM_MRT
layout(location = 1) out vec4 out_bloom;
#endif

#ifndef VK_ENTITY_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG
void apply_fog(inout vec3 diffuse) {
    uint fog_flags = uint(shadow_fog_params.w + 0.5);
    float frag_depth = ((fog_flags & VK_FOG_RADIAL) != 0u)
        ? length(in_world_pos - view_origin.xyz)
        : gl_FragCoord.z / max(gl_FragCoord.w, 1e-6);
    if ((fog_flags & VK_FOG_GLOBAL) != 0u) {
        float d = shadow_fog_color_density.a * frag_depth;
        float fog = 1.0 - exp(-(d * d));
        diffuse = mix(diffuse, shadow_fog_color_density.rgb, fog);
    }
    if ((fog_flags & VK_FOG_HEIGHT) != 0u) {
        vec3 hf_delta = in_world_pos - view_origin.xyz;
        float hf_dist = length(hf_delta);
        float eye = view_origin.z - shadow_heightfog_start.w;
        float pos = in_world_pos.z - shadow_heightfog_start.w;
        float hf_k = shadow_fog_params.y;
        float hf_m = clamp(-hf_k * min(eye, pos), -80.0, 40.0);
        float hf_u = hf_k * abs(hf_delta.z);
        float hf_ratio = (hf_u > 1e-3)
            ? ((1.0 - exp(-hf_u)) / hf_u)
            : (1.0 - hf_u * (0.5 - hf_u * (1.0 / 6.0)));
        float density = hf_dist * exp(hf_m) * hf_ratio;
        float extinction = 1.0 - exp(-max(density, 0.0));
        float hf_span = shadow_heightfog_end.w - shadow_heightfog_start.w;
        float fraction = (abs(hf_span) > 1e-4)
            ? clamp(pos / hf_span, 0.0, 1.0)
            : 0.0;
        vec3 fog_color = mix(shadow_heightfog_start.rgb,
                             shadow_heightfog_end.rgb, fraction) * extinction;
        if ((fog_flags & 32u) != 0u) {
            vec3 hf_c = max(fog_color, vec3(0.0));
            fog_color = mix(hf_c * (1.0 / 12.92),
                            pow((hf_c + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)),
                            step(vec3(0.04045), hf_c));
        }
        float fog = (1.0 - exp(-(shadow_fog_params.x * frag_depth))) * extinction;
        diffuse = mix(diffuse, fog_color, fog);
    }
}
#endif

vec2 retro_resolve_uv(vec2 persp_uv, vec2 aff_uv, float packed_mode) {
    if (RETRO_3D_SPEC == 0) {
        return persp_uv;
    }
    float affine_amt = (packed_mode >= 1.5) ? (packed_mode - 2.0) : packed_mode;
    if (affine_amt > 0.001) {
        return persp_uv + clamp(aff_uv - persp_uv, vec2(-0.5), vec2(0.5)) * affine_amt;
    }
    return persp_uv;
}

vec4 sample_n64_3point(sampler2D tex, vec2 uv) {
    vec2 tex_size = vec2(textureSize(tex, 0));
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    vec2 texel = uv * tex_size - vec2(0.5);
    vec2 base = floor(texel);
    vec2 f = texel - base;
    vec2 inv_size = vec2(1.0) / max(tex_size, vec2(1.0));
    vec2 uv00 = (base + vec2(0.5)) * inv_size;
    vec2 uv10 = (base + vec2(1.5, 0.5)) * inv_size;
    vec2 uv01 = (base + vec2(0.5, 1.5)) * inv_size;
    vec2 uv11 = (base + vec2(1.5, 1.5)) * inv_size;
    if (f.x + f.y > 1.0) {
        vec4 c11 = textureGrad(tex, uv11, dx, dy);
        vec4 c10 = textureGrad(tex, uv10, dx, dy);
        vec4 c01 = textureGrad(tex, uv01, dx, dy);
        return c11 + (1.0 - f.x) * (c01 - c11) + (1.0 - f.y) * (c10 - c11);
    }
    vec4 c00 = textureGrad(tex, uv00, dx, dy);
    vec4 c10 = textureGrad(tex, uv10, dx, dy);
    vec4 c01 = textureGrad(tex, uv01, dx, dy);
    return c00 + f.x * (c10 - c00) + f.y * (c01 - c00);
}

vec4 sample_retro_base(sampler2D tex, vec2 uv) {
    if (RETRO_3D_SPEC == 0) {
        return texture(tex, uv);
    }
    return (shadow_glowmap_tuning.w >= 1.5) ? sample_n64_3point(tex, uv)
                                            : texture(tex, uv);
}

void main() {
    vec2 uv = retro_resolve_uv(in_uv, in_uv_affine, shadow_glowmap_tuning.w);
    out_color = sample_retro_base(tex_sampler, uv);
    if ((in_flags & VK_ENTITY_VERTEX_INTENSITY) != 0u) {
        out_color.rgb *= max(shadow_moment_tuning.z, 1.0);
    }
#ifndef VK_ENTITY_GPU_BMODEL_TEXTURE_REPLACE_NO_FOG
    apply_fog(out_color.rgb);
#endif
#ifdef VK_ENTITY_BLOOM_MRT
    out_bloom = vec4(0.0, 0.0, 0.0, 1.0);
#endif
}
