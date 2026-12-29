#pragma once

#include <cstdint>

namespace voxl::rhi
{

    enum class RHIError : uint32_t
    {
        Success = 0u,
        UnknownError,
        OutOfMemory,
        DeviceLost,
        ValidationFailed,
        InvalidHandle,
        NotSupported,
        Timeout,
        FormatNotSupported,
        InitializationFailed,
        SurfaceLost
    };

    enum class SwapchainStatus : uint32_t
    {
        Optimal = 0u,
        Suboptimal,
        OutOfDate,
        Occluded,
        SurfaceLost,
        Error
    };

} // namespace voxl::rhi
