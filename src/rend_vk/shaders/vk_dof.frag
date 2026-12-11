#version 450

layout(set = 0, binding = 0) uniform sampler2D tex0;
layout(set = 0, binding = 1) uniform sampler2D tex1;
layout(set = 0, binding = 2) uniform sampler2D tex2;

layout(push_constant) uniform DofPush {
    // x = uBlurRange, y = uFocusDistance, z = uFocusRange, w = uLumaStrength
    vec4 params;
    // x = uScreenWidth (downsample width), y = uScreenHeight (downsample height),
    // z = zNear, w = zFar
    vec4 screen;
    // x = pass index (0 = CoC, 1 = Downsample, 2 = Bokeh, 3 = Tent, 4 = Combine)
    vec4 pass_info;
} push_data;

layout(location = 0) out vec4 out_color;

const vec2 k_dof_kernel[22] = vec2[22](
    vec2( 0.000000,  0.000000),
    vec2( 0.533333,  0.000000),
    vec2( 0.332528,  0.416977),
    vec2(-0.118678,  0.519962),
    vec2(-0.480517,  0.231405),
    vec2(-0.480517, -0.231405),
    vec2(-0.118678, -0.519962),
    vec2( 0.332528, -0.416977),
    vec2( 1.000000,  0.000000),
    vec2( 0.900969,  0.433884),
    vec2( 0.623490,  0.781831),
    vec2( 0.222521,  0.974928),
    vec2(-0.222521,  0.974928),
    vec2(-0.623490,  0.781831),
    vec2(-0.900969,  0.433884),
    vec2(-1.000000,  0.000000),
    vec2(-0.900969, -0.433884),
    vec2(-0.623490, -0.781831),
    vec2(-0.222521, -0.974928),
    vec2( 0.222521, -0.974928),
    vec2( 0.623490, -0.781831),
    vec2( 0.900969, -0.433884)
);

float linearize_depth(float z_near, float z_far, float raw_depth) {
    float z = raw_depth * 2.0 - 1.0;
    return (2.0 * z_near) / max(z_far + z_near - z * (z_far - z_near), 1e-5);
}

void main() {
    int pass_index = int(push_data.pass_info.x + 0.5);
    float uBlurRange = push_data.params.x;
    float uFocusDistance = push_data.params.y;
    float uFocusRange = push_data.params.z;
    float uLumaStrength = push_data.params.w;
    vec2 down_size = max(push_data.screen.xy, vec2(1.0));
    vec2 inv_down_size = vec2(1.0) / down_size;

    if (pass_index == 0) {
        // Pass 1: CoC Pass (full-res R16F, input: scene depth)
        ivec2 depth_size = max(textureSize(tex0, 0), ivec2(1));
        ivec2 pixel = clamp(ivec2(gl_FragCoord.xy), ivec2(0), depth_size - ivec2(1));
        float rawDepth = texelFetch(tex0, pixel, 0).r;
        float zNear = push_data.screen.z;
        float zFar = push_data.screen.w;
        float depth = linearize_depth(zNear, zFar, rawDepth) * zFar;
        float coc = clamp((depth - uFocusDistance) / uFocusRange, -1.0, 1.0);
        coc = smoothstep(0.1, 1.0, abs(coc)) * sign(coc);
        out_color = vec4(coc * uBlurRange, 0.0, 0.0, 1.0);
        return;
    }

    if (pass_index == 1) {
        // Pass 2: Downsample Pass (downsample_width x downsample_height RGBA16F)
        vec2 tc = gl_FragCoord.xy * inv_down_size;
        vec2 halfTexel = vec2(0.5) * inv_down_size;
        float c0 = texture(tex1, tc + vec2(-halfTexel.x, -halfTexel.y)).r;
        float c1 = texture(tex1, tc + vec2( halfTexel.x, -halfTexel.y)).r;
        float c2 = texture(tex1, tc + vec2(-halfTexel.x,  halfTexel.y)).r;
        float c3 = texture(tex1, tc + vec2( halfTexel.x,  halfTexel.y)).r;
        float cocMin = min(min(c0, c1), min(c2, c3));
        float cocMax = max(max(c0, c1), max(c2, c3));
        float cocAvg = (cocMax >= -cocMin) ? cocMax : cocMin;
        vec3 sceneColor = texture(tex0, tc).rgb;
        out_color = vec4(sceneColor, cocAvg);
        return;
    }

    if (pass_index == 2) {
        // Pass 3: 22-tap Bokeh Blur Pass (downsample_width x downsample_height RGBA16F)
        vec2 tc = gl_FragCoord.xy * inv_down_size;
        float centerCoC = texture(tex0, tc).a;
        vec3 bgColor = vec3(0.0);
        vec3 fgColor = vec3(0.0);
        float bgWeight = 0.0;
        float fgWeight = 0.0;

        for (int k = 0; k < 22; k++) {
            vec2 o = k_dof_kernel[k] * uBlurRange;
            float r = length(o);
            vec4 s = texture(tex0, tc + o * inv_down_size);
            vec3 rgb = max(s.rgb, vec3(0.0));
            float lum = dot(rgb, vec3(0.2126, 0.7152, 0.0722)) * uLumaStrength;
            vec3 t = rgb * (1.0 + 0.2 * lum * lum * lum);
            vec3 boosted = min(rgb + t * t, vec3(32.0));

            float bgCoC = max(0.0, min(s.a, centerCoC));
            float bgW = clamp((bgCoC - r + 2.0) * 0.5, 0.0, 1.0);
            bgColor += boosted * bgW;
            bgWeight += bgW;

            float fgCoC = -s.a;
            float fgW = clamp((fgCoC - r + 2.0) * 0.5, 0.0, 1.0) *
                        smoothstep(0.0, 0.1, fgCoC);
            fgColor += boosted * fgW;
            fgWeight += fgW;
        }

        bgColor *= 1.0 / max(bgWeight, 1.0);
        fgColor *= 1.0 / max(fgWeight, 1.0);
        float total = min(1.0, fgWeight * 3.14159265 / 22.0);
        vec3 color = mix(bgColor, fgColor, total);
        out_color = vec4(color, total);
        return;
    }

    if (pass_index == 3) {
        // Pass 4: 4-tap Tent Filter Pass (downsample_width x downsample_height RGBA16F)
        vec2 tc = gl_FragCoord.xy * inv_down_size;
        vec2 halfTexel = vec2(0.5) * inv_down_size;
        vec4 sum = texture(tex0, tc + vec2(-halfTexel.x, -halfTexel.y));
        sum += texture(tex0, tc + vec2( halfTexel.x, -halfTexel.y));
        sum += texture(tex0, tc + vec2(-halfTexel.x,  halfTexel.y));
        sum += texture(tex0, tc + vec2( halfTexel.x,  halfTexel.y));
        out_color = sum * 0.25;
        return;
    }

    // Pass 5: Full-res Combine Pass (inputs: scene color, full-res CoC, tent bokeh)
    vec2 output_size = max(vec2(textureSize(tex0, 0)), vec2(1.0));
    vec2 tc = gl_FragCoord.xy / output_size;
    vec4 src = texture(tex0, tc);
    float coc = texture(tex1, tc).r;
    vec4 dof = texture(tex2, tc);
    float s = smoothstep(0.1, 1.0, abs(coc));
    float blend = clamp(s + dof.a - s * dof.a, 0.0, 1.0);
    out_color = vec4(mix(src.rgb, dof.rgb, blend), src.a);
}
