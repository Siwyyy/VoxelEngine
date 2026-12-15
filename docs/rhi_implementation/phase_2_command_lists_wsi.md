# Faza 2: Architektura RHI - Command Lists, WSI & mGPU (C++ Tutorial)

Ten dokument to szczegółowy przewodnik implementacji (kopiuj-wklej) dla Fazy 2 silnika VoxelEngine. Skupia się na hierarchii list rozkazów, pełnej obsłudze Swapchaina (z systemem statusów i usypianiem wątku przy minimalizacji) oraz enumeracji urządzeń fizycznych.

## 1. Explicit mGPU (Enumeracja układów graficznych)

Utwórz interfejsy i klasy do enumeracji kart graficznych. Explicit mGPU pozwala aplikacji samodzielnie wybierać urządzenie i zarządzać wieloma układami, jeśli są dostępne.

**Plik:** `src/renderer/RHI/Adapter.h`
```cpp
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace RHI {

enum class AdapterType {
    Discrete,
    Integrated,
    Virtual,
    Cpu,
    Unknown
};

struct AdapterDesc {
    std::string name;
    uint32_t vendorId;
    uint32_t deviceId;
    AdapterType type;
    size_t dedicatedVideoMemory;
};

class IAdapter {
public:
    virtual ~IAdapter() = default;
    virtual const AdapterDesc& GetDesc() const = 0;
};

class IFactory {
public:
    virtual ~IFactory() = default;
    virtual std::vector<IAdapter*> EnumerateAdapters() = 0;
};

} // namespace RHI
```

**Plik:** `src/renderer/RHI/Vulkan/VulkanFactory.cpp`
```cpp
#include "Adapter.h"
#include <vulkan/vulkan.h>
#include <stdexcept>

namespace RHI {

class VulkanAdapter : public IAdapter {
public:
    VulkanAdapter(VkPhysicalDevice physicalDevice) : physicalDevice(physicalDevice) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(physicalDevice, &props);
        
        VkPhysicalDeviceMemoryProperties memProps;
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProps);
        
        desc.name = props.deviceName;
        desc.vendorId = props.vendorID;
        desc.deviceId = props.deviceID;
        
        switch(props.deviceType) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: desc.type = AdapterType::Discrete; break;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: desc.type = AdapterType::Integrated; break;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: desc.type = AdapterType::Virtual; break;
            case VK_PHYSICAL_DEVICE_TYPE_CPU: desc.type = AdapterType::Cpu; break;
            default: desc.type = AdapterType::Unknown; break;
        }
        
        desc.dedicatedVideoMemory = 0;
        for (uint32_t i = 0; i < memProps.memoryHeapCount; ++i) {
            if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                desc.dedicatedVideoMemory += memProps.memoryHeaps[i].size;
            }
        }
    }
    
    const AdapterDesc& GetDesc() const override { return desc; }
    VkPhysicalDevice GetPhysicalDevice() const { return physicalDevice; }
    
private:
    VkPhysicalDevice physicalDevice;
    AdapterDesc desc;
};

class VulkanFactory : public IFactory {
public:
    VulkanFactory(VkInstance instance) : instance(instance) {}
    
    std::vector<IAdapter*> EnumerateAdapters() override {
        uint32_t deviceCount = 0;
        vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
        
        if (deviceCount == 0) {
            throw std::runtime_error("Failed to find GPUs with Vulkan support!");
        }
        
        std::vector<VkPhysicalDevice> devices(deviceCount);
        vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());
        
        for (const auto& device : devices) {
            adapters.push_back(new VulkanAdapter(device));
        }
        
        return adapters; // Uwaga na zarządzanie pamięcią (wymaga np. unique_ptr w prod)
    }
    
private:
    VkInstance instance;
    std::vector<IAdapter*> adapters;
};

} // namespace RHI
```

## 2. Hierarchia Command Lists

W Vulkanie kolejka graficzna potrafi wykonywać zadania obliczeniowe i transferowe. Dziedziczenie interfejsów (ITransfer -> ICompute -> IGraphics) zapobiega np. użyciu `draw()` na kolejce transferowej w czasie kompilacji. Zaimplementujemy je w jednej klasie `VulkanCommandList`, a użytkownik dostanie wskaźnik na odpowiedni interfejs (upcast).

**Plik:** `src/renderer/RHI/CommandList.h`
```cpp
#pragma once
#include <cstdint>

namespace RHI {

class IBuffer; // Forward decl
class ITexture;

class ITransferCommandList {
public:
    virtual ~ITransferCommandList() = default;
    virtual void CopyBufferRegion(IBuffer* src, IBuffer* dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size) = 0;
    virtual void CopyBufferToTexture(IBuffer* src, ITexture* dst) = 0;
    // ...
};

class IComputeCommandList : public ITransferCommandList {
public:
    virtual void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) = 0;
    virtual void DispatchIndirect(IBuffer* argsBuffer, uint64_t offset) = 0;
    // ...
};

class IGraphicsCommandList : public IComputeCommandList {
public:
    virtual void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) = 0;
    virtual void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) = 0;
    virtual void SetViewport(float x, float y, float width, float height, float minDepth, float maxDepth) = 0;
    virtual void SetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) = 0;
    // ...
};

} // namespace RHI
```

**Plik:** `src/renderer/RHI/Vulkan/VulkanCommandList.h`
```cpp
#pragma once
#include "../CommandList.h"
#include <vulkan/vulkan.h>

namespace RHI {

class VulkanCommandList final : public IGraphicsCommandList {
public:
    VulkanCommandList(VkCommandBuffer commandBuffer);
    
    // ITransfer
    void CopyBufferRegion(IBuffer* src, IBuffer* dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size) override;
    void CopyBufferToTexture(IBuffer* src, ITexture* dst) override;
    
    // ICompute
    void Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) override;
    void DispatchIndirect(IBuffer* argsBuffer, uint64_t offset) override;
    
    // IGraphics
    void Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) override;
    void DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) override;
    void SetViewport(float x, float y, float width, float height, float minDepth, float maxDepth) override;
    void SetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) override;
    
    VkCommandBuffer GetHandle() const { return m_commandBuffer; }

private:
    VkCommandBuffer m_commandBuffer;
};

} // namespace RHI
```

**Plik:** `src/renderer/RHI/Vulkan/VulkanCommandList.cpp`
```cpp
#include "VulkanCommandList.h"

namespace RHI {

VulkanCommandList::VulkanCommandList(VkCommandBuffer commandBuffer) 
    : m_commandBuffer(commandBuffer) {}

void VulkanCommandList::CopyBufferRegion(IBuffer* src, IBuffer* dst, uint64_t srcOffset, uint64_t dstOffset, uint64_t size) {
    // Rzutowanie IBuffer na VulkanBuffer w celu pobrania VkBuffer 
    // VkBuffer vkSrc = static_cast<VulkanBuffer*>(src)->GetHandle();
    // VkBuffer vkDst = static_cast<VulkanBuffer*>(dst)->GetHandle();
    // VkBufferCopy copyRegion{}; ...
    // vkCmdCopyBuffer(m_commandBuffer, vkSrc, vkDst, 1, &copyRegion);
}

void VulkanCommandList::CopyBufferToTexture(IBuffer* src, ITexture* dst) {
    // Implementacja kopiowania buffer->image
}

void VulkanCommandList::Dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ) {
    vkCmdDispatch(m_commandBuffer, groupCountX, groupCountY, groupCountZ);
}

void VulkanCommandList::DispatchIndirect(IBuffer* argsBuffer, uint64_t offset) {
    // vkCmdDispatchIndirect(m_commandBuffer, buffer, offset);
}

void VulkanCommandList::Draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance) {
    vkCmdDraw(m_commandBuffer, vertexCount, instanceCount, firstVertex, firstInstance);
}

void VulkanCommandList::DrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
    vkCmdDrawIndexed(m_commandBuffer, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void VulkanCommandList::SetViewport(float x, float y, float width, float height, float minDepth, float maxDepth) {
    VkViewport viewport{};
    viewport.x = x;
    viewport.y = y;
    viewport.width = width;
    viewport.height = height;
    viewport.minDepth = minDepth;
    viewport.maxDepth = maxDepth;
    vkCmdSetViewport(m_commandBuffer, 0, 1, &viewport);
}

void VulkanCommandList::SetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
    VkRect2D scissor{};
    scissor.offset = { x, y };
    scissor.extent = { width, height };
    vkCmdSetScissor(m_commandBuffer, 0, 1, &scissor);
}

} // namespace RHI
```

## 3. Swapchain i WSI (Window System Integration)

Obsługa statusów swapchaina jest krytyczna. Oprócz klasycznych Suboptimal i OutOfDate, wprowadzamy `Occluded` – dla stanu zminimalizowanego.

**Plik:** `src/renderer/RHI/Swapchain.h`
```cpp
#pragma once
#include <cstdint>

namespace RHI {

class ITexture;

enum class SwapchainStatus {
    Optimal,
    Suboptimal,
    OutOfDate,
    Occluded,  // Okno zminimalizowane (szerokość/wysokość = 0)
    Error
};

class ISwapchain {
public:
    virtual ~ISwapchain() = default;
    
    virtual SwapchainStatus AcquireNextImage(uint32_t& outImageIndex) = 0;
    virtual SwapchainStatus Present(uint32_t imageIndex) = 0;
    virtual void Resize(uint32_t width, uint32_t height) = 0;
    
    virtual ITexture* GetBackBuffer(uint32_t index) = 0;
    virtual uint32_t GetImageCount() const = 0;
};

} // namespace RHI
```

**Plik:** `src/renderer/RHI/Vulkan/VulkanSwapchain.cpp`
```cpp
#include "../Swapchain.h"
#include <vulkan/vulkan.h>
#include <vector>

namespace RHI {

class VulkanSwapchain : public ISwapchain {
public:
    VulkanSwapchain(VkDevice device, VkSwapchainKHR swapchain) 
        : m_device(device), m_swapchain(swapchain) {
        // vkGetSwapchainImagesKHR(...)
    }

    SwapchainStatus AcquireNextImage(uint32_t& outImageIndex) override {
        if (m_isOccluded) return SwapchainStatus::Occluded;

        VkResult result = vkAcquireNextImageKHR(
            m_device, 
            m_swapchain, 
            UINT64_MAX, 
            m_imageAvailableSemaphore, 
            VK_NULL_HANDLE, 
            &outImageIndex
        );

        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            return SwapchainStatus::OutOfDate;
        } else if (result == VK_SUBOPTIMAL_KHR) {
            return SwapchainStatus::Suboptimal;
        } else if (result != VK_SUCCESS) {
            return SwapchainStatus::Error;
        }

        return SwapchainStatus::Optimal;
    }

    SwapchainStatus Present(uint32_t imageIndex) override {
        if (m_isOccluded) return SwapchainStatus::Occluded;

        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        // Konfiguracja semaforów wait
        // presentInfo.waitSemaphoreCount = 1;
        // presentInfo.pWaitSemaphores = &m_renderFinishedSemaphore;
        
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &m_swapchain;
        presentInfo.pImageIndices = &imageIndex;

        // Wywołanie vkQueuePresentKHR wymaga referencji do kolejki. 
        // Zakładamy dostęp do kolejki prezentacji m_presentQueue
        VkResult result = vkQueuePresentKHR(m_presentQueue, &presentInfo);

        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            return SwapchainStatus::OutOfDate;
        } else if (result == VK_SUBOPTIMAL_KHR) {
            return SwapchainStatus::Suboptimal;
        } else if (result != VK_SUCCESS) {
            return SwapchainStatus::Error;
        }

        return SwapchainStatus::Optimal;
    }

    void Resize(uint32_t width, uint32_t height) override {
        if (width == 0 || height == 0) {
            m_isOccluded = true;
        } else {
            m_isOccluded = false;
            // Odtworzenie swapchaina
            // RecreateSwapchain(width, height);
        }
    }

    ITexture* GetBackBuffer(uint32_t index) override { return nullptr; /* zwraca wrapper na image */ }
    uint32_t GetImageCount() const override { return static_cast<uint32_t>(m_images.size()); }

private:
    VkDevice m_device;
    VkSwapchainKHR m_swapchain;
    VkQueue m_presentQueue;
    VkSemaphore m_imageAvailableSemaphore;
    std::vector<VkImage> m_images;
    bool m_isOccluded = false;
};

} // namespace RHI
```

## 4. Główna Pętla i Pauzowanie (Occluded State)

Kluczowe rozwiązanie, zapobiegające marnowaniu cykli CPU, gdy okno jest zminimalizowane (Occluded). Wykorzystamy `glfwWaitEvents()`.

**Plik:** `src/engine/Core/Application.cpp`
```cpp
#include <GLFW/glfw3.h>
#include "RHI/Swapchain.h"
#include <iostream>

class Application {
public:
    void Run() {
        while (!glfwWindowShouldClose(m_window)) {
            
            // Obsługa minimalizacji (Occluded)
            if (m_isOccluded) {
                // Okno zminimalizowane: zatrzymujemy główną pętlę i czekamy na event z systemu.
                // Używamy glfwWaitEvents() zamiast glfwPollEvents(), 
                // aby uśpić wątek i nie zużywać 100% rdzenia CPU!
                glfwWaitEvents();
                continue; 
            } else {
                glfwPollEvents();
            }

            RenderFrame();
        }
    }

    void OnResize(int width, int height) {
        if (width == 0 || height == 0) {
            m_isOccluded = true;
            m_swapchain->Resize(0, 0);
        } else {
            m_isOccluded = false;
            m_swapchain->Resize(width, height); // Tutaj odtwarzamy swapchain
        }
    }

private:
    void RenderFrame() {
        uint32_t imageIndex;
        RHI::SwapchainStatus status = m_swapchain->AcquireNextImage(imageIndex);

        if (status == RHI::SwapchainStatus::Occluded) {
            m_isOccluded = true;
            return;
        } else if (status == RHI::SwapchainStatus::OutOfDate || status == RHI::SwapchainStatus::Suboptimal) {
            // Pobranie nowych wymiarów i odtworzenie swapchaina
            int w, h;
            glfwGetFramebufferSize(m_window, &w, &h);
            OnResize(w, h);
            return; // Przeskakujemy klatkę
        } else if (status == RHI::SwapchainStatus::Error) {
            throw std::runtime_error("Swapchain Acquire Error");
        }

        // Renderowanie używając IGraphicsCommandList
        // ...

        status = m_swapchain->Present(imageIndex);
        
        if (status == RHI::SwapchainStatus::OutOfDate || status == RHI::SwapchainStatus::Suboptimal) {
            int w, h;
            glfwGetFramebufferSize(m_window, &w, &h);
            OnResize(w, h);
        }
    }

    GLFWwindow* m_window;
    RHI::ISwapchain* m_swapchain;
    bool m_isOccluded = false;
};
```
