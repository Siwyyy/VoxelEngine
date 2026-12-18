#version 450

layout(location = 0) in vec2 inNdc;

layout(location = 0) out vec4 outColor;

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

float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

void main() {
    vec4 worldFar = scene.invViewProj * vec4(inNdc.x, inNdc.y, 1.0, 1.0);
    vec3 worldPos = worldFar.xyz / worldFar.w;
    vec3 rayDir = normalize(worldPos - scene.cameraPos.xyz);

    vec3 sunDir = normalize(scene.sunDirection.xyz);
    float dayFactor = scene.sunColor.w;
    float twilightFactor = scene.skyHorizonColor.w;

    // Smooth vertical sky gradient
    vec3 sky;
    if (rayDir.y >= 0.0) {
        float zenithBlend = pow(clamp(rayDir.y, 0.0, 1.0), 0.55);
        sky = mix(scene.skyHorizonColor.rgb, scene.skyZenithColor.rgb, zenithBlend);
    } else {
        float groundBlend = pow(clamp(-rayDir.y, 0.0, 1.0), 0.45);
        sky = mix(scene.skyHorizonColor.rgb, scene.groundColor.rgb, groundBlend);
    }

    // Horizon atmospheric haze band
    float horizonBand = exp(-abs(rayDir.y) * 9.0);
    sky = mix(sky, scene.skyHorizonColor.rgb * (1.05 + 0.25 * twilightFactor), horizonBand * 0.45);

    // Solar scattering halo + HDR sun disc
    float sunDot = max(dot(rayDir, sunDir), 0.0);
    float sunAboveHorizon = smoothstep(-0.08, 0.06, sunDir.y);
    if (sunAboveHorizon > 0.0) {
        vec3 warmSunTint = mix(vec3(1.0, 0.94, 0.82), vec3(1.0, 0.46, 0.18), twilightFactor * 0.85);
        float mieGlow = pow(sunDot, 10.0) * (0.28 + 0.65 * twilightFactor);
        float corona = pow(sunDot, 180.0) * 1.8;
        float sunDisc = smoothstep(0.9990, 0.9996, sunDot) * 9.0;
        sky += warmSunTint * (mieGlow + corona + sunDisc) * sunAboveHorizon;
    }

    // Moon disc & subtle night stars when sun is below horizon
    float nightFactor = 1.0 - dayFactor;
    if (nightFactor > 0.05) {
        vec3 moonDir = normalize(vec3(-sunDir.x, max(-sunDir.y, 0.20), -sunDir.z));
        float moonDot = max(dot(rayDir, moonDir), 0.0);
        float moonGlow = pow(moonDot, 64.0) * 0.25;
        float moonDisc = smoothstep(0.9993, 0.9997, moonDot) * 2.2;
        sky += vec3(0.75, 0.84, 1.0) * (moonGlow + moonDisc) * nightFactor;

        if (rayDir.y > 0.04) {
            vec3 starCell = floor(rayDir * 240.0);
            float starVal = hash31(starCell);
            if (starVal > 0.9965) {
                float twinkle = 0.6 + 0.4 * sin(scene.cameraPos.w * 25.0 + starVal * 628.0);
                float horizonFade = smoothstep(0.04, 0.25, rayDir.y);
                sky += vec3(0.85, 0.90, 1.0) * ((starVal - 0.9965) / 0.0035) * 1.4 * twinkle * horizonFade * nightFactor;
            }
        }
    }

    outColor = vec4(sky, 1.0);
}
