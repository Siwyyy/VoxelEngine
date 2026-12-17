#version 450

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec3 fragPos;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D voxelGIImage;

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec2 invViewportSize;
    uint rtEnabled;
    float giBlendFactor;
} push;

void main() {
    vec3 finalColor = fragColor;

    if (fragColor.g > fragColor.r + 0.1 && fragColor.g > fragColor.b + 0.1) {
        float gradient = clamp((fragPos.y - 15.0) / 30.0, 0.0, 1.0);
        float brightness = mix(0.7, 1.25, gradient);
        finalColor *= brightness;
    }

    if (push.rtEnabled != 0u) {
        vec2 screenUV = gl_FragCoord.xy * push.invViewportSize;
        vec3 giRadiance = texture(voxelGIImage, screenUV).rgb;
        vec3 giLit = finalColor * (0.55 + 0.75 * giRadiance) + giRadiance * 0.15;
        finalColor = mix(finalColor, giLit, clamp(push.giBlendFactor, 0.0, 1.0));
    }

    outColor = vec4(finalColor, 1.0);
}
