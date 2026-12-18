#version 450

layout(location = 0) in vec2 inUV;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D hdrSceneTexture;

layout(push_constant) uniform PostProcessPushConstants {
    vec2 invResolution;
    float exposure;
    float saturation;
    float contrast;
    float bloomStrength;
    float bloomThreshold;
    float vignetteStrength;
    uint enableToneMap;
    uint padding0;
    uint padding1;
    uint padding2;
} push;

vec3 extractBloomSample(vec2 uv, float threshold) {
    vec3 c = texture(hdrSceneTexture, clamp(uv, vec2(0.001), vec2(0.999))).rgb;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float softKnee = 0.25;
    float rq = clamp(lum - threshold + softKnee, 0.0, 2.0 * softKnee);
    rq = (rq * rq) / (4.0 * softKnee + 1e-4);
    float weight = max(rq, lum - threshold) / max(lum, 1e-4);
    return c * max(weight, 0.0);
}

vec3 sampleSoftBloom(vec2 uv) {
    const vec2 dirs[8] = vec2[](
        vec2( 1.0,  0.0),
        vec2(-1.0,  0.0),
        vec2( 0.0,  1.0),
        vec2( 0.0, -1.0),
        vec2( 0.7071,  0.7071),
        vec2(-0.7071,  0.7071),
        vec2( 0.7071, -0.7071),
        vec2(-0.7071, -0.7071)
    );

    vec3 accum = extractBloomSample(uv, push.bloomThreshold) * 0.20;
    vec2 r1 = push.invResolution * 3.0;
    vec2 r2 = push.invResolution * 7.5;

    for (int i = 0; i < 8; ++i) {
        accum += extractBloomSample(uv + dirs[i] * r1, push.bloomThreshold) * 0.06;
        accum += extractBloomSample(uv + dirs[i] * r2, push.bloomThreshold) * 0.04;
    }

    return accum;
}

vec3 acesFilmicToneMap(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 hdrColor = texture(hdrSceneTexture, inUV).rgb;

    if (push.bloomStrength > 0.001) {
        vec3 bloom = sampleSoftBloom(inUV);
        hdrColor += bloom * push.bloomStrength;
    }

    hdrColor *= max(push.exposure, 0.01);

    vec3 color;
    if (push.enableToneMap != 0u) {
        color = acesFilmicToneMap(hdrColor);
    } else {
        color = clamp(hdrColor, 0.0, 1.0);
    }

    // Saturation around Rec.709 luminance
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color = mix(vec3(luma), color, push.saturation);

    // Subtle filmic contrast around linear mid-gray (0.18)
    color = max(color, vec3(0.0));
    color = pow(color / 0.18, vec3(push.contrast)) * 0.18;

    // Soft radial vignette
    if (push.vignetteStrength > 0.001) {
        vec2 centered = inUV * 2.0 - 1.0;
        float vig = 1.0 - dot(centered, centered) * push.vignetteStrength;
        color *= clamp(vig, 0.0, 1.0);
    }

    outColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
