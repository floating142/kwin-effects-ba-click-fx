// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hidden/MXFinalBloom 的预筛选阶段。使用四点盒式滤波降到半分辨率，依次执行半精度
// 上限钳制、材质 Clamp 和 PPv2 QuadraticThreshold。SoftKnee 为 0 时近似硬阈值，
// 但仍保留完整公式。
#version 140

uniform sampler2D u_texture;
uniform sampler2D u_desktopTexture;
uniform int u_readDesktop;
uniform vec2 u_texelSize; // HDR 源纹理的纹理像素尺寸。
// x=threshold，y=threshold-knee，z=2*knee，w=0.25/knee。
uniform vec4 u_filter;
uniform float u_clampMax;

#include "transfer.glsl"

in vec2 v_texcoord;
out vec4 out_color;

vec3 sampleDesktop(vec2 uv)
{
    vec3 linearOutput = tfDecode(texture(u_desktopTexture, uv).rgb);
    return clamp((u_colorMatrix * vec4(linearOutput, 0.0)).rgb, 0.0, 1.0);
}

vec3 prefilter(vec3 c)
{
    // 钳位必须发生在阈值贡献计算之前，与 PPv2 的运算顺序一致。
    c = min(c, vec3(65504.0));
    c = min(c, vec3(u_clampMax));

    // 使用 RGB 最大分量，使高亮单色像素同样产生辉光。
    float br = max(c.r, max(c.g, c.b));
    float soft = br - u_filter.y;
    soft = clamp(soft, 0.0, u_filter.z);
    soft = soft * soft * u_filter.w;
    float contrib = max(soft, br - u_filter.x) / max(br, 1e-4);

    return c * contrib;
}

void main()
{
    vec2 d = u_texelSize;
    vec2 taps[4] = vec2[4](
        v_texcoord + vec2(-d.x, -d.y), v_texcoord + vec2(d.x, -d.y),
        v_texcoord + vec2(-d.x,  d.y), v_texcoord + vec2(d.x,  d.y));
    vec4 particles[4] = vec4[4](
        texture(u_texture, taps[0]), texture(u_texture, taps[1]),
        texture(u_texture, taps[2]), texture(u_texture, taps[3]));
    vec4 foreground = (particles[0] + particles[1] + particles[2] + particles[3]) * 0.25;
    vec3 glow;
    if (u_readDesktop != 0 && any(greaterThan(foreground.rgb, vec3(0.0)))) {
        vec3 desktop = vec3(0.0);
        vec3 visibleDesktop = vec3(0.0);
        for (int i = 0; i < 4; ++i) {
            vec3 background = sampleDesktop(taps[i]);
            desktop += background;
            visibleDesktop += background * (1.0 - clamp(particles[i].a, 0.0, 1.0));
        }
        // Apply the change in bloom caused by the particles.
        glow = prefilter(foreground.rgb + visibleDesktop * 0.25) - prefilter(desktop * 0.25);
    } else {
        glow = prefilter(foreground.rgb);
    }
    out_color = vec4(glow, 1.0);
}
