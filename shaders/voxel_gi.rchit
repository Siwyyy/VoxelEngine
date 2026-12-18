#version 460
#extension GL_EXT_ray_tracing : require

struct RayPayload {
    vec3 albedo;
    vec3 normal;
    float hitDistance;
};

struct GeoOffset {
    uint firstVertex;
    uint firstIndex;
};

layout(std430, set = 0, binding = 3) readonly buffer GeometryOffsetBuffer {
    GeoOffset offsets[];
} geoOffsets;

layout(std430, set = 0, binding = 4) readonly buffer MegaVertexBuffer {
    float verts[];
} megaVertices;

layout(std430, set = 0, binding = 5) readonly buffer MegaIndexBuffer {
    uint indices[];
} megaIndices;

layout(location = 0) rayPayloadInEXT RayPayload payload;

vec3 readVertexPos(uint vertexIndex) {
    uint base = vertexIndex * 6u;
    return vec3(megaVertices.verts[base + 0u],
                megaVertices.verts[base + 1u],
                megaVertices.verts[base + 2u]);
}

vec3 readVertexColor(uint vertexIndex) {
    uint base = vertexIndex * 6u;
    return vec3(megaVertices.verts[base + 3u],
                megaVertices.verts[base + 4u],
                megaVertices.verts[base + 5u]);
}

void main() {
    uint geoIdx = uint(gl_InstanceCustomIndexEXT);
    vec3 normal = -normalize(gl_WorldRayDirectionEXT);
    vec3 albedo = vec3(0.35);

    if (geoIdx < geoOffsets.offsets.length()) {
        GeoOffset g = geoOffsets.offsets[geoIdx];
        uint idxBase = g.firstIndex + uint(gl_PrimitiveID) * 3u;
        if (idxBase + 2u < megaIndices.indices.length()) {
            uint v0 = g.firstVertex + megaIndices.indices[idxBase + 0u];
            uint v1 = g.firstVertex + megaIndices.indices[idxBase + 1u];
            uint v2 = g.firstVertex + megaIndices.indices[idxBase + 2u];
            uint maxVertIdx = megaVertices.verts.length() / 6u;
            if (v0 < maxVertIdx && v1 < maxVertIdx && v2 < maxVertIdx) {
                vec3 p0 = readVertexPos(v0);
                vec3 p1 = readVertexPos(v1);
                vec3 p2 = readVertexPos(v2);
                vec3 c = cross(p1 - p0, p2 - p0);
                float lenC = length(c);
                if (lenC > 1e-6) {
                    normal = c / lenC;
                    if (dot(normal, gl_WorldRayDirectionEXT) > 0.0) {
                        normal = -normal;
                    }
                }
                vec3 baseColor = readVertexColor(v0);
                albedo = pow(max(baseColor, vec3(0.0)), vec3(2.2));
            }
        }
    }

    payload.albedo = albedo;
    payload.normal = normal;
    payload.hitDistance = gl_HitTEXT;
}
