# Klasa FileSystem

Klasa **`voxl::FileSystem`** to statyczna klasa narzędziowa zapewniająca wieloplatformowe wyznaczanie katalogu pliku wykonywalnego oraz bezpieczny binarny odczyt zasobów (przede wszystkim skompilowanych shaderów SPIR-V) z nowoczesną obsługą błędów C++23 opartą o **`std::expected`**.

Definicja klasy znajduje się w pliku [FileSystem.h](../../../src/utils/FileSystem.h), a jej implementacja w [FileSystem.cpp](../../../src/utils/FileSystem.cpp).

---

## 🏗️ Definicja Klasy (`FileSystem.h`)

```cpp
namespace voxl
{
    class FileSystem
    {
    public:
        [[nodiscard]] static std::filesystem::path getExecutableDir();
        [[nodiscard]] static std::expected<std::vector<char>, std::string> readFile(const std::string& relativePath);
    };
}
```

---

## 🔑 Kluczowe Metody i Ich Rola

### 1. `static std::filesystem::path getExecutableDir()`
Zwraca katalog nadrzędny uruchomionego pliku binarnego, uniezależniając wczytywanie zasobów od bieżącego katalogu roboczego (`cwd`):
- **Windows (`#ifdef _WIN32`)**: używa `GetModuleFileNameW(nullptr, path.data(), path.size())` na buforze `std::array<wchar_t, MAX_PATH>` i zwraca `.parent_path()`.
- **Unix / Linux (`#else`)**: rozwiązuje dowiązanie symboliczne `std::filesystem::canonical("/proc/self/exe").parent_path()`.

### 2. `static std::expected<std::vector<char>, std::string> readFile(const std::string& relativePath)`
Łączy katalog pliku wykonywalnego ze ścieżką względną (`getExecutableDir() / relativePath`) i otwiera plik binarnie na końcu strumienia (`std::ios::ate | std::ios::binary`):
- Jeśli pliku nie uda się otworzyć, zwraca `std::unexpected(std::format("Failed to open file: {}", fullPath.string()))` — bez rzucania wyjątków.
- W przeciwnym razie pobiera rozmiar przez `file.tellg()`, alokuje `std::vector<char>(fileSize)`, cofa wskaźnik na początek (`file.seekg(0)`), wczytuje pełną zawartość i zwraca bufor.

> [!TIP]
> Zastosowanie `std::expected<std::vector<char>, std::string>` pozwala warstwie renderera (np. [[api/renderer/passes/VoxelGIPass|VoxelGIPass]]) elegancko propagować błędy braku skompilowanego shadera `.spv` bez przerywania działania całego silnika — gdy shadery RT są niedostępne, pass może po prostu zostać wyłączony.

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/renderer/passes/VoxelGIPass|VoxelGIPass]]** — używa `FileSystem::readFile(...)` do wczytywania binarnych modułów SPIR-V potoku Ray Tracing (`voxel_gi.rgen.spv`, `voxel_gi.rmiss.spv`, `voxel_gi.rchit.spv`).
- **[[api/renderer/Shaders|Shadery i Vertex]]** — opis wszystkich plików `.spv` kopiowanych obok pliku wykonywalnego w trakcie budowania CMake.
- **[[architecture/Architektura_Ogolna|Architektura Ogólna]]** — przegląd modułu narzędziowego `src/utils/`.
