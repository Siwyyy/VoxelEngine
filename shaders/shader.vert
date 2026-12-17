#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inColor;

layout(location = 0) out vec3 fragColor;
layout(location = 1) out vec3 fragPos;

layout(push_constant) uniform PushConstants {
    mat4 mvp;
    vec2 invViewportSize;
    uint rtEnabled;
    float giBlendFactor;
} push;

void main() {
    gl_Position = push.mvp * vec4(inPosition, 1.0);
    fragColor = inColor;
    fragPos = inPosition;
}
