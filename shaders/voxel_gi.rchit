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
hitAttributeEXT vec3 hitNormal;

void main() {
    vec3 worldNormal = normalize(mat3(gl_ObjectToWorldEXT) * hitNormal);
    vec3 sunDir = normalize(ubo.sunDirection.xyz);
    float nDotL = max(dot(worldNormal, sunDir), 0.0);

    // Hemisphere ambient / sky GI tint
    float hemi = worldNormal.y * 0.5 + 0.5;
    vec3 groundTint = vec3(0.18, 0.16, 0.14);
    vec3 skyAmbient = mix(groundTint, ubo.skyColor.rgb, hemi) * 0.45;

    // Diffuse voxel albedo + direct sun + sky GI with subtle distance attenuation
    vec3 albedo = vec3(0.75, 0.78, 0.72);
    vec3 directSun = vec3(1.0, 0.96, 0.88) * nDotL * 0.85;
    float distAtten = 1.0 / (1.0 + 0.002 * gl_HitTEXT + 0.00005 * gl_HitTEXT * gl_HitTEXT);

    payload.radiance = albedo * (directSun + skyAmbient) * distAtten;
    payload.normal = worldNormal;
    payload.hitDistance = gl_HitTEXT;
}
