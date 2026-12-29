# Backend Vulkan 1.3: Swapchain i WSI (`VulkanSwapchain`)

**Powrót do:** [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Inicjalizacja i Urządzenie]] | [[architecture/Renderowanie_i_RHI|Renderowanie i RHI]]

Klasa `voxl::rhi::VulkanSwapchain` hermetyzuje integrację z systemem okienkowym (**WSI** — *Window System Integration*) przez GLFW i rozszerzenie `VK_KHR_swapchain`. Zarządza powierzchnią `VkSurfaceKHR`, kolejką obrazów prezentacji, ich widokami `VkImageView`, rejestracją backbufferów jako zewnętrznych uchwytów RHI `TextureHandle`, obsługą stanu okluzji/minimalizacji oraz binarnymi semaforami synchronizacji WSI.

**Pliki źródłowe:**
- [VulkanSwapchain.h](../../../src/renderer/RHI/Vulkan/VulkanSwapchain.h)
- [VulkanSwapchain.cpp](../../../src/renderer/RHI/Vulkan/VulkanSwapchain.cpp)

---

## 1. Tworzenie i Konfiguracja Parametrów Swapchaina

Podczas `VulkanSwapchain::create(VulkanDevice* device, GLFWwindow* window, VkSurfaceKHR existingSurface)`:
1. Jeśli przekazano `existingSurface` (utworzoną wcześniej w `VulkanRHI::init()`), swapchain przejmuje jej własność (`m_ownsSurface = true`); w przeciwnym razie tworzy nową przez `glfwCreateWindowSurface()`.
2. Odczytuje rozmiar bufora ramki (`glfwGetFramebufferSize()`). Jeśli którakolwiek ze współrzędnych wynosi `<= 0` (np. okno uruchomione jako zminimalizowane), ustawia flagę **`m_isOccluded = true`** i wraca bez błędu, odraczając utworzenie `VkSwapchainKHR` do momentu `resize()`.
3. Odpytuje możliwości powierzchni (`querySupport()`: `capabilities`, `formats`, `presentModes`) i dobiera konfigurację:

| Parametr | Strategia wyboru w `VulkanSwapchain` |
| :--- | :--- |
| **Format powierzchni** (`chooseSurfaceFormat`) | Preferowany: `VK_FORMAT_B8G8R8A8_SRGB` + `VK_COLOR_SPACE_SRGB_NONLINEAR_KHR`; fallback: `availableFormats[0]`. |
| **Tryb prezentacji** (`choosePresentMode`) | Preferowany: `VK_PRESENT_MODE_MAILBOX_KHR` (potrójne buforowanie bez rozrywania obrazu i niskie opóźnienia); fallback: `VK_PRESENT_MODE_FIFO_KHR` (gwarantowany przez specyfikację Vulkana). |
| **Rozmiar** (`chooseExtent`) | Jeśli `capabilities.currentExtent.width != UINT32_MAX` — zwraca `currentExtent`; w przeciwnym razie przycina (`std::clamp`) żądany wymiar (lub rozmiar z GLFW) do `[minImageExtent, maxImageExtent]`. |
| **Liczba obrazów** (`minImageCount`) | `capabilities.minImageCount + 1`, przycięta do `maxImageCount` (gdy `maxImageCount > 0`). |
| **Flagi użycia** (`imageUsage`) | `VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT` (umożliwia zarówno renderowanie w `HDRPostProcessAndImGui` przez Dynamic Rendering, jak i ewentualny blit/kopię). |
| **Tryb współdzielenia** (`imageSharingMode`) | `VK_SHARING_MODE_CONCURRENT` z tablicą `{graphicsFamily, presentFamily}`, gdy kolejki się różnią; `VK_SHARING_MODE_EXCLUSIVE`, gdy są tożsame. |
| **Pozostałe** | `imageArrayLayers = 1`, `compositeAlpha = OPAQUE`, `clipped = VK_TRUE`, `preTransform = currentTransform`. |

---

## 2. Rejestracja Zewnętrznych `TextureHandle`

Dla każdego obrazu `VkImage` pobranego przez `vkGetSwapchainImagesKHR()`:
1. Tworzony jest 2D `VkImageView` z mapowaniem tożsamościowym kanałów (`VK_COMPONENT_SWIZZLE_IDENTITY`) i zakresem `VK_IMAGE_ASPECT_COLOR_BIT`, `levelCount = 1`, `layerCount = 1`.
2. Obraz i widok są rejestrowane w `VulkanDevice` poprzez `m_rhiDevice->registerExternalTexture(image, view, format, width, height)`, co zwraca standardowy uchwyt `TextureHandle` oznaczony flagą `isExternal = true`.
3. Dzięki temu [[rhi/03_RenderGraph_i_Aliasing|RenderGraph]] może importować aktualny backbuffer identycznie jak każdą inną teksturę RHI (`importTexture("SwapchainBackbuffer", swapchainTexHandle, ...)`), a `VulkanDevice::destroyTexture()` nigdy omyłkowo nie zniszczy obrazu należącego do WSI.

Przy przebudowie lub niszczeniu swapchaina (`destroySwapchainImageResources()`) wszystkie uchwyty są wyrejestrowywane przez `unregisterExternalTexture()`, a widoki niszczone przez `vkDestroyImageView()`.

---

## 3. Obsługa `Occluded`, Przebudowy (`resize`) i Statusów WSI

```mermaid
stateDiagram-v2
    [*] --> Active : create() (width > 0, height > 0)
    [*] --> Occluded : create() (width == 0 lub height == 0)

    Active --> Active : acquireNextImage() / present() -> Optimal
    Active --> Recreating : Suboptimal lub OutOfDate lub zmiana rozmiaru
    Active --> Occluded : resize(0, 0) (minimalizacja okna)

    Occluded --> Occluded : acquireNextImage() -> SwapchainStatus::Occluded
    Occluded --> Recreating : resize(w > 0, h > 0) (przywrócenie okna)

    Recreating --> Active : createSwapchainResources(oldSwapchain) + nowe semafory
```

### Przebudowa z `oldSwapchain` (`resize(width, height)`)
1. Gdy `width == 0u || height == 0u`, metoda ustawia `m_isOccluded = true` i zwraca sukces bez niszczenia powierzchni — pętla główna silnika pauzuje renderowanie (w [[api/core/VoxelEngine|VoxelEngine]] pauzując klatki i resetując zegar [[api/core/Time|Time]] po powrocie).
2. Dla niezerowych wymiarów:
   - wywołuje `vkDeviceWaitIdle(m_device)`,
   - zachowuje dotychczasowy uchwyt `oldSwapchain = m_swapchain` i niszczy stare `VkImageView` + wyrejestrowuje `TextureHandle`,
   - przekazuje `oldSwapchain` do `vkCreateSwapchainKHR()` (pozwala sterownikowi bezpiecznie poddać recyklingowi zasoby pamięci prezentacji),
   - niszczy `oldSwapchain` przez `vkDestroySwapchainKHR()`,
   - odtwarza wszystkie binarne semafory synchronizacji (`destroySyncObjects()` → `createSyncObjects()`), co gwarantuje czysty stan sygnalizacji po przebudowie,
   - zeruje `m_isOccluded = false`.

> [!NOTE] Konfiguracja okna GLFW
> Mechanizm `VulkanSwapchain::resize()` oraz `Renderer::onResize()` są w pełni zaimplementowane po stronie RHI i Renderera. W bieżącej wersji [[api/core/Window|Window]] flaga `GLFW_RESIZABLE` jest ustawiona na `GLFW_FALSE`, więc `resize()` aktywuje się przede wszystkim przy zmianach stanu okna/ekranu i minimalizacji (odblokowanie interaktywnego resize jest opisane w [[planning/Roadmap|Roadmapie]]).

### Mapowanie wyników `vkAcquireNextImageKHR` i `vkQueuePresentKHR`

| Wynik Vulkan | Zwracany `SwapchainStatus` |
| :--- | :--- |
| `VK_SUCCESS` | Sukces (`imageIndex` / `void`) |
| `VK_SUBOPTIMAL_KHR` | `std::unexpected(SwapchainStatus::Suboptimal)` |
| `VK_ERROR_OUT_OF_DATE_KHR` | `std::unexpected(SwapchainStatus::OutOfDate)` |
| `VK_ERROR_SURFACE_LOST_KHR` | `std::unexpected(SwapchainStatus::SurfaceLost)` |
| `m_isOccluded \|\| m_swapchain == VK_NULL_HANDLE` | `std::unexpected(SwapchainStatus::Occluded)` |
| Inny błąd / zły indeks | `std::unexpected(SwapchainStatus::Error)` |

---

## 4. Binarne Semafory WSI (`imageAvailable` i `renderFinished`)

Specyfikacja WSI Vulkana wymaga **binarnych** semaforów dla `vkAcquireNextImageKHR` oraz `vkQueuePresentKHR` (semafory timeline nie są wspierane bezpośrednio przez WSI). `VulkanSwapchain` utrzymuje dwie oddzielne tablice semaforów:

1. **`m_imageAvailableSemaphores`** — rozmiar **`kMaxFramesInFlight = 2`**, indeksowany przez `frameIndex % size()`:
   - sygnalizowany przez `vkAcquireNextImageKHR(..., acquireSem, ...)`,
   - przekazywany jako `SubmitDesc::binaryWaitSem` do [[rhi/vulkan/03_Synchronizacja_i_Transfery|vkQueueSubmit2]] (z maską etapu `VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT`).
2. **`m_renderFinishedSemaphores`** — rozmiar **`m_images.size()`** (jeden semafor na każdy obraz swapchaina!), indeksowany przez `imageIndex`:
   - przekazywany jako `SubmitDesc::binarySignalSem` do `vkQueueSubmit2`,
   - oczekiwany przez `vkQueuePresentKHR()` w `present(imageIndex)`.

> [!TIP] Dlaczego `renderFinished` jest indeksowany per-image, a nie per-frame?
> Ponieważ swapchain może mieć np. 3 obrazy przy 2 klatkach w locie (`MAILBOX`). Indeksowanie `m_renderFinishedSemaphores[imageIndex]` zapobiega błędowi walidacji, w którym kolejna klatka nadpisałaby semafor sygnalizacji nadal używany przez silnik prezentacji dla innego obrazu w kolejce.

---

## Zobacz również

- [[rhi/vulkan/01_Inicjalizacja_i_Urzadzenie|Backend Vulkan: Inicjalizacja i Urządzenie]]
- [[rhi/vulkan/03_Synchronizacja_i_Transfery|Backend Vulkan: Synchronizacja i Transfery]]
- [[api/core/Window|API: Window]]
- [[api/renderer/Renderer|API: Renderer]]
