#version 460
#extension GL_EXT_ray_tracing : require

struct RayPayload {
    vec3 albedo;
    vec3 normal;
    float hitDistance;
};

layout(set = 0, binding = 2) uniform RayTracingParamsUBO {
    mat4 invView;
    mat4 invProj;
    vec4 cameraPos;
    vec4 sunDirection;
    vec4 skyColor;
    uint frameIndex;
    uint padding0;
    uint padding1;
    uint padding2;
} ubo;

layout(location = 0) rayPayloadInEXT RayPayload payload;

void main() {
    payload.albedo = ubo.skyColor.rgb;
    payload.normal = -normalize(gl_WorldRayDirectionEXT);
    payload.hitDistance = -1.0;
}
