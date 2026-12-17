# vendor/CMakeLists.txt

# GLFW
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(glfw EXCLUDE_FROM_ALL)

# Disable clang-tidy on GLFW sources
set_target_properties(glfw PROPERTIES C_CLANG_TIDY "" CXX_CLANG_TIDY "")

# ImGui
file(GLOB IMGUI_SOURCES
        "imgui/imgui.cpp"
        "imgui/imgui_draw.cpp"
        "imgui/imgui_tables.cpp"
        "imgui/imgui_widgets.cpp"
        "imgui/backends/imgui_impl_glfw.cpp"
        "imgui/backends/imgui_impl_vulkan.cpp"
)

add_library(ImGui STATIC ${IMGUI_SOURCES})

# Disable clang-tidy on ImGui sources
set_target_properties(ImGui PROPERTIES CXX_CLANG_TIDY "")

target_include_directories(ImGui SYSTEM PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/imgui
        ${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends
)

target_include_directories(ImGui SYSTEM PRIVATE
        ${Vulkan_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/glfw/include
)
