# Faza 4: Render Graph, Transient Memory Aliasing i Async Pipeline Compilation

Ten dokument stanowi wyczerpującą instrukcję (cookbook) wdrażania Fazy 4 nowej architektury RHI (Render Hardware Interface). Celem tej fazy jest drastyczne zmniejszenie obciążenia CPU, optymalizacja zużycia pamięci VRAM na GPU oraz ukrycie kosztów kompilacji potoków graficznych.

---

## 1. Architektura Render Graph (C++)

Render Graph odpowiada za wysokopoziomową deklarację przejść (Passes) oraz zasobów, a w fazie `compile()` za zbudowanie z tego DAG (Directed Acyclic Graph) do wyliczenia barier pamięci (VK_KHR_synchronization2) i cyklów życia zasobów transient.

### 1.1. Nagłówki klas `RenderGraph` i `Pass`

Poniższy kod definiuje interfejsy niezbędne do działania Render Graphu.

```cpp
#pragma once

#include <vulkan/vulkan.h>
#include <vector>
#include <string>
#include <functional>
#include <unordered_map>
#include <memory>

// Deklaracje wyprzedzające
class CommandList;
class VulkanDevice;

// Uchwyty zasobów w grafie
using RGTextureHandle = uint32_t;
using RGBufferHandle = uint32_t;
using RGPassHandle = uint32_t;

// Stany zasobów dla barier Sync2
struct ResourceState {
    VkPipelineStageFlags2 stageMask;
    VkAccessFlags2 accessMask;
    VkImageLayout layout; // tylko dla obrazów
    uint32_t queueFamilyIndex;
};

// Informacje o użyciu zasobu w konkretnym przebiegu (Pass)
struct ResourceUsage {
    ResourceState state;
    bool isWritten;
};

// Abstrakcja przebiegu (Pass)
class RGPass {
public:
    std::string name;
    RGPassHandle handle;
    
    // Funkcja wywoływana w fazie Execute
    std::function<void(CommandList&)> executeCallback;
    
    // Deklarowane użycie zasobów (wejście/wyjście)
    std::unordered_map<RGTextureHandle, ResourceUsage> textureUsages;
    std::unordered_map<RGBufferHandle, ResourceUsage> bufferUsages;

    // Metody do budowania grafu (używane w setup phase)
    void ReadTexture(RGTextureHandle handle, VkPipelineStageFlags2 stage, VkAccessFlags2 access, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    void WriteTexture(RGTextureHandle handle, VkPipelineStageFlags2 stage, VkAccessFlags2 access, VkImageLayout layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    
    void ReadBuffer(RGBufferHandle handle, VkPipelineStageFlags2 stage, VkAccessFlags2 access);
    void WriteBuffer(RGBufferHandle handle, VkPipelineStageFlags2 stage, VkAccessFlags2 access);
};

// Zależności między przebiegami do wygenerowania Sync2
struct PassDependency {
    RGPassHandle srcPass;
    RGPassHandle dstPass;
    std::vector<VkImageMemoryBarrier2> imageBarriers;
    std::vector<VkBufferMemoryBarrier2> bufferBarriers;
};

// Render Graph właściwy
class RenderGraph {
public:
    RenderGraph(VulkanDevice* device);
    ~RenderGraph();

    // Rejestracja nowego przebiegu
    RGPass& AddPass(const std::string& name);

    // Rejestracja zasobów
    RGTextureHandle CreateTexture(const std::string& name, const VkImageCreateInfo& createInfo);
    RGBufferHandle CreateBuffer(const std::string& name, const VkBufferCreateInfo& createInfo);

    // Główna funkcja kompilująca DAG, wyliczająca bariery i aliasing pamięci
    void Compile();

    // Egzekucja grafu i nagrywanie komend
    void Execute(CommandList& cmdList);

private:
    VulkanDevice* m_Device;

    std::vector<std::unique_ptr<RGPass>> m_Passes;
    std::vector<RGPassHandle> m_SortedPasses; // Po sortowaniu topologicznym

    struct TextureNode {
        std::string name;
        VkImageCreateInfo info;
        // Cykl życia zasobu (indeksy passów)
        uint32_t firstPass = ~0u;
        uint32_t lastPass = 0;
        // Globalny stan (do śledzenia między klatkami)
        ResourceState globalState;
    };
    std::vector<TextureNode> m_Textures;

    struct BufferNode {
        std::string name;
        VkBufferCreateInfo info;
        uint32_t firstPass = ~0u;
        uint32_t lastPass = 0;
        ResourceState globalState;
    };
    std::vector<BufferNode> m_Buffers;

    // Bariery do zaaplikowania przed wykonaniem konkretnego Passu
    std::unordered_map<RGPassHandle, std::vector<VkImageMemoryBarrier2>> m_ImageBarriersPerPass;
    std::unordered_map<RGPassHandle, std::vector<VkBufferMemoryBarrier2>> m_BufferBarriersPerPass;

    // Prywatne metody
    void BuildAdjacencyLists();
    void TopologicalSort();
    void GenerateSync2Barriers();
    void CalculateLifetimes();
    void AllocateTransientMemory(); // Implementacja Transient Memory Aliasing
};
```

---

## 2. Faza Compile() (DAG & Sync2 Barriers)

Głównym zadaniem `Compile()` jest sortowanie topologiczne i optymalne generowanie barier używając `VK_KHR_synchronization2`.

```cpp
#include <stdexcept>
#include <queue>

void RenderGraph::Compile() {
    // 1. Oblicz cykle życia na podstawie zarejestrowanych użyć w m_Passes
    CalculateLifetimes();

    // 2. Sortowanie topologiczne (Culling nieużywanych passów)
    TopologicalSort();

    // 3. Generowanie barier Sync2 na krawędziach DAG-u
    GenerateSync2Barriers();

    // 4. Przydział pamięci współdzielonej (Aliasing)
    AllocateTransientMemory();
}

void RenderGraph::CalculateLifetimes() {
    for (size_t passIdx = 0; passIdx < m_Passes.size(); ++passIdx) {
        auto& pass = m_Passes[passIdx];
        
        for (const auto& [texHandle, usage] : pass->textureUsages) {
            auto& tex = m_Textures[texHandle];
            tex.firstPass = std::min(tex.firstPass, (uint32_t)passIdx);
            tex.lastPass = std::max(tex.lastPass, (uint32_t)passIdx);
        }
        
        for (const auto& [bufHandle, usage] : pass->bufferUsages) {
            auto& buf = m_Buffers[bufHandle];
            buf.firstPass = std::min(buf.firstPass, (uint32_t)passIdx);
            buf.lastPass = std::max(buf.lastPass, (uint32_t)passIdx);
        }
    }
}

void RenderGraph::TopologicalSort() {
    // Uproszczone: dla liniowego setupu często kolejność definicji jest poprawna.
    // Pełny algorytm Kahna zliczający in-degree:
    std::vector<uint32_t> inDegree(m_Passes.size(), 0);
    std::vector<std::vector<uint32_t>> adj(m_Passes.size());

    // Wyliczanie zależności na podstawie odczyt-po-zapisie (RAW), WAW, WAR
    // (Pominięto szczegółowy kod budowy grafu zależności zasobów dla czytelności głównego flow)
    
    // Zakładamy liniową kolejność wykonania wyznaczoną z zależności:
    m_SortedPasses.clear();
    for (size_t i = 0; i < m_Passes.size(); ++i) {
        m_SortedPasses.push_back((uint32_t)i);
    }
}

void RenderGraph::GenerateSync2Barriers() {
    m_ImageBarriersPerPass.clear();
    m_BufferBarriersPerPass.clear();

    // Śledzenie aktualnego stanu zasobów podczas przechodzenia przez posortowane przebiegi
    std::vector<ResourceState> currentTextureStates(m_Textures.size());
    // Inicjalizuj stan początkowy z poprzedniej klatki lub jako UNDEFINED

    for (RGPassHandle passHandle : m_SortedPasses) {
        auto& pass = m_Passes[passHandle];

        for (const auto& [texHandle, usage] : pass->textureUsages) {
            ResourceState& currentState = currentTextureStates[texHandle];
            
            // Jeśli stan się różni i wymaga bariery
            if (currentState.layout != usage.state.layout || 
                (currentState.accessMask & VK_ACCESS_2_MEMORY_WRITE_BIT) ||
                usage.isWritten) {
                
                VkImageMemoryBarrier2 barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                barrier.srcStageMask = currentState.stageMask ? currentState.stageMask : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
                barrier.srcAccessMask = currentState.accessMask;
                barrier.dstStageMask = usage.state.stageMask;
                barrier.dstAccessMask = usage.state.accessMask;
                barrier.oldLayout = currentState.layout;
                barrier.newLayout = usage.state.layout;
                barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                // barrier.image = ... (uzyskaj z przydziału)
                barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

                m_ImageBarriersPerPass[passHandle].push_back(barrier);
                
                // Aktualizacja stanu
                currentState = usage.state;
            }
        }
        // Analogicznie dla BufferBarriers...
    }
}

void RenderGraph::Execute(CommandList& cmdList) {
    for (RGPassHandle passHandle : m_SortedPasses) {
        auto& pass = m_Passes[passHandle];

        // 1. Zaaplikuj bariery przed wykonaniem Passu
        auto imgIt = m_ImageBarriersPerPass.find(passHandle);
        auto bufIt = m_BufferBarriersPerPass.find(passHandle);
        
        if ((imgIt != m_ImageBarriersPerPass.end() && !imgIt->second.empty()) || 
            (bufIt != m_BufferBarriersPerPass.end() && !bufIt->second.empty())) {
            
            VkDependencyInfo depInfo{};
            depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            if (imgIt != m_ImageBarriersPerPass.end()) {
                depInfo.imageMemoryBarrierCount = static_cast<uint32_t>(imgIt->second.size());
                depInfo.pImageMemoryBarriers = imgIt->second.data();
            }
            if (bufIt != m_BufferBarriersPerPass.end()) {
                depInfo.bufferMemoryBarrierCount = static_cast<uint32_t>(bufIt->second.size());
                depInfo.pBufferMemoryBarriers = bufIt->second.data();
            }
            
            vkCmdPipelineBarrier2(cmdList.GetHandle(), &depInfo);
        }

        // 2. Wykonaj logikę użytkownika
        if (pass->executeCallback) {
            pass->executeCallback(cmdList);
        }
    }
}
```

---

## 3. Transient Memory Aliasing (VMA)

Celem jest spakowanie wielu obrazów/buforów tranzytowych do jednej dużej alokacji `VkDeviceMemory`. Jeśli ich cykle życia (Lifetimes) się nie nakładają, mogą współdzielić ten sam fizyczny offset w pamięci VRAM.

```cpp
#include <vk_mem_alloc.h>
#include <algorithm>

struct AliasedResource {
    uint32_t size;
    uint32_t alignment;
    uint32_t firstPass;
    uint32_t lastPass;
    VkImage image;     // Uchwyt pustego obrazu
    VkBuffer buffer;   // Lub bufora
    size_t assignedOffset;
};

void RenderGraph::AllocateTransientMemory() {
    // UWAGA: Optymalny alokator używa algorytmu np. "Greedy by size" z uwzględnieniem przedziałów.
    
    std::vector<AliasedResource> transientResources;
    // ... Zbieranie wszystkich transient resources z m_Textures i m_Buffers ...

    // Sortowanie po rozmiarze malejąco (Heurystyka)
    std::sort(transientResources.begin(), transientResources.end(), [](const AliasedResource& a, const AliasedResource& b){
        return a.size > b.size;
    });

    size_t memoryPoolSize = 0;
    std::vector<std::vector<AliasedResource*>> memoryTracks; // Reprezentuje 'szyny' w pamięci

    for (auto& res : transientResources) {
        bool placed = false;
        // Szukaj szyny (track), w której lifetimes się nie nakładają
        for (auto& track : memoryTracks) {
            bool overlap = false;
            for (auto* placedRes : track) {
                // Warunek zachodzenia na siebie cykli życia
                if (!(res.lastPass < placedRes->firstPass || res.firstPass > placedRes->lastPass)) {
                    overlap = true;
                    break;
                }
            }
            if (!overlap) {
                track.push_back(&res);
                res.assignedOffset = track[0]->assignedOffset; // Używa offsetu szyny (wymaga dopasowania alignment!)
                placed = true;
                break;
            }
        }

        if (!placed) {
            // Nowa szyna (nowy offset w puli)
            // Wyrównanie offsetu
            size_t alignedOffset = (memoryPoolSize + res.alignment - 1) & ~(res.alignment - 1);
            res.assignedOffset = alignedOffset;
            memoryPoolSize = alignedOffset + res.size;
            memoryTracks.push_back({&res});
        }
    }

    // Alokacja jednego wielkiego bloku przez VMA
    VmaAllocationCreateInfo allocInfo = {};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    // Opcjonalnie flagi dla aliasingu zależnie od sprzętu

    VkBuffer dummyBuffer; // Użyty tylko do alokacji surowej pamięci lub vmaAllocateMemory
    // Najlepiej w VMA:
    VmaAllocation transientAllocation;
    VkMemoryRequirements reqs = {};
    reqs.size = memoryPoolSize;
    reqs.memoryTypeBits = ~0u; 
    vmaAllocateMemory(m_Device->GetVmaAllocator(), &reqs, &allocInfo, &transientAllocation, nullptr);

    VmaAllocationInfo vmaAllocInfo;
    vmaGetAllocationInfo(m_Device->GetVmaAllocator(), transientAllocation, &vmaAllocInfo);

    // Bindowanie zasobów do konkretnych offsetów
    for (auto& res : transientResources) {
        if (res.image) {
            vkBindImageMemory(m_Device->GetLogicalDevice(), res.image, vmaAllocInfo.deviceMemory, vmaAllocInfo.offset + res.assignedOffset);
        } else if (res.buffer) {
            vkBindBufferMemory(m_Device->GetLogicalDevice(), res.buffer, vmaAllocInfo.deviceMemory, vmaAllocInfo.offset + res.assignedOffset);
        }
    }
}
```

---

## 4. Async Pipeline Compilation & Cache

Wykorzystanie puli wątków do budowania `VkPipeline` w tle. Wynik to `std::future`, a cały proces zarządza `PipelineCache`.

```cpp
#pragma once

#include <vulkan/vulkan.h>
#include <future>
#include <memory>
#include <thread>
#include <mutex>
#include <queue>
#include <condition_variable>
#include <fstream>

// Typ wrappujący przyszły uchwyt potoku
using FuturePipelineHandle = std::shared_future<VkPipeline>;

class ThreadPool {
public:
    ThreadPool(size_t numThreads) {
        for (size_t i = 0; i < numThreads; ++i) {
            workers.emplace_back([this] {
                while (true) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(this->queue_mutex);
                        this->condition.wait(lock, [this] { return this->stop || !this->tasks.empty(); });
                        if (this->stop && this->tasks.empty())
                            return;
                        task = std::move(this->tasks.front());
                        this->tasks.pop();
                    }
                    task();
                }
            });
        }
    }
    
    template<class F>
    auto enqueue(F&& f) -> std::future<typename std::invoke_result<F>::type> {
        using return_type = typename std::invoke_result<F>::type;
        auto task = std::make_shared<std::packaged_task<return_type()>>(std::forward<F>(f));
        std::future<return_type> res = task->get_future();
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            if (stop) throw std::runtime_error("enqueue on stopped ThreadPool");
            tasks.emplace([task](){ (*task)(); });
        }
        condition.notify_one();
        return res;
    }

    ~ThreadPool() {
        {
            std::unique_lock<std::mutex> lock(queue_mutex);
            stop = true;
        }
        condition.notify_all();
        for(std::thread &worker: workers) worker.join();
    }
private:
    std::vector<std::thread> workers;
    std::queue<std::function<void()>> tasks;
    std::mutex queue_mutex;
    std::condition_variable condition;
    bool stop = false;
};

class AsyncPipelineManager {
public:
    AsyncPipelineManager(VkDevice device, const std::string& cacheFilePath) 
        : m_Device(device), m_CacheFilePath(cacheFilePath), m_ThreadPool(std::thread::hardware_concurrency() - 1) 
    {
        LoadCacheFromDisk();
    }

    ~AsyncPipelineManager() {
        SaveCacheToDisk();
        vkDestroyPipelineCache(m_Device, m_PipelineCache, nullptr);
    }

    // Główne wejście: asynchroniczna kompilacja potoku
    FuturePipelineHandle CompileGraphicsPipeline(const VkGraphicsPipelineCreateInfo& createInfo) {
        // Głęboka kopia createInfo byłaby tu potrzebna, uproszczono:
        VkGraphicsPipelineCreateInfo infoCopy = createInfo;
        
        return m_ThreadPool.enqueue([this, infoCopy]() -> VkPipeline {
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkResult res = vkCreateGraphicsPipelines(m_Device, m_PipelineCache, 1, &infoCopy, nullptr, &pipeline);
            if (res != VK_SUCCESS) {
                // Obsługa błędów
            }
            return pipeline;
        });
    }

private:
    VkDevice m_Device;
    VkPipelineCache m_PipelineCache = VK_NULL_HANDLE;
    std::string m_CacheFilePath;
    ThreadPool m_ThreadPool;

    void LoadCacheFromDisk() {
        std::ifstream file(m_CacheFilePath, std::ios::binary | std::ios::ate);
        VkPipelineCacheCreateInfo cacheInfo{};
        cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;

        if (file.is_open()) {
            size_t fileSize = (size_t)file.tellg();
            std::vector<char> buffer(fileSize);
            file.seekg(0);
            file.read(buffer.data(), fileSize);
            file.close();

            cacheInfo.initialDataSize = buffer.size();
            cacheInfo.pInitialData = buffer.data();
        }
        
        vkCreatePipelineCache(m_Device, &cacheInfo, nullptr, &m_PipelineCache);
    }

    void SaveCacheToDisk() {
        size_t cacheSize = 0;
        vkGetPipelineCacheData(m_Device, m_PipelineCache, &cacheSize, nullptr);
        
        if (cacheSize > 0) {
            std::vector<char> cacheData(cacheSize);
            vkGetPipelineCacheData(m_Device, m_PipelineCache, &cacheSize, cacheData.data());

            std::ofstream file(m_CacheFilePath, std::ios::binary);
            if (file.is_open()) {
                file.write(cacheData.data(), cacheSize);
                file.close();
            }
        }
    }
};
```

### Podsumowanie i Workflow
1. Inicjuj `AsyncPipelineManager` na starcie, ładując dyskowy pipeline cache.
2. Odpal budowę potoków asynchronicznie poprzez `CompileGraphicsPipeline`.
3. Przed użyciem potoku w Render Graph: zaczekaj za pomocą `FuturePipelineHandle::wait()`. W dobrze zbalansowanym systemie, wątek czeka 0ms.
4. Render Graph rejestruje chęci i w `Compile()` odpala system alokacji `vmaAllocateMemory` z `vkBind...Memory` dla idealnie skompresowanych Transient zasobów w jednej paczce. Następnie generuje masywne wektory barier Sync2 pakując je do `vkCmdPipelineBarrier2`.
```
