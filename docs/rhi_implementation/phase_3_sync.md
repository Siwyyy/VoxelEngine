# Faza 3: Hardware Synchronization i Queue Ownership Transfers

Ten dokument to szczegółowy przewodnik (przepis) implementacji Fazy 3 architektury RHI (Render Hardware Interface). Obejmuje on użycie Timeline Semaphores (w tym na CPU) oraz przekazywanie własności zasobów między kolejkami (Queue Ownership Transfers) za pomocą `vkCmdPipelineBarrier2`. Dokument jest przygotowany z myślą o programiście wklepującym to w IDE, parametr po parametrze.

## 1. Inicjalizacja urządzenia z Timeline Semaphores

Aby korzystać z Timeline Semaphores, musimy aktywować odpowiednie rozszerzenie urządzenia i włączyć wymaganą funkcjonalność podczas tworzenia `VkDevice`. W Vulkanie 1.2+ jest to część core API. 

```cpp
// 1. Włączenie odpowiedniej właściwości - Vulkan 1.2
VkPhysicalDeviceVulkan12Features vulkan12Features{};
vulkan12Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
vulkan12Features.pNext = nullptr;
vulkan12Features.timelineSemaphore = VK_TRUE; // KLUCZOWE: włączamy timeline semaphores

// 2. Podpięcie do ogólnej struktury features
VkPhysicalDeviceFeatures2 deviceFeatures2{};
deviceFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
deviceFeatures2.pNext = &vulkan12Features; // Łańcuch pNext!

// Rozszerzenia urządzenia (wymagany swapchain, w Vulkanie <1.2 dodalibyśmy też samo rozszerzenie timeline)
std::vector<const char*> deviceExtensions = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME
};

// 3. Konfiguracja i utworzenie VkDevice
VkDeviceCreateInfo createInfo{};
createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
createInfo.pNext = &deviceFeatures2; // Przypinamy łańcuch konfiguracyjny 
createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
createInfo.ppEnabledExtensionNames = deviceExtensions.data();
// (zakładamy, że queueCreateInfos są dodane standardowo)

if (vkCreateDevice(physicalDevice, &createInfo, nullptr, &device) != VK_SUCCESS) {
    throw std::runtime_error("Nie udało się utworzyć logicznego urządzenia z włączonymi Timeline Semaphores!");
}
```

### Parametry - krok po kroku:
* **`vulkan12Features.timelineSemaphore`**: Ustawienie tej flagi na `VK_TRUE` informuje sterownik, że w potoku będziemy używać semaforów licznikowych.
* **`pNext` (w `deviceFeatures2` i `createInfo`)**: Mechanizm rozszerzający Vulkana. `createInfo` wskazuje na `deviceFeatures2`, a to z kolei wskazuje na `vulkan12Features`. Koniecznie zadbaj o łańcuch!
* **`deviceExtensions`**: Choć timeline semaphore jest od Vulkana 1.2 w rdzeniu, zawsze musisz skonfigurować Swapchain i upewnić się, że Twoja instancja/urządzenie wspierają wersję 1.2 lub wyższą.

## 2. Tworzenie i używanie Timeline Semaphore (vkWaitSemaphores na CPU)

Timeline Semaphore rozwiązuje problem zawiłej synchronizacji GPU-CPU, wprowadzając rosnącą 64-bitową zmienną zamiast binarnych stanów (signaled/unsignaled).

```cpp
// --- TWORZENIE SEMAFORA ---
// Specyfikacja typu semafora
VkSemaphoreTypeCreateInfo timelineCreateInfo{};
timelineCreateInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
timelineCreateInfo.pNext = nullptr;
timelineCreateInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE; // To tworzy z niego semafor z licznikiem
timelineCreateInfo.initialValue = 0; // Stan początkowy

// Klasyczne info dla tworzenia semafora
VkSemaphoreCreateInfo semaphoreInfo{};
semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
semaphoreInfo.pNext = &timelineCreateInfo; // Powiązanie typu

VkSemaphore timelineSemaphore;
if (vkCreateSemaphore(device, &semaphoreInfo, nullptr, &timelineSemaphore) != VK_SUCCESS) {
    throw std::runtime_error("Tworzenie Timeline Semaphore nie powiodło się!");
}

// --- OCZEKIWANIE NA CPU (Synchronizacja CPU -> GPU) ---
// Załóżmy, że puściliśmy renderowanie i GPU ma ustawić semafor na wartość 10
uint64_t waitValue = 10;

VkSemaphoreWaitInfo waitInfo{};
waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
waitInfo.pNext = nullptr;
waitInfo.flags = 0;
waitInfo.semaphoreCount = 1;
waitInfo.pSemaphores = &timelineSemaphore; // Nasz timeline semafor
waitInfo.pValues = &waitValue; // CPU poczeka aż wartość GPU dobije do 10

// Uruchomienie bariery na CPU z Timeoutem ustawionym na "Nieskończoność"
vkWaitSemaphores(device, &waitInfo, UINT64_MAX);

// --- SYGNALIZOWANIE Z CPU (Opcjonalne - dla np. odblokowania GPU z poziomu CPU) ---
VkSemaphoreSignalInfo signalInfo{};
signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO;
signalInfo.pNext = nullptr;
signalInfo.semaphore = timelineSemaphore;
signalInfo.value = 11; // Nadajemy semaforowi nową wartość z CPU!

vkSignalSemaphore(device, &signalInfo);
```

### Parametry - krok po kroku:
* **`semaphoreType`**: Tylko z `VK_SEMAPHORE_TYPE_TIMELINE` zyskujemy licznik. Dla `VK_SEMAPHORE_TYPE_BINARY` pominąłby licznik.
* **`initialValue`**: 0 to uniwersalny start. GPU zgłaszając paczkę operacji może podbić do 1, 2, 3 itd.
* **`pSemaphores` i `pValues`**: Tablice wewnątrz API. Dla jednego semafora wystarczy pobrać adres jednego uchwytu i jednej liczby na którą czekamy (`&waitValue`).
* **`UINT64_MAX`**: Bezpieczny timeout (czeka do skutku). W praktyce warto ustawiać rozsądne wartości, by wykryć Device Loss.

## 3. Przekazywanie Własności Kolejek (Queue Ownership Transfers) - vkCmdPipelineBarrier2

Gdy przesyłamy zasób stworzony w `VK_SHARING_MODE_EXCLUSIVE` między różnymi kolejkami, MUSIMY jawnie oddać go ("Release") z jednej kolejki i przyjąć ("Acquire") w drugiej. Zrobimy to przy użyciu struktur z Vulkan 1.3 `VK_KHR_synchronization2`.

```cpp
void queueOwnershipTransfer(
    VkCommandBuffer srcCmdBuffer, // Command buffer z kolejki np. Compute
    VkCommandBuffer dstCmdBuffer, // Command buffer z kolejki np. Graphics
    VkImage image, 
    uint32_t srcQueueFamilyIndex, 
    uint32_t dstQueueFamilyIndex) 
{
    // Konfiguracja samej bariery jest bliźniacza dla obu stron!
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.pNext = nullptr;
    barrier.image = image;
    
    // Aspekt, warstwy, poziomy mip - np. jeden obraz kolorowy bez mipmap
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    // Przekazywanie rodziny: Klucz operacji Release/Acquire
    barrier.srcQueueFamilyIndex = srcQueueFamilyIndex;
    barrier.dstQueueFamilyIndex = dstQueueFamilyIndex;

    // ====================================================================
    // KROK 1: RELEASE W KOLEJCE ŹRÓDŁOWEJ
    // ====================================================================
    
    // Co robiliśmy w źródle (np. Zapis Compute)
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
    
    // Co będziemy robili (Ignorowane przy Release, ale zostawiamy dla spójności)
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = VK_ACCESS_2_NONE;

    // Zmiana układu między kolejkami (np. GENERAL -> SHADER_READ_ONLY)
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDependencyInfo releaseDependency{};
    releaseDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    releaseDependency.imageMemoryBarrierCount = 1;
    releaseDependency.pImageMemoryBarriers = &barrier;

    // Dodanie bariery Release do bufora poleceń kolejki oddającej
    vkCmdPipelineBarrier2(srcCmdBuffer, &releaseDependency);

    // ====================================================================
    // KROK 2: ACQUIRE W KOLEJCE DOCELOWEJ
    // ====================================================================
    
    // W Acquire maski SRC są ignorowane
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.srcAccessMask = VK_ACCESS_2_NONE;
    
    // Co ma czekać w kolejce docelowej (np. czytanie we Fragment Shader)
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;

    // UWAGA: layouty dla operacji Acquire muszą DOKŁADNIE ODWZOROWYWAĆ layouty z Release!
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDependencyInfo acquireDependency{};
    acquireDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    acquireDependency.imageMemoryBarrierCount = 1;
    acquireDependency.pImageMemoryBarriers = &barrier;

    // Dodanie bariery Acquire do bufora poleceń kolejki przejmującej
    vkCmdPipelineBarrier2(dstCmdBuffer, &acquireDependency);
}
```

### Parametry - krok po kroku:
* **`srcQueueFamilyIndex` / `dstQueueFamilyIndex`**: Przekazanie rzeczywistych indeksów to sygnał dla Vulkana: "To nie jest zwykła bariera, to zmiana właściciela". Pamiętaj: muszą to być numery rodziny kolejek użyteczne na Twoim układzie (nie `VK_QUEUE_FAMILY_IGNORED`).
* **`barrier.oldLayout` / `newLayout`**: Kluczowy błąd początkujących: W Acquire stary layout NIE JEST tym, z czym obraz dociera! Old/New przy Acquire musi wyglądać identycznie jak Old/New z Release. Transfer layoutu dzieje się logicznie "w połowie".
* **`srcStageMask` / `srcAccessMask`** w Release: Definiują etap po stronie oddającej, by sterownik upewnił się, że wszystkie dotychczasowe operacje zakończyły modyfikacje na pamięci.
* **`dstStageMask` / `dstAccessMask`** w Acquire: Etap docelowy czeka, aż cała paczka transferu własności przesiądzie się fizycznie między pamięciami GPU lub rejestrami przed przystąpieniem do np. renderowania cieniowanego ekranu.
