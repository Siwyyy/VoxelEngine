#version 450

layout(location = 0) in vec3 fragColor;
layout(location = 1) in vec3 fragPos;
layout(location = 2) in vec3 fragWorldPos;

layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D voxelGIImage;

layout(set = 0, binding = 1) uniform SceneLightingUBO {
    mat4 invViewProj;
    vec4 cameraPos;       // xyz = world camera pos, w = timeOfDay
    vec4 sunDirection;    // xyz = unit sun dir, w = sunIntensity
    vec4 lightDirection;  // xyz = active directional light (sun/moon), w = lightIntensity
    vec4 sunColor;        // rgb = linear light color, w = dayFactor
    vec4 skyZenithColor;  // rgb = zenith color, w = ambientStrength
    vec4 skyHorizonColor; // rgb = horizon color, w = twilightFactor
    vec4 groundColor;     // rgb = lower hemisphere bounce, w = fogStart
    vec4 fogParams;       // rgb = fog color, w = fogDensity
    vec4 giParams;        // x = invWidth, y = invHeight, z = rtEnabled (0/1), w = giBlendFactor
} scene;

void main() {
    vec3 baseColor = fragColor;

    // Subtle elevation variation on grass blocks
    if (fragColor.g > fragColor.r + 0.1 && fragColor.g > fragColor.b + 0.1) {
        float gradient = clamp((fragPos.y - 15.0) / 30.0, 0.0, 1.0);
        float brightness = mix(0.75, 1.20, gradient);
        baseColor *= brightness;
    }

    // Convert sRGB-authored block colors to linear albedo space for physically balanced HDR + ACES
    vec3 albedo = pow(max(baseColor, vec3(0.0)), vec3(2.2));

    // Reconstruct crisp flat voxel face normal from world-space fine derivatives
    vec3 dPdx = dFdxFine(fragWorldPos);
    vec3 dPdy = dFdyFine(fragWorldPos);
    vec3 crossN = cross(dPdy, dPdx);
    float crossLen = length(crossN);
    vec3 normal = (crossLen > 1e-6) ? (crossN / crossLen) : vec3(0.0, 1.0, 0.0);

    vec3 toCamera = scene.cameraPos.xyz - fragWorldPos;
    float dist = length(toCamera);
    vec3 viewDir = (dist > 1e-4) ? (toCamera / dist) : vec3(0.0, 0.0, 1.0);
    if (dot(normal, viewDir) < 0.0) {
        normal = -normal;
    }

    // Directional sun / moon lighting
    vec3 lightDir = normalize(scene.lightDirection.xyz);
    float nDotL = max(dot(normal, lightDir), 0.0);
    float wrapDiffuse = max((dot(normal, lightDir) + 0.10) / 1.10, 0.0);
    vec3 directLight = scene.sunColor.rgb * scene.lightDirection.w * (0.90 * nDotL + 0.10 * wrapDiffuse);

    // Sky / ground hemisphere ambient lighting
    float hemi = normal.y * 0.5 + 0.5;
    vec3 skyColor = mix(scene.skyHorizonColor.rgb, scene.skyZenithColor.rgb, clamp(max(normal.y, 0.0), 0.0, 1.0));
    vec3 ambientLight = mix(scene.groundColor.rgb, skyColor, hemi) * 0.75 * scene.skyZenithColor.w;

    // Specular only on water and softly on snow (keep matte grass/dirt/stone free of view-dependent sheen)
    vec3 halfVec = normalize(lightDir + viewDir);
    float nDotH = max(dot(normal, halfVec), 0.0);
    bool isWater = (fragColor.b > fragColor.r + 0.25 && fragColor.b > fragColor.g + 0.10);
    bool isSnow = (min(fragColor.r, min(fragColor.g, fragColor.b)) > 0.70);
    vec3 specular = vec3(0.0);
    if (isWater) {
        float fresnel = pow(1.0 - max(dot(normal, viewDir), 0.0), 4.0);
        specular = scene.sunColor.rgb * scene.lightDirection.w * pow(nDotH, 96.0) * 0.75 * step(0.01, nDotL);
        specular += skyColor * fresnel * 0.30;
    } else if (isSnow) {
        specular = scene.sunColor.rgb * scene.lightDirection.w * pow(nDotH, 40.0) * 0.12 * step(0.01, nDotL);
    }

    // Optional Hardware Ray Tracing Voxel Shadows & GI (rgb = indirect bounce/AO, a = sun shadow visibility)
    if (scene.giParams.z > 0.5) {
        vec2 screenUV = gl_FragCoord.xy * scene.giParams.xy;
        vec4 giSample = texture(voxelGIImage, screenUV);
        float giWeight = clamp(scene.giParams.w, 0.0, 1.0);
        float rtShadow = mix(1.0, giSample.a, giWeight);

        directLight *= rtShadow;
        specular *= rtShadow;
        ambientLight = mix(ambientLight, giSample.rgb * scene.skyZenithColor.w * 1.15, giWeight * 0.75);
    }

    vec3 litColor = albedo * (directLight + ambientLight) + specular;

    // Atmospheric distance fog with solar in-scattering
    float fogStart = scene.groundColor.w;
    float fogDensity = scene.fogParams.w;
    if (fogDensity > 0.0) {
        float fogDist = max(dist - fogStart, 0.0);
        float fogFactor = 1.0 - exp(-pow(fogDist * fogDensity, 1.65));

        vec3 sunDir = normalize(scene.sunDirection.xyz);
        float sunScatter = pow(max(dot(-viewDir, sunDir), 0.0), 6.0);
        float sunAboveHorizon = smoothstep(-0.12, 0.12, sunDir.y);
        vec3 fogColor = scene.fogParams.rgb + scene.sunColor.rgb * sunScatter * (0.35 + 0.65 * scene.skyHorizonColor.w) * sunAboveHorizon;

        litColor = mix(litColor, fogColor, clamp(fogFactor, 0.0, 1.0));
    }

    outColor = vec4(litColor, 1.0);
}
