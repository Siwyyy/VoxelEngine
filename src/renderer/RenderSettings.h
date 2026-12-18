#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

#include <glm/glm.hpp>

namespace voxl
{
    struct RenderSettings
    {
        // Time of day & Sun (hours in [0.0, 24.0]: 6 = sunrise, 12 = noon, 18 = sunset, 0/24 = midnight)
        float timeOfDay   = 10.5f;
        float sunAzimuth  = 35.0f;
        bool autoCycleDay = true;
        float daySpeed    = 0.10f;

        // Atmosphere & Fog
        float sunIntensity    = 1.35f;
        float ambientStrength = 0.65f;
        float fogDensity      = 0.04f;
        float fogStart        = 20.0f;

        // HDR & Post-Processing (ACES Filmic)
        bool enableToneMapping = true;
        float exposure         = 1.00f;
        float saturation       = 1.06f;
        float contrast         = 1.02f;
        float bloomStrength    = 0.18f;
        float bloomThreshold   = 1.65f;
        float vignetteStrength = 0.15f;

        // Hardware Ray Tracing / Voxel Shadows & GI (triangle BLAS on MegaBuffer)
        bool enableRayTracingGI = true;
        float giBlendFactor     = 0.50f;

        // GPU Distance Culling
        bool enableDistanceCulling = true;
        float maxDrawDistance      = 50.0f;
    };

    struct AtmosphereParams
    {
        glm::vec3 sunDirection{0.45f, 0.80f, 0.38f};
        glm::vec3 lightDirection{0.45f, 0.80f, 0.38f};
        glm::vec3 lightColor{1.0f, 0.95f, 0.86f};
        float lightIntensity = 2.6f;

        glm::vec3 skyZenithColor{0.14f, 0.42f, 0.88f};
        glm::vec3 skyHorizonColor{0.62f, 0.80f, 0.96f};
        glm::vec3 groundColor{0.16f, 0.15f, 0.13f};
        glm::vec3 fogColor{0.62f, 0.80f, 0.96f};

        float dayFactor      = 1.0f;
        float twilightFactor = 0.0f;
    };

    [[nodiscard]] inline AtmosphereParams computeAtmosphereParams(const RenderSettings& settings)
    {
        auto smoothstep = [](float edge0, float edge1, float x) -> float
        {
            const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        };

        const float wrappedHour = std::fmod(std::fmod(settings.timeOfDay, 24.0f) + 24.0f, 24.0f);
        const float dayAngle    = ((wrappedHour - 6.0f) / 24.0f) * 2.0f * std::numbers::pi_v<float>;
        const float azimuthRad  = settings.sunAzimuth * (std::numbers::pi_v<float> / 180.0f);

        // Tilt solar orbital plane (~22 deg latitude) so noon sits at ~68 deg elevation and lights vertical voxel faces
        constexpr float tiltRad = 22.0f * (std::numbers::pi_v<float> / 180.0f);
        const float sinDay      = std::sin(dayAngle);
        const float cosDay      = std::cos(dayAngle);
        const glm::vec3 tilted{
            cosDay,
            sinDay * std::cos(tiltRad),
            sinDay * std::sin(tiltRad),
        };

        const float cosAz      = std::cos(azimuthRad);
        const float sinAz      = std::sin(azimuthRad);
        const glm::vec3 sunDir = glm::normalize(glm::vec3{
            tilted.x * cosAz - tilted.z * sinAz,
            tilted.y,
            tilted.x * sinAz + tilted.z * cosAz,
        });

        const float dayFactor      = smoothstep(-0.08f, 0.25f, sunDir.y);
        const float sunLightFade   = smoothstep(-0.04f, 0.14f, sunDir.y);
        const float twilightDelta  = (sunDir.y - 0.04f) / 0.15f;
        const float twilightFactor = std::exp(-(twilightDelta * twilightDelta));

        // Physically balanced linear HDR colors for night, twilight (golden hour), and midday
        constexpr glm::vec3 nightZenith{0.005f, 0.012f, 0.038f};
        constexpr glm::vec3 twilightZenith{0.07f, 0.10f, 0.28f};
        constexpr glm::vec3 dayZenith{0.055f, 0.20f, 0.62f};

        constexpr glm::vec3 nightHorizon{0.016f, 0.028f, 0.065f};
        constexpr glm::vec3 twilightHorizon{0.82f, 0.30f, 0.10f};
        constexpr glm::vec3 dayHorizon{0.28f, 0.48f, 0.78f};

        constexpr glm::vec3 nightGround{0.010f, 0.014f, 0.022f};
        constexpr glm::vec3 dayGround{0.10f, 0.10f, 0.09f};

        constexpr glm::vec3 daySunColor{1.0f, 0.96f, 0.88f};
        constexpr glm::vec3 twilightSunColor{1.0f, 0.44f, 0.16f};
        constexpr glm::vec3 moonLightColor{0.34f, 0.48f, 0.78f};

        glm::vec3 zenith  = glm::mix(nightZenith, dayZenith, dayFactor);
        zenith            = glm::mix(zenith, twilightZenith, twilightFactor * 0.65f);
        glm::vec3 horizon = glm::mix(nightHorizon, dayHorizon, dayFactor);
        horizon           = glm::mix(horizon, twilightHorizon, twilightFactor * 0.85f);
        glm::vec3 ground  = glm::mix(nightGround, dayGround, dayFactor);

        AtmosphereParams out{};
        out.sunDirection    = sunDir;
        out.skyZenithColor  = zenith;
        out.skyHorizonColor = horizon;
        out.groundColor     = ground;
        out.fogColor        = glm::mix(horizon, zenith, 0.12f);
        out.dayFactor       = dayFactor;
        out.twilightFactor  = twilightFactor;

        if (sunLightFade > 0.05f)
        {
            out.lightDirection = sunDir;
            out.lightColor     = glm::mix(daySunColor, twilightSunColor, twilightFactor * 0.80f);
            out.lightIntensity = settings.sunIntensity * sunLightFade;
        }
        else
        {
            // Gentle cool moonlight opposite the sun during night
            const glm::vec3 moonDir = glm::normalize(glm::vec3(-sunDir.x, std::max(-sunDir.y, 0.30f), -sunDir.z));
            out.lightDirection      = moonDir;
            out.lightColor          = moonLightColor;
            out.lightIntensity      = settings.sunIntensity * 0.14f;
        }

        return out;
    }

    // Matches std140 SceneLightingUBO in shaders/shader.frag and shaders/sky.frag (208 bytes)
    struct alignas(16) SceneLightingUBO
    {
        glm::mat4 invViewProj{1.0f};
        glm::vec4 cameraPos{0.0f};       // xyz = world camera pos, w = timeOfDay
        glm::vec4 sunDirection{0.0f};    // xyz = unit sun dir, w = sunIntensity
        glm::vec4 lightDirection{0.0f};  // xyz = active directional light (sun/moon), w = lightIntensity
        glm::vec4 sunColor{1.0f};        // rgb = linear light color, w = dayFactor
        glm::vec4 skyZenithColor{0.0f};  // rgb = zenith color, w = ambientStrength
        glm::vec4 skyHorizonColor{0.0f}; // rgb = horizon color, w = twilightFactor
        glm::vec4 groundColor{0.0f};     // rgb = lower hemisphere bounce, w = fogStart
        glm::vec4 fogParams{0.0f};       // rgb = fog color, w = fogDensity
        glm::vec4 giParams{0.0f};        // x = invWidth, y = invHeight, z = rtEnabled (0/1), w = giBlendFactor
    };

    static_assert(sizeof(SceneLightingUBO) == 208u, "SceneLightingUBO must match std140 shader layout");
} // namespace voxl
