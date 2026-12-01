// SPDX-License-Identifier: GPL-3.0-or-later
//
// Hidden/MXFinalBloom 的最终合成阶段。输入纹理包含独立的粒子图层；
// 第 0 级辉光通过最后一次 UpsampleBox 恢复到全分辨率，再按
// main + bloom * intensity * color 在线性空间合成，最后编码回 KWin 输出。
#version 140

uniform sampler2D u_hdrTexture;
uniform sampler2D u_bloomTexture;
uniform sampler2D u_desktopTexture;
uniform int u_readDesktop;
uniform mat4 u_desktopToWorking;
uniform vec2 u_bloomTexelSize;
uniform float u_sampleScale;
uniform float u_bloomIntensity;
uniform vec3 u_bloomColor;
#include "transfer.glsl"

in vec2 v_texcoord;
out vec4 out_color;

void main()
{
    // The particle layer uses the same device-pixel grid as the output.
    // A bilinear sample can leak a bright particle into its neighbor when a
    // partial repaint changes the floating-point interpolation of the quad.
    ivec2 size = textureSize(u_hdrTexture, 0);
    ivec2 pixel = clamp(ivec2(v_texcoord * vec2(size)), ivec2(0), size - 1);
    vec4 particles = texelFetch(u_hdrTexture, pixel, 0);

    // 第 0 级为半分辨率，不能以单次双线性采样代替 PPv2 的四点 UpsampleBox。
    vec2 d = u_bloomTexelSize * (u_sampleScale * 0.5);
    vec3 bloom = texture(u_bloomTexture, v_texcoord + vec2(-d.x, -d.y)).rgb * 0.25;
    bloom += texture(u_bloomTexture, v_texcoord + vec2( d.x, -d.y)).rgb * 0.25;
    bloom += texture(u_bloomTexture, v_texcoord + vec2(-d.x,  d.y)).rgb * 0.25;
    bloom += texture(u_bloomTexture, v_texcoord + vec2( d.x,  d.y)).rgb * 0.25;

    vec3 effect = particles.rgb + bloom * u_bloomIntensity * u_bloomColor;
    float materialCoverage = clamp(particles.a, 0.0, 1.0);
    if (u_readDesktop != 0) {
        if (materialCoverage == 0.0 && all(equal(effect, vec3(0.0)))) {
            discard;
        }
        vec3 desktop = tfDecode(texelFetch(u_desktopTexture, pixel, 0).rgb);
        float transmittance = 1.0 - materialCoverage;
        vec3 gameDesktop = clamp((u_desktopToWorking * vec4(desktop, 0.0)).rgb, 0.0, 1.0) * transmittance;
        vec3 gameSdr = clamp(gameDesktop + effect, 0.0, 1.0);
        // Clip the game composite in BT.709 before gamut conversion. Apply
        // only its delta to the real desktop, preserving that desktop's HDR
        // and wide-gamut values wherever the material lets it show through.
        vec3 displayDelta = (u_colorMatrix * vec4(gameSdr - gameDesktop, 0.0)).rgb;
        out_color = vec4(tfEncode(desktop * transmittance + displayDelta), 1.0);
        return;
    }

    // Apply the game's SDR channel limits only to the isolated effect.
    vec3 color = clamp(effect, 0.0, 1.0);
    // A saturated blue channel can reach white before the glow is perceptually
    // bright. Use luminance for diffuse light so it fades into a light backdrop.
    float luminance = dot(color, vec3(0.2126, 0.7152, 0.0722));
    float lightCoverage = linearToSrgb(clamp(luminance, 0.0, 1.0));
    // Strong particle cores still cover the backdrop. Measure the direct
    // emission before SDR clipping, reaching full coverage at twice white.
    float emission = max(particles.r, max(particles.g, particles.b));
    float coreCoverage = clamp(emission * 0.5, 0.0, 1.0);
    float coverage = max(materialCoverage, max(lightCoverage, coreCoverage));

    vec3 linearOutput = (u_colorMatrix * vec4(color, 0.0)).rgb;
    vec3 encoded = tfEncode(linearOutput);
    // Remove the part of the output's black code already carried by the desktop.
    vec3 black = tfEncode(vec3(0.0));
    out_color = vec4(encoded - black * (1.0 - coverage), coverage);
}
