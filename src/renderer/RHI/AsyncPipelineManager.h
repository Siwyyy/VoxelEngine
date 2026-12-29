#pragma once

#include "ResourceHandle.h"
#include "ResourcePool.h"
#include "Result.h"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <vector>
#include <vulkan/vulkan.h>

namespace voxl::rhi
{

    struct SpecializationInfoDesc
    {
        std::vector<VkSpecializationMapEntry> mapEntries;
        std::vector<uint8_t> data;
    };

    struct ShaderStageDesc
    {
        VkShaderStageFlagBits stage = VK_SHADER_STAGE_VERTEX_BIT;
        std::filesystem::path spirvPath;
        std::vector<uint32_t> spirvCode;
        std::string entryPoint = "main";
        std::optional<SpecializationInfoDesc> specialization;
    };

    struct GraphicsPipelineDesc
    {
        // Shader Stages
        std::vector<ShaderStageDesc> stages;

        // Vertex Input & Input Assembly
        std::vector<VkVertexInputBindingDescription> vertexBindings;
        std::vector<VkVertexInputAttributeDescription> vertexAttributes;

        VkPrimitiveTopology topology    = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkBool32 primitiveRestartEnable = VK_FALSE;

        // Viewport & Scissor
        uint32_t viewportCount = 1u;
        uint32_t scissorCount  = 1u;
        std::vector<VkViewport> viewports;
        std::vector<VkRect2D> scissors;

        // Rasterization
        VkPolygonMode polygonMode        = VK_POLYGON_MODE_FILL;
        VkCullModeFlags cullMode         = VK_CULL_MODE_BACK_BIT;
        VkFrontFace frontFace            = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        VkBool32 depthClampEnable        = VK_FALSE;
        VkBool32 rasterizerDiscardEnable = VK_FALSE;
        VkBool32 depthBiasEnable         = VK_FALSE;
        float depthBiasConstantFactor    = 0.0f;
        float depthBiasClamp             = 0.0f;
        float depthBiasSlopeFactor       = 0.0f;
        float lineWidth                  = 1.0f;

        // Multisampling
        VkSampleCountFlagBits rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkBool32 sampleShadingEnable               = VK_FALSE;
        float minSampleShading                     = 1.0f;

        // Depth & Stencil
        VkBool32 depthTestEnable       = VK_TRUE;
        VkBool32 depthWriteEnable      = VK_TRUE;
        VkCompareOp depthCompareOp     = VK_COMPARE_OP_LESS;
        VkBool32 depthBoundsTestEnable = VK_FALSE;
        VkBool32 stencilTestEnable     = VK_FALSE;
        VkStencilOpState frontStencil{};
        VkStencilOpState backStencil{};
        float minDepthBounds = 0.0f;
        float maxDepthBounds = 1.0f;

        // Color Blending
        std::vector<VkPipelineColorBlendAttachmentState> colorBlendAttachments;
        VkBool32 logicOpEnable              = VK_FALSE;
        VkLogicOp logicOp                   = VK_LOGIC_OP_COPY;
        std::array<float, 4> blendConstants = {0.0f, 0.0f, 0.0f, 0.0f};

        // Dynamic States
        std::vector<VkDynamicState> dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
        };

        // Pipeline Layout & Render Pass
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkRenderPass renderPass = VK_NULL_HANDLE;
        uint32_t subpass        = 0u;

        // Dynamic Rendering
        uint32_t viewMask = 0u;
        std::vector<VkFormat> colorAttachmentFormats;
        VkFormat depthAttachmentFormat   = VK_FORMAT_UNDEFINED;
        VkFormat stencilAttachmentFormat = VK_FORMAT_UNDEFINED;

        // Creation Flags & Debug
        VkPipelineCreateFlags flags = 0u;
        std::string debugName;
    };

    struct ComputePipelineDesc
    {
        ShaderStageDesc stage{
            .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        };
        VkPipelineLayout layout     = VK_NULL_HANDLE;
        VkPipelineCreateFlags flags = 0u;
        std::string debugName;
    };

    class AsyncPipelineManager
    {
    public:
        AsyncPipelineManager() = default;
        ~AsyncPipelineManager();

        AsyncPipelineManager(const AsyncPipelineManager&)            = delete;
        AsyncPipelineManager& operator=(const AsyncPipelineManager&) = delete;
        AsyncPipelineManager(AsyncPipelineManager&&)                 = delete;
        AsyncPipelineManager& operator=(AsyncPipelineManager&&)      = delete;

        // Lifecycle
        Result<void> initialize(VkDevice device, const std::filesystem::path& cacheFilePath, uint32_t workerThreads = 0u);
        void shutdown();

        // Async Pipeline Compilation
        [[nodiscard]] FuturePipelineHandle compileGraphicsPipelineAsync(GraphicsPipelineDesc desc);
        [[nodiscard]] FuturePipelineHandle compileComputePipelineAsync(ComputePipelineDesc desc);
        [[nodiscard]] Result<VkPipeline> resolvePipeline(FuturePipelineHandle handle);
        void destroyPipeline(FuturePipelineHandle handle);

        // Queries
        [[nodiscard]] bool isReady(FuturePipelineHandle handle) const;
        [[nodiscard]] VkPipeline tryGetPipeline(FuturePipelineHandle handle, VkPipeline fallback = VK_NULL_HANDLE) const;
        [[nodiscard]] uint32_t getWorkerCount() const;
        [[nodiscard]] VkPipelineCache getPipelineCache() const;

    private:
        struct PipelineEntry
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool ready                = false;
            bool destroyed            = false;
            Result<VkPipeline> result = std::unexpected(RHIError::UnknownError);
        };

        // Cache & Worker Management
        Result<void> loadCacheFromDisk();
        void saveCacheToDisk() const;
        void startWorkers(uint32_t workerCount);
        void stopWorkers();
        void enqueueTask(std::move_only_function<void(uint32_t)> task);

        // Internal Compilation
        Result<VkPipeline> compileGraphicsPipelineInternal(const GraphicsPipelineDesc& desc, VkPipelineCache cache) const;
        Result<VkPipeline> compileComputePipelineInternal(const ComputePipelineDesc& desc, VkPipelineCache cache) const;

        // Device & Pipeline Cache
        VkDevice m_device               = VK_NULL_HANDLE;
        VkPipelineCache m_pipelineCache = VK_NULL_HANDLE;
        std::filesystem::path m_cacheFilePath;

        // Worker Pool & Task Queue
        std::vector<VkPipelineCache> m_workerCaches;
        std::vector<std::jthread> m_workers;
        std::queue<std::move_only_function<void(uint32_t)>> m_tasks;
        mutable std::mutex m_queueMutex;
        std::condition_variable m_queueCv;
        bool m_stopping    = false;
        bool m_initialized = false;

        // Pipeline Registry
        mutable std::mutex m_entriesMutex;
        ResourcePool<FuturePipelineHandle, std::shared_ptr<PipelineEntry>> m_entries;
        std::vector<FuturePipelineHandle> m_trackedHandles;
    };

} // namespace voxl::rhi
