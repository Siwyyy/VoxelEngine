#pragma once

#include <string>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

namespace voxl
{
    class Window
    {
    public:
        Window(uint32_t width, uint32_t height, std::string title);
        ~Window();

        Window(const Window&)            = delete;
        Window& operator=(const Window&) = delete;

        static void pollEvents() { glfwPollEvents(); }
        void enableCursor(bool enable) const;

        [[nodiscard]] bool shouldClose() const;
        [[nodiscard]] GLFWwindow* getGLFWwindow() const { return m_window; }

    private:
        void initWindow();

        uint32_t m_width;
        uint32_t m_height;
        std::string m_title;
        GLFWwindow* m_window{nullptr};
    };
} // namespace voxl
