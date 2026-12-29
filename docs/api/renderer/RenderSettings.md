# Moduł RenderSettings

Nagłówek **`RenderSettings.h`** (header-only) definiuje centralną strukturę konfiguracji wizualnej silnika (`RenderSettings`), fizycznie zbalansowany model atmosfery i cyklu dnia/nocy (`AtmosphereParams` + `computeAtmosphereParams()`) oraz 208-bajtowy bufor jednolity **`SceneLightingUBO`** przekazywany bezpośrednio do shaderów sceny i nieba.

* **Nagłówek:** [RenderSettings.h](../../../src/renderer/RenderSettings.h)
* **Konsumenci:** [[api/renderer/Renderer|Renderer]], [[api/renderer/passes/VoxelGIPass|VoxelGIPass]], [[api/renderer/passes/PostProcessPass|PostProcessPass]], [[api/core/VoxelEngine|VoxelEngine]] (panel ImGui *Lighting & Atmosphere*)

---

## 🎛️ 1. Struktura `RenderSettings`

Wszystkie parametry posiadają domyślne wartości startowe i mogą być modyfikowane w czasie rzeczywistym w oknie ImGui **Lighting & Atmosphere** (z przyciskiem `Reset Defaults` przywracającym `RenderSettings{}`):

| Kategoria | Pole | Typ | Wartość domyślna | Zakres w UI / Opis |
| :--- | :--- | :---: | :---: | :--- |
| **Czas i Słońce** | `timeOfDay` | `float` | `10.5f` | `[0.0, 24.0]` h (`6` = wschód, `12` = południe, `18` = zachód, `0/24` = północ). Presety: Dawn (`6.35`), Noon (`12.0`), Sunset (`17.75`), Night (`23.0`). |
| | `sunAzimuth` | `float` | `35.0f` | `[0, 360]` stopni — obrót orbity słońca wokół osi Y. |
| | `autoCycleDay` | `bool` | `true` | Automatyczny upływ czasu doby w pętli głównej `VoxelEngine`. |
| | `daySpeed` | `float` | `0.10f` | `[0.05, 4.0]` godzin symulacji na sekundę czasu rzeczywistego. |
| **Atmosfera i Mgła** | `sunIntensity` | `float` | `1.35f` | `[0.2, 5.0]` — bazowa intensywność światła kierunkowego. |
| | `ambientStrength` | `float` | `0.65f` | `[0.1, 2.5]` — mnożnik oświetlenia półsferycznego i GI. |
| | `fogDensity` | `float` | `0.04f` | `[0.0, 0.04]` — gęstość mgły wykładniczej. |
| | `fogStart` | `float` | `20.0f` | `[0.0, 50.0]` m — dystans od kamery, od którego narasta mgła. |
| **HDR i ACES** | `enableToneMapping` | `bool` | `true` | Przełącznik krzywej ACES Filmic Tone Mapping. |
| | `exposure` | `float` | `1.00f` | `[0.2, 3.0]` — ekspozycja liniowa w `PostProcessPass`. |
| | `saturation` | `float` | `1.06f` | `[0.0, 2.0]` — nasycenie kolorów. |
| | `contrast` | `float` | `1.02f` | `[0.6, 1.6]` — kontrast wokół szarości `0.18`. |
| | `bloomStrength` | `float` | `0.18f` | `[0.0, 1.0]` — siła efektu bloom. |
| | `bloomThreshold` | `float` | `1.65f` | `[0.5, 3.0]` — próg luminancji bloomu. |
| | `vignetteStrength` | `float` | `0.15f` | `[0.0, 0.5]` — przyciemnienie brzegów kadru. |
| **Ray Tracing GI** | `enableRayTracingGI` | `bool` | `true` | Aktywuje [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] (jeśli sprzęt wspiera RT). |
| | `giBlendFactor` | `float` | `0.50f` | `[0.0, 1.0]` — waga mieszania cieni RT i 1-odbiciowego GI w `shader.frag`. |
| **GPU Culling** | `enableDistanceCulling` | `bool` | `true` | Aktywuje flagę `CullingFlags::EnableDistance` w [[api/renderer/passes/GpuCullingPass|GpuCullingPass]]. |
| | `maxDrawDistance` | `float` | `50.0f` | `[10.0, 150.0]` m — maksymalna odległość rysowania AABB chunka. |

---

## ☀️ 2. Model Atmosfery (`AtmosphereParams` i `computeAtmosphereParams`)

Funkcja `computeAtmosphereParams(const RenderSettings& settings)` wylicza spójny zestaw parametrów oświetlenia na podstawie `timeOfDay`, `sunAzimuth` i `sunIntensity`:

1. **Orbita Słońca:** Płaszczyzna orbity jest pochylona o `22°` (odpowiednik szerokości geograficznej), dzięki czemu w południe słońce znajduje się na wysokości ok. `68°` i wyraźnie oświetla również pionowe ściany wokseli.
2. **Współczynniki przejść faz doby:**
   * `dayFactor = smoothstep(-0.08, 0.25, sunDir.y)` — płynne przejście noc ↔ dzień.
   * `sunLightFade = smoothstep(-0.04, 0.14, sunDir.y)` — wygaszanie światła słonecznego na horyzoncie.
   * `twilightFactor = exp(-(((sunDir.y - 0.04) / 0.15)^2))` — krzywa Gaussa złotej godziny (świt i zmierzch).
3. **Liniowe kolory HDR:** Interpoluje niezależnie kolory zenitu (`skyZenithColor`), horyzontu (`skyHorizonColor`) oraz odbicia od podłoża (`groundColor`) między paletami nocy, zmierzchu i południa. Kolor mgły `fogColor` to `mix(horizon, zenith, 0.12)`.
4. **Automatyczne przełączanie Słońce ↔ Księżyc:**
   * Gdy `sunLightFade > 0.05f`, aktywnym światłem kierunkowym (`lightDirection`, `lightColor`, `lightIntensity`) jest słońce (z ciepłym zabarwieniem zmierzchu).
   * W nocy źródłem światła kierunkowego staje się chłodny księżyc po przeciwnej stronie nieba (`moonDir = normalize(-sunDir.x, max(-sunDir.y, 0.30), -sunDir.z)`) o intensywności `sunIntensity * 0.14f`.

---

## 📦 3. Układ `SceneLightingUBO` (`208 B`, `std140`)

Struktura `alignas(16) SceneLightingUBO` jest weryfikowana przez `static_assert(sizeof(SceneLightingUBO) == 208u)` i dzielona (`set = 0, binding = 1`) między [shader.frag](../../../shaders/shader.frag) oraz [sky.frag](../../../shaders/sky.frag):

| Offset (B) | Pole | Typ | Zawartość kanałów |
| :---: | :--- | :--- | :--- |
| `0` | `invViewProj` | `glm::mat4` | Odwrotność `proj * viewMatrix` (rekonstrukcja promienia w `sky.frag`) |
| `64` | `cameraPos` | `glm::vec4` | `xyz` = pozycja kamery w świecie, `w` = `timeOfDay` (animacja migotania gwiazd) |
| `80` | `sunDirection` | `glm::vec4` | `xyz` = jednostkowy wektor słońca, `w` = `sunIntensity` |
| `96` | `lightDirection` | `glm::vec4` | `xyz` = aktywne światło (słońce lub księżyc), `w` = `lightIntensity` |
| `112` | `sunColor` | `glm::vec4` | `rgb` = liniowy kolor światła, `w` = `dayFactor` |
| `128` | `skyZenithColor` | `glm::vec4` | `rgb` = kolor zenitu, `w` = `ambientStrength` |
| `144` | `skyHorizonColor` | `glm::vec4` | `rgb` = kolor horyzontu, `w` = `twilightFactor` |
| `160` | `groundColor` | `glm::vec4` | `rgb` = odbicie dolnej półsfery, `w` = `fogStart` |
| `176` | `fogParams` | `glm::vec4` | `rgb` = `fogColor`, `w` = `fogDensity` |
| `192` | `giParams` | `glm::vec4` | `x` = `1/width`, `y` = `1/height`, `z` = `rtEnabled (0/1)`, `w` = `giBlendFactor` |

---

## 🔗 Powiązania w Skarbcu

* [[api/renderer/Renderer|Renderer]] — przechowuje `m_settings`, wywołuje `computeAtmosphereParams()` i kopiuje `SceneLightingUBO` do buforów per-frame.
* [[api/renderer/passes/VoxelGIPass|VoxelGIPass]] — pobiera `AtmosphereParams` (kierunek światła i kolor nieba) oraz flagę `enableRayTracingGI`.
* [[api/renderer/passes/PostProcessPass|PostProcessPass]] — odczytuje ustawienia HDR, bloomu, ACES, kontrastu, nasycenia i winiety.
* [[api/renderer/passes/GpuCullingPass|GpuCullingPass]] — pobiera `enableDistanceCulling` i `maxDrawDistance`.
* [[api/core/VoxelEngine|VoxelEngine]] — aktualizuje automatyczny cykl doby i udostępnia kontrolki w panelu *Lighting & Atmosphere*.
* [[api/renderer/Shaders|Shadery i Układ Wierzchołka]]
