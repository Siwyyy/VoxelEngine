#pragma once
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <tuple>
#include <vector>
#include <cstdint>

namespace voxl
{
    class ThreadPool
    {
    public:
        explicit ThreadPool(const size_t numThreads)
        {
            for (size_t i = 0u; i < numThreads; ++i)
            {
                m_threads.emplace_back(
                    [this]()
                    {
                        while (true)
                        {
                            std::move_only_function<void()> task;
                            {
                                std::unique_lock lock(m_mutex);
                                m_cv.wait(lock, [this]
                                          { return m_stop || !m_tasks.empty(); });
                                if (m_stop && m_tasks.empty())
                                {
                                    return;
                                }
                                // std::priority_queue top() is const, so we cast away constness to move the move-only function
                                task = std::move(const_cast<TaskWrapper&>(m_tasks.top()).func);
                                m_tasks.pop();
                            }
                            task();
                        }
                    });
            }
        }

        ~ThreadPool()
        {
            clearTasks();
            {
                std::unique_lock lock(m_mutex);
                m_stop = true;
            }
            m_cv.notify_all();
            for (std::thread& thread : m_threads)
            {
                thread.join();
            }
        }

        template <class F, class... Args>
        auto enqueueWithPriority(int32_t priority, F&& f, Args&&... args) -> std::future<std::invoke_result_t<F, Args...>>
        {
            using return_type = std::invoke_result_t<F, Args...>;
            std::packaged_task<return_type()> task(
                [f = std::forward<F>(f), args_tuple = std::make_tuple(std::forward<Args>(args)...)]() mutable
                {
                    return std::apply(std::move(f), std::move(args_tuple));
                });
            std::future<return_type> res = task.get_future();
            {
                std::unique_lock lock(m_mutex);
                if (m_stop)
                {
                    throw std::runtime_error("enqueue on stopped ThreadPool");
                }
                const uint64_t ticket = m_ticketCounter++;
                m_tasks.push(TaskWrapper{priority, ticket,
                                         [t = std::move(task)]() mutable
                                         { t(); }});
            }
            m_cv.notify_one();
            return res;
        }

        template <class F, class... Args>
        auto enqueue(F&& f, Args&&... args) -> std::future<std::invoke_result_t<F, Args...>>
        {
            return enqueueWithPriority(100, std::forward<F>(f), std::forward<Args>(args)...);
        }

        void clearTasks()
        {
            std::unique_lock lock(m_mutex);
            std::priority_queue<TaskWrapper> empty;
            std::swap(m_tasks, empty);
        }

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
} // namespace voxl
