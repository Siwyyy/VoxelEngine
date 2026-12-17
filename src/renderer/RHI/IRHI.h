#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "IDevice.h"
#include "RHIError.h"
#include "RHITypes.h"
#include "ResourceHandle.h"
#include "Result.h"

struct GLFWwindow;

namespace voxl
{
    namespace rhi
    {
        class IRHI
        {
        public:
            virtual ~IRHI() = default;

            [[nodiscard]] virtual Result<void> init(GLFWwindow* window = nullptr) = 0;
            virtual void shutdown()                                               = 0;
            virtual void waitIdle()                                               = 0;

            // Explicit mGPU
            [[nodiscard]] virtual const std::vector<PhysicalAdapterInfo>& enumerateAdapters() const            = 0;
            [[nodiscard]] virtual Result<IDevice*> createDevice(std::span<const PhysicalAdapterInfo> adapters) = 0;
            [[nodiscard]] virtual IDevice* getDevice() const                                                   = 0;

            // Swapchain & WSI
            [[nodiscard]] virtual Result<SwapchainHandle> createSwapchain(GLFWwindow* window)                              = 0;
            [[nodiscard]] virtual Result<void> resizeSwapchain(SwapchainHandle swapchain, uint32_t width, uint32_t height) = 0;
            virtual void destroySwapchain(SwapchainHandle swapchain)                                                       = 0;

            // Frame loop
            [[nodiscard]] virtual Result<FrameSyncInfo> beginFrame()                                                                                                       = 0;
            [[nodiscard]] virtual Result<TextureHandle, SwapchainStatus> acquireNextImage(SwapchainHandle swapchain, uint32_t& outImageIndex)                              = 0;
            virtual void endFrame()                                                                                                                                        = 0;
            [[nodiscard]] virtual Result<void, SwapchainStatus> present(SwapchainHandle swapchain, TimelineSemaphoreHandle waitSem, uint64_t waitVal, uint32_t imageIndex) = 0;
        };
    } // namespace rhi
} // namespace voxl
