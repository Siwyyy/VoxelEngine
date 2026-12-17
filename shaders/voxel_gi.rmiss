#version 460
#extension GL_EXT_ray_tracing : require

struct RayPayload {
    vec3 radiance;
    vec3 normal;
    float hitDistance;
    uint depth;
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
    vec3 dir = normalize(gl_WorldRayDirectionEXT);

    vec3 horizonColor = mix(ubo.skyColor.rgb, vec3(0.75, 0.85, 0.95), 0.35);
    vec3 zenithColor = ubo.skyColor.rgb * 1.15;
    vec3 groundColor = ubo.skyColor.rgb * 0.25;

    vec3 sky = (dir.y >= 0.0)
        ? mix(horizonColor, zenithColor, pow(clamp(dir.y, 0.0, 1.0), 0.6))
        : mix(horizonColor, groundColor, pow(clamp(-dir.y, 0.0, 1.0), 0.5));

    vec3 sunDir = normalize(ubo.sunDirection.xyz);
    float sunDot = max(dot(dir, sunDir), 0.0);
    sky += vec3(1.0, 0.95, 0.85) * pow(sunDot, 64.0) * 0.6;

    payload.radiance = sky;
    payload.normal = -dir;
    payload.hitDistance = -1.0;
}
