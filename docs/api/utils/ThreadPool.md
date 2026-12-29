# Klasa ThreadPool

Klasa **`voxl::ThreadPool`** to nagłówkowa (header-only) pula wątków roboczych z **kolejką priorytetową** (min-heap) oraz gwarancją kolejności **FIFO** w ramach tego samego priorytetu. Wykorzystuje nowoczesny typ C++23 `std::move_only_function<void()>` do przechowywania zadań bez narzutu `std::shared_ptr` wokół `std::packaged_task`.

Definicja i implementacja klasy znajdują się w pliku [ThreadPool.h](../../../src/utils/ThreadPool.h).

---

## 🏗️ Definicja Klasy (`ThreadPool.h`)

```cpp
namespace voxl
{
    class ThreadPool
    {
    public:
        explicit ThreadPool(const size_t numThreads);
        ~ThreadPool();

        template <class F, class... Args>
        auto enqueueWithPriority(int32_t priority, F&& f, Args&&... args)
            -> std::future<std::invoke_result_t<F, Args...>>;

        template <class F, class... Args>
        auto enqueue(F&& f, Args&&... args)
            -> std::future<std::invoke_result_t<F, Args...>>;

        void clearTasks();

    private:
        struct TaskWrapper
        {
            int32_t priority;
            uint64_t ticket;
            std::move_only_function<void()> func;

            bool operator<(const TaskWrapper& other) const
            {
                if (priority != other.priority)
                    return priority > other.priority; // 0 to najwyższy priorytet (min-heap)
                return ticket > other.ticket;         // Mniejszy bilet (starsze zadanie) ma wyższy priorytet
            }
        };

        std::vector<std::thread> m_threads;
        std::priority_queue<TaskWrapper> m_tasks;
        std::mutex m_mutex;
        std::condition_variable m_cv;
        bool m_stop              = false;
        uint64_t m_ticketCounter = 0u;
    };
}
```

---

## 🔑 Kluczowe Metody i Mechanizmy

### 1. `explicit ThreadPool(const size_t numThreads)`
Tworzy `numThreads` wątków w wektorze `m_threads`. Każdy wątek roboczy czeka na `m_cv` aż pojawi się zadanie lub zostanie ustawiona flaga `m_stop`. Ze względu na to, że `std::priority_queue::top()` zwraca referencję `const`, zadanie `std::move_only_function<void()>` jest przenoszone z kolejki po `const_cast<TaskWrapper&>`, zdejmując element przed zwolnieniem muteksu i wykonaniem funkcji.

### 2. `enqueueWithPriority(int32_t priority, F&& f, Args&&... args)`
Opakowuje funkcję wraz z argumentami (`std::make_tuple` + `std::apply`) w `std::packaged_task`, przydziela monotoniczny numer biletu `m_ticketCounter++`, umieszcza `TaskWrapper` w kolejce `m_tasks`, budzi jeden wątek przez `m_cv.notify_one()` i zwraca `std::future<return_type>`.
- **Porządek priorytetów**: **mniejsza liczba = wyższy priorytet** (`priority = 0` jest wykonywane przed `priority = 50` i `priority = 100`).
- **Stabilność FIFO**: dla zadań o identycznym `priority` decyduje mniejsza wartość `ticket`.
- Próba dodania zadania po zatrzymaniu puli rzuca `std::runtime_error("enqueue on stopped ThreadPool")`.

### 3. `enqueue(F&& f, Args&&... args)`
Wygodny skrót wywołujący `enqueueWithPriority(100, ...)`.

### 4. `void clearTasks()`
Pod osłoną `m_mutex` natychmiast podmienia `m_tasks` na pustą kolejkę (`std::swap`), porzucając wszystkie oczekujące (jeszcze nierozpoczęte) zadania.

### 5. `~ThreadPool()`
Wywołuje `clearTasks()`, ustawia `m_stop = true`, budzi wszystkie wątki (`m_cv.notify_all()`) i czeka na ich bezpieczne zakończenie (`thread.join()`).

---

## ⚙️ Wykorzystanie Priorytetów w Silniku

Głównym użytkownikiem `ThreadPool` jest [[api/world/ChunkManager|ChunkManager]], który dobiera liczbę wątków jako `std::max(2, hardware_concurrency() - 2)` i rozdziela zadania w 3 poziomach priorytetów:

| Priorytet | Metoda | Zastosowanie w `ChunkManager` |
| :---: | :--- | :--- |
| **`0`** | `enqueueWithPriority(0, ...)` | Natychmiastowy remeshing chunka zmodyfikowanego przez gracza (`isHighPriorityMesh()`). |
| **`50`** | `enqueueWithPriority(50, ...)` | Standardowe budowanie siatki Greedy Meshing (`chunk->buildMesh()`) po załadowaniu sąsiadów. |
| **`100`** | `enqueue(...)` | Ładowanie chunków z dysku / generowanie terenu (`load` / `generateTerrain`) oraz zapisywanie usuwanych chunków. |

---

## 🔗 Relacje z innymi klasami skarbca

- **[[api/world/ChunkManager|ChunkManager]]** — posiada instancję `std::unique_ptr<ThreadPool> m_threadPool` (zadeklarowaną jako ostatnie pole klasy, aby wątki zostały zatrzymane przed zniszczeniem współdzielonego stanu).
- **[[architecture/Architektura_Ogolna|Architektura Ogólna]]** — diagram sekwencji dwuetapowego streamowania chunków.
- **[[architecture/Optymalizacje_i_Wydajnosc|Optymalizacje i Wydajność]]** — rola priorytetowej wielowątkowości w eliminacji zacięć klatek.
