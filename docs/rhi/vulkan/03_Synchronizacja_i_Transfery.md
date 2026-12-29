# Backend Vulkan 1.3: Synchronizacja i Transfery (`VulkanSync`)

**Powrót do:** [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Inicjalizacja i Urządzenie]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Moduł `VulkanSync` wraz z metodą `VulkanDevice::submitCommandLists()` realizuje synchronizację CPU↔GPU oraz GPU↔GPU w oparciu o funkcje rdzeniowe **Vulkan 1.2/1.3**: **Timeline Semaphores**, **Synchronization2 (`vkQueueSubmit2` / `vkCmdPipelineBarrier2`)**, mechanizm transferu własności zasobów między rodzinami kolejek (*Queue Family Ownership Transfer*) oraz pomocniczy uploader buforów stagingowych.

**Pliki źródłowe:**
- [VulkanSync.h](../../../src/renderer/RHI/Vulkan/VulkanSync.h), [VulkanSync.cpp](../../../src/renderer/RHI/Vulkan/VulkanSync.cpp)
- [VulkanDevice.cpp](../../../src/renderer/RHI/Vulkan/VulkanDevice.cpp) (`submitCommandLists`)

---

## 1. Semafory Timeline (`VulkanTimelineSemaphore`)

Zamiast parowania tradycyjnych `VkFence` (synchronizacja z CPU) i binarnych `VkSemaphore` (synchronizacja kolejek), silnik korzysta z 64-bitowych, monotonicznie rosnących **semaforów timeline** (`VK_SEMAPHORE_TYPE_TIMELINE`):

| Metoda | Wywołanie Vulkan | Zachowanie |
| :--- | :--- | :--- |
| `create(VkDevice, initialValue = 0u)` | `vkCreateSemaphore` z `VkSemaphoreTypeCreateInfo` (`VK_SEMAPHORE_TYPE_TIMELINE`) | Tworzy semafor z wartością początkową; ma pełną semantykę przenoszenia RAII. |
| `wait(uint64_t value, uint64_t timeoutNs = UINT64_MAX)` | `vkWaitSemaphores` | Blokuje wątek CPU, dopóki licznik semafora nie osiągnie `>= value`. Mapuje `VK_TIMEOUT` → `RHIError::Timeout`, `VK_ERROR_DEVICE_LOST` → `RHIError::DeviceLost`. |
| `signal(uint64_t value)` | `vkSignalSemaphore` | Sygnalizuje semafor bezpośrednio z poziomu CPU. |
| `getCounterValue()` | `vkGetSemaphoreCounterValue` | Zwraca `Result<uint64_t>` z bieżącą wartością licznika na GPU. |
| `destroy()` | `vkDestroySemaphore` | Zwalnia uchwyt (wywoływane także w destruktorze). |

W [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|VulkanRHI]] pojedynczy semafor `m_frameTimelineSemaphore` z monotonicznym licznikiem `m_frameTimelineValue` zastępuje zestaw płotów `inFlightFences[MAX_FRAMES_IN_FLIGHT]`.

> [!NOTE] Timeout oczekiwania w `beginFrame()`
> W bieżącej implementacji `VulkanRHI::beginFrame()` przekazuje `UINT64_MAX` jako `timeoutNs` do `waitTimelineSemaphore()`. Zastosowanie skończonego limitu (np. 5–10 s) w celu wczesnego wykrywania zawieszenia sterownika (TDR / `DeviceLost`) jest odnotowane w [[planning/Roadmap|Roadmapie]].

---

## 2. Wysyłka Komend przez `vkQueueSubmit2` (`VulkanDevice::submitCommandLists`)

Metoda `VulkanDevice::submitCommandLists(const SubmitDesc& desc)` buduje strukturę `VkSubmitInfo2` łączącą w jednej operacji semafory timeline (RHI) i binarne (WSI):

```mermaid
sequenceDiagram
    participant CPU as Renderer / VulkanRHI
    participant Swap as VulkanSwapchain (WSI)
    participant GPU as VkQueue (vkQueueSubmit2)

    CPU->>CPU: beginFrame() -> waitTimelineSemaphore(frameValues[slot])
    CPU->>Swap: acquireNextImage(slot) -> sygnał binaryWaitSem (imageAvailable)
    CPU->>CPU: RenderGraph::compile() + execute(cmdList)
    CPU->>GPU: submitCommandLists(SubmitDesc)
    Note over GPU: WAIT: waitSem (timeline, ALL_COMMANDS) + binaryWaitSem (COLOR_ATTACHMENT_OUTPUT)
    Note over GPU: EXEC: cmdLists (VkCommandBufferSubmitInfo)
    Note over GPU: SIGNAL: signalSem (timeline, ALL_COMMANDS) + binarySignalSem (renderFinished, ALL_COMMANDS)
    CPU->>Swap: present(imageIndex) -> czeka na binarySignalSem (renderFinished)
```

Szczegóły budowy `VkSubmitInfo2`:
- Każda lista komend `ICommandList*` w `desc.cmdLists` jest rzutowana przez `dynamic_cast<VulkanCommandList*>` na `VkCommandBufferSubmitInfo`.
- **Lista `waitInfos`:**
  - opcjonalny `desc.waitSem` (timeline) z wartością `desc.waitVal` i maską `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT`,
  - opcjonalny `desc.binaryWaitSem` (WSI `imageAvailable`) z `value = 0u` i maską `VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT`.
- **Lista `signalInfos`:**
  - opcjonalny `desc.signalSem` (timeline) z wartością `desc.signalVal` i maską `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT`,
  - opcjonalny `desc.binarySignalSem` (WSI `renderFinished`) z `value = 0u` i maską `VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT`.
- Wywołanie `vkQueueSubmit2(queue, 1u, &submitInfo, VK_NULL_HANDLE)` nie używa `VkFence` — zakończenie pracy klatki śledzi semafor timeline. Błąd `VK_ERROR_DEVICE_LOST` jest jawnie mapowany na `RHIError::DeviceLost`.

---

## 3. Transfer Własności Kolejek i Przejścia Layoutów (`VulkanQueueTransfer`)

Przestrzeń nazw `voxl::rhi::VulkanQueueTransfer` dostarcza gotowe narzędzia Synchronization2 do bezpiecznego przekazywania zasobów o trybie `VK_SHARING_MODE_EXCLUSIVE` pomiędzy różnymi rodzinami kolejek (np. `Transfer` → `Graphics` lub `Compute` → `Graphics`):

### Protokół Release / Acquire i automatyczny fallback
Funkcje `recordBufferRelease`, `recordBufferAcquire`, `recordImageRelease`, `recordImageAcquire` przyjmują deskryptory `BufferQueueTransferDesc` / `ImageQueueTransferDesc` i automatycznie sprawdzają warunek `isCrossQueueTransfer(srcQueueFamily, dstQueueFamily)`:

| Przypadek | Zachowanie `record*Release` (na kolejce źródłowej) | Zachowanie `record*Acquire` (na kolejce docelowej) |
| :--- | :--- | :--- |
| **Różne rodziny kolejek** (`src != dst`, obie `!= IGNORED`) | Emituje barierę Release: `srcStage`/`srcAccess` → `dstStage = STAGE_2_NONE`, `dstAccess = ACCESS_2_NONE`, z parą `srcQueueFamilyIndex` / `dstQueueFamilyIndex`. | Emituje barierę Acquire: `srcStage = STAGE_2_NONE`, `srcAccess = ACCESS_2_NONE` → `dstStage`/`dstAccess`, z tą samą parą rodzin (dla obrazu powtarzając `oldLayout` → `newLayout`). |
| **Ta sama rodzina kolejek** (np. brak dedykowanej kolejki Transfer/Compute) | Emituje pojedynczą, pełną barierę pamięci (i ewentualną zmianę layoutu obrazu) z `VK_QUEUE_FAMILY_IGNORED` (pomija barierę, gdy brak zmian i etapów). | **No-op** (natychmiastowy powrót — bariera została już wyemitowana w kroku Release). |

Dodatkowo udostępniono funkcję pomocniczą `VulkanQueueTransfer::recordImageLayoutTransition(...)`, która emituje `VkImageMemoryBarrier2` z `VK_QUEUE_FAMILY_IGNORED`, `VK_REMAINING_MIP_LEVELS` i `VK_REMAINING_ARRAY_LAYERS`.

---

## 4. Upload Buforów Stagingowych (`VulkanStagingTransfer`)

Klasa narzędziowa `VulkanStagingTransfer` oferuje dwie metody statyczne:
1. **`recordBufferUpload(cmd, stagingBuffer, srcOffset, dstBuffer, dstOffset, sizeBytes)`** — nagrywa pojedyncze `vkCmdCopyBuffer` z walidacją uchwytów (dla `sizeBytes == 0` zwraca sukces bez nagrywania komendy).
2. **`uploadBufferImmediate(device, allocator, transferQueue, transferPool, dstBuffer, dstOffset, data, sizeBytes, timelineSem, timelineCounter)`** — wykonuje kompletny, synchroniczny transfer blokujący z użyciem strażnika RAII `TransferCleanupGuard`:
   - tworzy tymczasowy bufor stagingowy VMA (`VMA_MEMORY_USAGE_AUTO_PREFER_HOST`, `HOST_ACCESS_SEQUENTIAL_WRITE_BIT | MAPPED_BIT`, `TRANSFER_SRC_BIT`),
   - kopiuje `data` (`std::memcpy`) i wywołuje `vmaFlushAllocation()`,
   - alokuje jednorazowy `VkCommandBuffer` (`ONE_TIME_SUBMIT_BIT`), nagrywa `recordBufferUpload()`,
   - wysyła go przez `vkQueueSubmit2`:
     - **wariant z `VulkanTimelineSemaphore`** — sygnalizuje `signalValue` na etapie `VK_PIPELINE_STAGE_2_COPY_BIT` i wywołuje `timelineSem->wait(signalValue)`,
     - **wariant bez semafora timeline** — tworzy tymczasowy `VkFence`, wysyła i czeka przez `vkWaitForFences(..., UINT64_MAX)`.

> [!IMPORTANT] Stan integracji z `Renderer` (Async Transfer / Async Compute)
> Mechanizmy `VulkanQueueTransfer`, `VulkanStagingTransfer`, `ICommandList::queueOwnershipTransfer()` oraz dedykowane kolejki `QueueType::Transfer` i `QueueType::Compute` w `VulkanDevice` są **zaimplementowane w warstwie RHI**, jednak obecny [[api/renderer/Renderer|Renderer]] wykonuje cały `RenderGraph` na kolejce **Graphics**, a [[api/renderer/MegaBuffer|MegaBuffer]] korzysta bezpośrednio z trwale zmapowanej pamięci `CPU_TO_GPU` (Host-Visible) zamiast `DeviceLocal` + staging po kolejce Transfer. Przeniesienie [[api/renderer/MegaBuffer|MegaBuffera]] na VRAM `GPU_ONLY` z użyciem kolejki Transfer jest jednym z głównych zadań rozwojowych w [[planning/Roadmap|Roadmapie]].

---

## Zobacz również

- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[rhi/vulkan/02_Swapchain_i_WSI|Backend Vulkan: Swapchain i WSI]]
- [[rhi/03_RenderGraph_i_Aliasing|RenderGraph i Aliasing Pamięci]]
- [[rhi/vulkan/04_Komendy_i_Bindless|Backend Vulkan: Komendy i Bindless]]
