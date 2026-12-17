#include "AsyncPipelineManager.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <system_error>
#include <utility>

namespace voxl
{
    namespace rhi
    {
        namespace
        {
            [[nodiscard]] RHIError mapVkResult(VkResult result)
            {
                switch (result)
                {
                    case VK_SUCCESS:
                        return RHIError::Success;
                    case VK_ERROR_OUT_OF_HOST_MEMORY:
                    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                        return RHIError::OutOfMemory;
                    case VK_ERROR_DEVICE_LOST:
                        return RHIError::DeviceLost;
                    default:
                        return RHIError::InitializationFailed;
                }
            }

            [[nodiscard]] Result<std::vector<uint32_t>> loadSpirvFromFile(const std::filesystem::path& path)
            {
                std::ifstream file(path, std::ios::binary | std::ios::ate);
                if (!file.is_open())
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }

                const std::streamsize fileSize = file.tellg();
                if (fileSize <= 0 || (fileSize % static_cast<std::streamsize>(sizeof(uint32_t))) != 0)
                {
                    return std::unexpected(RHIError::ValidationFailed);
                }

                std::vector<uint32_t> code(static_cast<size_t>(fileSize) / sizeof(uint32_t));
                file.seekg(0);
                if (!file.read(reinterpret_cast<char*>(code.data()), fileSize))
                {
                    return std::unexpected(RHIError::InitializationFailed);
                }

                return code;
            }

            class ShaderModuleGuard
            {
            public:
                explicit ShaderModuleGuard(VkDevice device)
                    : m_device(device)
                {
                }

                ~ShaderModuleGuard()
                {
                    for (VkShaderModule module : m_modules)
                    {
                        if (module != VK_NULL_HANDLE)
                        {
                            vkDestroyShaderModule(m_device, module, nullptr);
                        }
                    }
                }

                ShaderModuleGuard(const ShaderModuleGuard&)            = delete;
                ShaderModuleGuard& operator=(const ShaderModuleGuard&) = delete;

                Result<VkShaderModule> createModule(const ShaderStageDesc& stageDesc)
                {
                    std::vector<uint32_t> loadedCode;
                    const std::vector<uint32_t>* codePtr = &stageDesc.spirvCode;

                    if (codePtr->empty())
                    {
                        if (stageDesc.spirvPath.empty())
                        {
                            return std::unexpected(RHIError::ValidationFailed);
                        }

                        auto loaded = loadSpirvFromFile(stageDesc.spirvPath);
                        if (!loaded.has_value())
                        {
                            return std::unexpected(loaded.error());
                        }
                        loadedCode = std::move(loaded.value());
                        codePtr    = &loadedCode;
                    }

                    if (codePtr->empty())
                    {
                        return std::unexpected(RHIError::ValidationFailed);
                    }

                    const VkShaderModuleCreateInfo createInfo{
                        .sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                        .codeSize = codePtr->size() * sizeof(uint32_t),
                        .pCode    = codePtr->data(),
                    };

                    VkShaderModule module = VK_NULL_HANDLE;
                    const VkResult res    = vkCreateShaderModule(m_device, &createInfo, nullptr, &module);
                    if (res != VK_SUCCESS)
                    {
                        return std::unexpected(mapVkResult(res));
                    }

                    m_modules.push_back(module);
                    return module;
                }

            private:
                VkDevice m_device;
                std::vector<VkShaderModule> m_modules;
            };

            [[nodiscard]] std::vector<uint8_t> readCacheFileBytes(const std::filesystem::path& path)
            {
                if (path.empty())
                {
                    return {};
                }

                std::error_code ec;
                if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec))
                {
                    return {};
                }

                std::ifstream file(path, std::ios::binary | std::ios::ate);
                if (!file.is_open())
                {
                    return {};
                }

                const std::streamsize fileSize = file.tellg();
                if (fileSize <= 0)
                {
                    return {};
                }

                std::vector<uint8_t> buffer(static_cast<size_t>(fileSize));
                file.seekg(0);
                if (!file.read(reinterpret_cast<char*>(buffer.data()), fileSize))
                {
                    return {};
                }

                return buffer;
            }
        } // namespace

        AsyncPipelineManager::~AsyncPipelineManager()
        {
            shutdown();
        }

        Result<void> AsyncPipelineManager::initialize(VkDevice device, const std::filesystem::path& cacheFilePath, uint32_t workerThreads)
        {
            if (device == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            if (m_initialized)
            {
                shutdown();
            }

            m_device        = device;
            m_cacheFilePath = cacheFilePath;

            const uint32_t hwThreads     = std::thread::hardware_concurrency();
            const uint32_t defaultCount  = (hwThreads > 1u) ? (hwThreads - 1u) : 1u;
            const uint32_t resolvedCount = (workerThreads == 0u) ? defaultCount : std::max(1u, workerThreads);

            auto cacheRes = loadCacheFromDisk();
            if (!cacheRes.has_value())
            {
                m_device = VK_NULL_HANDLE;
                return cacheRes;
            }

            const std::vector<uint8_t> initialData = readCacheFileBytes(m_cacheFilePath);
            m_workerCaches.reserve(resolvedCount);
            for (uint32_t i = 0u; i < resolvedCount; ++i)
            {
                VkPipelineCacheCreateInfo cacheInfo{
                    .sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                    .initialDataSize = initialData.size(),
                    .pInitialData    = initialData.empty() ? nullptr : initialData.data(),
                };

                VkPipelineCache workerCache = VK_NULL_HANDLE;
                VkResult res                = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &workerCache);
                if (res != VK_SUCCESS && !initialData.empty())
                {
                    cacheInfo.initialDataSize = 0u;
                    cacheInfo.pInitialData    = nullptr;
                    res                       = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &workerCache);
                }

                m_workerCaches.push_back((res == VK_SUCCESS) ? workerCache : VK_NULL_HANDLE);
            }

            startWorkers(resolvedCount);
            m_initialized = true;
            return {};
        }

        void AsyncPipelineManager::shutdown()
        {
            if (!m_initialized)
            {
                return;
            }

            stopWorkers();

            {
                std::scoped_lock lock(m_entriesMutex);
                for (FuturePipelineHandle handle : m_trackedHandles)
                {
                    auto removed = m_entries.remove(handle);
                    if (removed.has_value() && removed.value() != nullptr)
                    {
                        std::scoped_lock entryLock(removed.value()->mutex);
                        removed.value()->destroyed = true;
                        if (removed.value()->result.has_value() && removed.value()->result.value() != VK_NULL_HANDLE)
                        {
                            vkDestroyPipeline(m_device, removed.value()->result.value(), nullptr);
                            removed.value()->result = std::unexpected(RHIError::InvalidHandle);
                        }
                    }
                }
                m_trackedHandles.clear();
                m_entries.clear();
            }

            if (m_pipelineCache != VK_NULL_HANDLE)
            {
                std::vector<VkPipelineCache> validWorkerCaches;
                validWorkerCaches.reserve(m_workerCaches.size());
                for (VkPipelineCache cache : m_workerCaches)
                {
                    if (cache != VK_NULL_HANDLE)
                    {
                        validWorkerCaches.push_back(cache);
                    }
                }

                if (!validWorkerCaches.empty())
                {
                    vkMergePipelineCaches(m_device, m_pipelineCache, static_cast<uint32_t>(validWorkerCaches.size()), validWorkerCaches.data());
                }

                saveCacheToDisk();
            }

            for (VkPipelineCache cache : m_workerCaches)
            {
                if (cache != VK_NULL_HANDLE)
                {
                    vkDestroyPipelineCache(m_device, cache, nullptr);
                }
            }
            m_workerCaches.clear();

            if (m_pipelineCache != VK_NULL_HANDLE)
            {
                vkDestroyPipelineCache(m_device, m_pipelineCache, nullptr);
                m_pipelineCache = VK_NULL_HANDLE;
            }

            m_device      = VK_NULL_HANDLE;
            m_initialized = false;
        }

        FuturePipelineHandle AsyncPipelineManager::compileGraphicsPipelineAsync(GraphicsPipelineDesc desc)
        {
            if (!m_initialized || m_device == VK_NULL_HANDLE)
            {
                return FuturePipelineHandle{};
            }

            auto entry = std::make_shared<PipelineEntry>();
            FuturePipelineHandle handle{};
            {
                std::scoped_lock lock(m_entriesMutex);
                handle = m_entries.insert(std::move(entry));
                m_trackedHandles.push_back(handle);
            }

            auto* entryPtr                             = m_entries.get(handle);
            std::shared_ptr<PipelineEntry> sharedEntry = (entryPtr != nullptr) ? *entryPtr : nullptr;

            enqueueTask([this, sharedEntry = std::move(sharedEntry), movedDesc = std::move(desc)](uint32_t workerIndex) mutable
                        {
                const VkPipelineCache cache = (workerIndex < m_workerCaches.size() && m_workerCaches[workerIndex] != VK_NULL_HANDLE)
                                                  ? m_workerCaches[workerIndex]
                                                  : m_pipelineCache;

                Result<VkPipeline> compiled = compileGraphicsPipelineInternal(movedDesc, cache);

                if (sharedEntry != nullptr)
                {
                    std::scoped_lock lock(sharedEntry->mutex);
                    if (sharedEntry->destroyed)
                    {
                        if (compiled.has_value() && compiled.value() != VK_NULL_HANDLE)
                        {
                            vkDestroyPipeline(m_device, compiled.value(), nullptr);
                        }
                    }
                    else
                    {
                        sharedEntry->result = std::move(compiled);
                    }
                    sharedEntry->ready = true;
                    sharedEntry->cv.notify_all();
                } });

            return handle;
        }

        FuturePipelineHandle AsyncPipelineManager::compileComputePipelineAsync(ComputePipelineDesc desc)
        {
            if (!m_initialized || m_device == VK_NULL_HANDLE)
            {
                return FuturePipelineHandle{};
            }

            auto entry = std::make_shared<PipelineEntry>();
            FuturePipelineHandle handle{};
            {
                std::scoped_lock lock(m_entriesMutex);
                handle = m_entries.insert(std::move(entry));
                m_trackedHandles.push_back(handle);
            }

            auto* entryPtr                             = m_entries.get(handle);
            std::shared_ptr<PipelineEntry> sharedEntry = (entryPtr != nullptr) ? *entryPtr : nullptr;

            enqueueTask([this, sharedEntry = std::move(sharedEntry), movedDesc = std::move(desc)](uint32_t workerIndex) mutable
                        {
                const VkPipelineCache cache = (workerIndex < m_workerCaches.size() && m_workerCaches[workerIndex] != VK_NULL_HANDLE)
                                                  ? m_workerCaches[workerIndex]
                                                  : m_pipelineCache;

                Result<VkPipeline> compiled = compileComputePipelineInternal(movedDesc, cache);

                if (sharedEntry != nullptr)
                {
                    std::scoped_lock lock(sharedEntry->mutex);
                    if (sharedEntry->destroyed)
                    {
                        if (compiled.has_value() && compiled.value() != VK_NULL_HANDLE)
                        {
                            vkDestroyPipeline(m_device, compiled.value(), nullptr);
                        }
                    }
                    else
                    {
                        sharedEntry->result = std::move(compiled);
                    }
                    sharedEntry->ready = true;
                    sharedEntry->cv.notify_all();
                } });

            return handle;
        }

        bool AsyncPipelineManager::isReady(FuturePipelineHandle handle) const
        {
            std::shared_ptr<PipelineEntry> entry;
            {
                std::scoped_lock lock(m_entriesMutex);
                const auto* found = m_entries.get(handle);
                if (found == nullptr || *found == nullptr)
                {
                    return false;
                }
                entry = *found;
            }

            std::scoped_lock entryLock(entry->mutex);
            return entry->ready;
        }

        VkPipeline AsyncPipelineManager::tryGetPipeline(FuturePipelineHandle handle, VkPipeline fallback) const
        {
            std::shared_ptr<PipelineEntry> entry;
            {
                std::scoped_lock lock(m_entriesMutex);
                const auto* found = m_entries.get(handle);
                if (found == nullptr || *found == nullptr)
                {
                    return fallback;
                }
                entry = *found;
            }

            std::scoped_lock entryLock(entry->mutex);
            if (!entry->ready || !entry->result.has_value())
            {
                return fallback;
            }

            return entry->result.value();
        }

        Result<VkPipeline> AsyncPipelineManager::resolvePipeline(FuturePipelineHandle handle)
        {
            std::shared_ptr<PipelineEntry> entry;
            {
                std::scoped_lock lock(m_entriesMutex);
                auto* found = m_entries.get(handle);
                if (found == nullptr || *found == nullptr)
                {
                    return std::unexpected(RHIError::InvalidHandle);
                }
                entry = *found;
            }

            std::unique_lock entryLock(entry->mutex);
            entry->cv.wait(entryLock, [&entry]()
                           { return entry->ready; });
            return entry->result;
        }

        void AsyncPipelineManager::destroyPipeline(FuturePipelineHandle handle)
        {
            std::shared_ptr<PipelineEntry> entry;
            {
                std::scoped_lock lock(m_entriesMutex);
                auto removed = m_entries.remove(handle);
                if (!removed.has_value() || removed.value() == nullptr)
                {
                    return;
                }
                entry = std::move(removed.value());
            }

            std::scoped_lock entryLock(entry->mutex);
            entry->destroyed = true;
            if (entry->ready && entry->result.has_value() && entry->result.value() != VK_NULL_HANDLE)
            {
                vkDestroyPipeline(m_device, entry->result.value(), nullptr);
                entry->result = std::unexpected(RHIError::InvalidHandle);
            }
        }

        uint32_t AsyncPipelineManager::getWorkerCount() const
        {
            return static_cast<uint32_t>(m_workers.size());
        }

        VkPipelineCache AsyncPipelineManager::getPipelineCache() const
        {
            return m_pipelineCache;
        }

        Result<void> AsyncPipelineManager::loadCacheFromDisk()
        {
            const std::vector<uint8_t> buffer = readCacheFileBytes(m_cacheFilePath);

            VkPipelineCacheCreateInfo cacheInfo{
                .sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                .initialDataSize = buffer.size(),
                .pInitialData    = buffer.empty() ? nullptr : buffer.data(),
            };

            VkResult res = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache);
            if (res != VK_SUCCESS && !buffer.empty())
            {
                cacheInfo.initialDataSize = 0u;
                cacheInfo.pInitialData    = nullptr;
                res                       = vkCreatePipelineCache(m_device, &cacheInfo, nullptr, &m_pipelineCache);
            }

            if (res != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(res));
            }

            return {};
        }

        void AsyncPipelineManager::saveCacheToDisk() const
        {
            if (m_pipelineCache == VK_NULL_HANDLE || m_cacheFilePath.empty())
            {
                return;
            }

            size_t cacheSize = 0u;
            if (vkGetPipelineCacheData(m_device, m_pipelineCache, &cacheSize, nullptr) != VK_SUCCESS || cacheSize == 0u)
            {
                return;
            }

            std::vector<uint8_t> cacheData(cacheSize);
            if (vkGetPipelineCacheData(m_device, m_pipelineCache, &cacheSize, cacheData.data()) != VK_SUCCESS)
            {
                return;
            }

            std::error_code ec;
            const std::filesystem::path parentDir = m_cacheFilePath.parent_path();
            if (!parentDir.empty())
            {
                std::filesystem::create_directories(parentDir, ec);
                if (ec)
                {
                    return;
                }
            }

            std::ofstream file(m_cacheFilePath, std::ios::binary | std::ios::trunc);
            if (file.is_open())
            {
                file.write(reinterpret_cast<const char*>(cacheData.data()), static_cast<std::streamsize>(cacheSize));
                file.close();
            }
        }

        void AsyncPipelineManager::startWorkers(uint32_t workerCount)
        {
            {
                std::scoped_lock lock(m_queueMutex);
                m_stopping = false;
            }

            m_workers.reserve(workerCount);
            for (uint32_t workerIndex = 0u; workerIndex < workerCount; ++workerIndex)
            {
                m_workers.emplace_back([this, workerIndex]()
                                       {
                    while (true)
                    {
                        std::move_only_function<void(uint32_t)> task;
                        {
                            std::unique_lock lock(m_queueMutex);
                            m_queueCv.wait(lock, [this]() { return m_stopping || !m_tasks.empty(); });
                            if (m_stopping && m_tasks.empty())
                            {
                                return;
                            }
                            task = std::move(m_tasks.front());
                            m_tasks.pop();
                        }
                        if (task)
                        {
                            task(workerIndex);
                        }
                    } });
            }
        }

        void AsyncPipelineManager::stopWorkers()
        {
            {
                std::scoped_lock lock(m_queueMutex);
                m_stopping = true;
            }
            m_queueCv.notify_all();
            m_workers.clear();
        }

        void AsyncPipelineManager::enqueueTask(std::move_only_function<void(uint32_t)> task)
        {
            {
                std::scoped_lock lock(m_queueMutex);
                if (m_stopping)
                {
                    return;
                }
                m_tasks.push(std::move(task));
            }
            m_queueCv.notify_one();
        }

        Result<VkPipeline> AsyncPipelineManager::compileGraphicsPipelineInternal(const GraphicsPipelineDesc& desc, VkPipelineCache cache) const
        {
            if (desc.layout == VK_NULL_HANDLE || desc.stages.empty())
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            ShaderModuleGuard moduleGuard(m_device);
            std::vector<VkPipelineShaderStageCreateInfo> shaderStages;
            std::vector<VkSpecializationInfo> specializationInfos;
            shaderStages.reserve(desc.stages.size());
            specializationInfos.reserve(desc.stages.size());

            for (const ShaderStageDesc& stageDesc : desc.stages)
            {
                auto moduleRes = moduleGuard.createModule(stageDesc);
                if (!moduleRes.has_value())
                {
                    return std::unexpected(moduleRes.error());
                }

                const VkSpecializationInfo* specPtr = nullptr;
                if (stageDesc.specialization.has_value() && !stageDesc.specialization->mapEntries.empty())
                {
                    specializationInfos.push_back(VkSpecializationInfo{
                        .mapEntryCount = static_cast<uint32_t>(stageDesc.specialization->mapEntries.size()),
                        .pMapEntries   = stageDesc.specialization->mapEntries.data(),
                        .dataSize      = stageDesc.specialization->data.size(),
                        .pData         = stageDesc.specialization->data.data(),
                    });
                    specPtr = &specializationInfos.back();
                }

                shaderStages.push_back(VkPipelineShaderStageCreateInfo{
                    .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                    .stage               = stageDesc.stage,
                    .module              = moduleRes.value(),
                    .pName               = stageDesc.entryPoint.empty() ? "main" : stageDesc.entryPoint.c_str(),
                    .pSpecializationInfo = specPtr,
                });
            }

            const VkPipelineVertexInputStateCreateInfo vertexInputInfo{
                .sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                .vertexBindingDescriptionCount   = static_cast<uint32_t>(desc.vertexBindings.size()),
                .pVertexBindingDescriptions      = desc.vertexBindings.empty() ? nullptr : desc.vertexBindings.data(),
                .vertexAttributeDescriptionCount = static_cast<uint32_t>(desc.vertexAttributes.size()),
                .pVertexAttributeDescriptions    = desc.vertexAttributes.empty() ? nullptr : desc.vertexAttributes.data(),
            };

            const VkPipelineInputAssemblyStateCreateInfo inputAssembly{
                .sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                .topology               = desc.topology,
                .primitiveRestartEnable = desc.primitiveRestartEnable,
            };

            const VkPipelineViewportStateCreateInfo viewportState{
                .sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                .viewportCount = desc.viewports.empty() ? desc.viewportCount : static_cast<uint32_t>(desc.viewports.size()),
                .pViewports    = desc.viewports.empty() ? nullptr : desc.viewports.data(),
                .scissorCount  = desc.scissors.empty() ? desc.scissorCount : static_cast<uint32_t>(desc.scissors.size()),
                .pScissors     = desc.scissors.empty() ? nullptr : desc.scissors.data(),
            };

            const VkPipelineRasterizationStateCreateInfo rasterizer{
                .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                .depthClampEnable        = desc.depthClampEnable,
                .rasterizerDiscardEnable = desc.rasterizerDiscardEnable,
                .polygonMode             = desc.polygonMode,
                .cullMode                = desc.cullMode,
                .frontFace               = desc.frontFace,
                .depthBiasEnable         = desc.depthBiasEnable,
                .depthBiasConstantFactor = desc.depthBiasConstantFactor,
                .depthBiasClamp          = desc.depthBiasClamp,
                .depthBiasSlopeFactor    = desc.depthBiasSlopeFactor,
                .lineWidth               = desc.lineWidth,
            };

            const VkPipelineMultisampleStateCreateInfo multisampling{
                .sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                .rasterizationSamples = desc.rasterizationSamples,
                .sampleShadingEnable  = desc.sampleShadingEnable,
                .minSampleShading     = desc.minSampleShading,
            };

            const VkPipelineDepthStencilStateCreateInfo depthStencil{
                .sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
                .depthTestEnable       = desc.depthTestEnable,
                .depthWriteEnable      = desc.depthWriteEnable,
                .depthCompareOp        = desc.depthCompareOp,
                .depthBoundsTestEnable = desc.depthBoundsTestEnable,
                .stencilTestEnable     = desc.stencilTestEnable,
                .front                 = desc.frontStencil,
                .back                  = desc.backStencil,
                .minDepthBounds        = desc.minDepthBounds,
                .maxDepthBounds        = desc.maxDepthBounds,
            };

            std::vector<VkPipelineColorBlendAttachmentState> defaultBlendAttachments;
            const std::vector<VkPipelineColorBlendAttachmentState>* blendAttachmentsPtr = &desc.colorBlendAttachments;
            if (blendAttachmentsPtr->empty() && !desc.colorAttachmentFormats.empty())
            {
                defaultBlendAttachments.assign(
                    desc.colorAttachmentFormats.size(),
                    VkPipelineColorBlendAttachmentState{
                        .blendEnable    = VK_FALSE,
                        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
                    });
                blendAttachmentsPtr = &defaultBlendAttachments;
            }

            const VkPipelineColorBlendStateCreateInfo colorBlending{
                .sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                .logicOpEnable   = desc.logicOpEnable,
                .logicOp         = desc.logicOp,
                .attachmentCount = static_cast<uint32_t>(blendAttachmentsPtr->size()),
                .pAttachments    = blendAttachmentsPtr->empty() ? nullptr : blendAttachmentsPtr->data(),
                .blendConstants  = {
                    desc.blendConstants[0],
                    desc.blendConstants[1],
                    desc.blendConstants[2],
                    desc.blendConstants[3],
                },
            };

            const VkPipelineDynamicStateCreateInfo dynamicState{
                .sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                .dynamicStateCount = static_cast<uint32_t>(desc.dynamicStates.size()),
                .pDynamicStates    = desc.dynamicStates.empty() ? nullptr : desc.dynamicStates.data(),
            };

            const VkPipelineRenderingCreateInfo renderingInfo{
                .sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                .viewMask                = desc.viewMask,
                .colorAttachmentCount    = static_cast<uint32_t>(desc.colorAttachmentFormats.size()),
                .pColorAttachmentFormats = desc.colorAttachmentFormats.empty() ? nullptr : desc.colorAttachmentFormats.data(),
                .depthAttachmentFormat   = desc.depthAttachmentFormat,
                .stencilAttachmentFormat = desc.stencilAttachmentFormat,
            };

            const VkGraphicsPipelineCreateInfo pipelineInfo{
                .sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                .pNext               = (desc.renderPass == VK_NULL_HANDLE) ? &renderingInfo : nullptr,
                .flags               = desc.flags,
                .stageCount          = static_cast<uint32_t>(shaderStages.size()),
                .pStages             = shaderStages.data(),
                .pVertexInputState   = &vertexInputInfo,
                .pInputAssemblyState = &inputAssembly,
                .pViewportState      = &viewportState,
                .pRasterizationState = &rasterizer,
                .pMultisampleState   = &multisampling,
                .pDepthStencilState  = &depthStencil,
                .pColorBlendState    = &colorBlending,
                .pDynamicState       = desc.dynamicStates.empty() ? nullptr : &dynamicState,
                .layout              = desc.layout,
                .renderPass          = desc.renderPass,
                .subpass             = desc.subpass,
            };

            VkPipeline pipeline = VK_NULL_HANDLE;
            const VkResult res  = vkCreateGraphicsPipelines(m_device, cache, 1u, &pipelineInfo, nullptr, &pipeline);
            if (res != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(res));
            }

            return pipeline;
        }

        Result<VkPipeline> AsyncPipelineManager::compileComputePipelineInternal(const ComputePipelineDesc& desc, VkPipelineCache cache) const
        {
            if (desc.layout == VK_NULL_HANDLE)
            {
                return std::unexpected(RHIError::ValidationFailed);
            }

            ShaderModuleGuard moduleGuard(m_device);
            auto moduleRes = moduleGuard.createModule(desc.stage);
            if (!moduleRes.has_value())
            {
                return std::unexpected(moduleRes.error());
            }

            VkSpecializationInfo specInfo{};
            const VkSpecializationInfo* specPtr = nullptr;
            if (desc.stage.specialization.has_value() && !desc.stage.specialization->mapEntries.empty())
            {
                specInfo = VkSpecializationInfo{
                    .mapEntryCount = static_cast<uint32_t>(desc.stage.specialization->mapEntries.size()),
                    .pMapEntries   = desc.stage.specialization->mapEntries.data(),
                    .dataSize      = desc.stage.specialization->data.size(),
                    .pData         = desc.stage.specialization->data.data(),
                };
                specPtr = &specInfo;
            }

            const VkPipelineShaderStageCreateInfo stageInfo{
                .sType               = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage               = desc.stage.stage,
                .module              = moduleRes.value(),
                .pName               = desc.stage.entryPoint.empty() ? "main" : desc.stage.entryPoint.c_str(),
                .pSpecializationInfo = specPtr,
            };

            const VkComputePipelineCreateInfo pipelineInfo{
                .sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                .flags  = desc.flags,
                .stage  = stageInfo,
                .layout = desc.layout,
            };

            VkPipeline pipeline = VK_NULL_HANDLE;
            const VkResult res  = vkCreateComputePipelines(m_device, cache, 1u, &pipelineInfo, nullptr, &pipeline);
            if (res != VK_SUCCESS)
            {
                return std::unexpected(mapVkResult(res));
            }

            return pipeline;
        }

    } // namespace rhi
} // namespace voxl
