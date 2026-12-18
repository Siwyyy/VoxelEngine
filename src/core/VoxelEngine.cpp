#include "VoxelEngine.h"

#include <filesystem>
#include <fstream>

#include <imgui/backends/imgui_impl_glfw.h>
#include <imgui/backends/imgui_impl_vulkan.h>
#include <imgui/imgui.h>

#include "Time.h"
#include "input/GLFWInput.h"

#include <algorithm>
#include <cmath>
#include <ranges>

namespace voxl
{
    VoxelEngine::VoxelEngine()
    {
        m_window = std::make_unique<Window>(m_width, m_height, "Voxel Engine");
        m_input  = std::make_unique<GLFWInput>(m_window->getGLFWwindow());
        m_camera = std::make_unique<Camera>(glm::vec3(1.6f, 1.5f, 5.0f), glm::vec3(0.0f, 1.0f, 0.0f), -90.0f, -15.0f, m_actionManager);

        m_window->enableCursor(m_cursorEnabled);

        m_actionManager.bindAction(InputAction::MoveForward, KeyCode::W);
        m_actionManager.bindAction(InputAction::MoveBackward, KeyCode::S);
        m_actionManager.bindAction(InputAction::MoveLeft, KeyCode::A);
        m_actionManager.bindAction(InputAction::MoveRight, KeyCode::D);
        m_actionManager.bindAction(InputAction::MoveUp, KeyCode::Space);
        m_actionManager.bindAction(InputAction::MoveDown, KeyCode::LeftShift);
        m_actionManager.bindAction(InputAction::Exit, KeyCode::Escape);
        m_actionManager.bindAction(InputAction::ToggleCursor, KeyCode::Tab);
        m_actionManager.bindAction(InputAction::Interact, MouseCode::Left);
        m_actionManager.bindAction(InputAction::SecondaryInteract, MouseCode::Right);

        m_frameTimes.resize(300, 0.0f);
        m_gpuFrameTimes.resize(300, 0.0f);

        loadPlayerState("world1");
    }

    VoxelEngine::~VoxelEngine() = default;

    void VoxelEngine::run()
    {
        initVulkan();
        mainLoop();
        cleanup();
    }

    void VoxelEngine::switchWorld(const std::string& worldName) const
    {
        savePlayerState();
        m_world->changeWorld("saves/" + worldName + "/");
        loadPlayerState(worldName);
    }

    void VoxelEngine::savePlayerState() const
    {
        if (!m_world || !m_camera)
            return;
        const std::string currentPath = m_world->getWorldPath();
        std::ofstream out(currentPath + "player.dat", std::ios::binary);
        if (out)
        {
            const glm::vec3 cPos = m_camera->getPosition();
            const float cYaw     = m_camera->getYaw();
            const float cPitch   = m_camera->getPitch();
            out.write(reinterpret_cast<const char*>(&cPos), sizeof(cPos));
            out.write(reinterpret_cast<const char*>(&cYaw), sizeof(cYaw));
            out.write(reinterpret_cast<const char*>(&cPitch), sizeof(cPitch));
        }
    }

    void VoxelEngine::loadPlayerState(const std::string& worldName) const
    {
        std::ifstream in("saves/" + worldName + "/player.dat", std::ios::binary);
        if (in)
        {
            glm::vec3 cPos;
            float cYaw, cPitch;
            in.read(reinterpret_cast<char*>(&cPos), sizeof(cPos));
            in.read(reinterpret_cast<char*>(&cYaw), sizeof(cYaw));
            in.read(reinterpret_cast<char*>(&cPitch), sizeof(cPitch));
            m_camera->setPosition(cPos);
            m_camera->setRotation(cYaw, cPitch);
        }
        else
        {
            m_camera->setPosition(glm::vec3(1.6f, 1.5f, 5.0f));
            m_camera->setRotation(-90.0f, -15.0f);
        }
    }

    void VoxelEngine::initVulkan()
    {
        m_renderer.init(m_window->getGLFWwindow());

        m_world = std::make_unique<World>(&m_renderer);
    }

    void VoxelEngine::mainLoop()
    {
        Time::init();

        bool isShuttingDown = false;
        while (true)
        {
            if (glfwWindowShouldClose(m_window->getGLFWwindow()))
            {
                isShuttingDown = true;
                glfwSetWindowShouldClose(m_window->getGLFWwindow(), GLFW_FALSE);
            }

            if (isShuttingDown)
            {
                int fbWidth  = 0;
                int fbHeight = 0;
                glfwGetFramebufferSize(m_window->getGLFWwindow(), &fbWidth, &fbHeight);
                if (fbWidth > 0 && fbHeight > 0 && !m_renderer.isOccluded())
                {
                    ImGui_ImplVulkan_NewFrame();
                    ImGui_ImplGlfw_NewFrame();
                    ImGui::NewFrame();

                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
                    ImGui::Begin("Saving Screen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);

                    constexpr auto loadingText = "Saving World, please wait...";
                    const ImVec2 textSize      = ImGui::CalcTextSize(loadingText);
                    const auto pos             = ImVec2((ImGui::GetIO().DisplaySize.x - textSize.x) * 0.5f,
                                                        (ImGui::GetIO().DisplaySize.y - textSize.y) * 0.5f);
                    ImGui::SetCursorPos(pos);
                    ImGui::Text("%s", loadingText);
                    ImGui::End();

                    ImGui::Render();

                    m_renderer.drawFrame(m_camera->getViewMatrix(), {});
                }

                break;
            }

            {
                int fbWidth  = 0;
                int fbHeight = 0;
                glfwGetFramebufferSize(m_window->getGLFWwindow(), &fbWidth, &fbHeight);
                if (fbWidth == 0 || fbHeight == 0 || m_renderer.isOccluded())
                {
                    if (fbWidth == 0 || fbHeight == 0)
                    {
                        m_renderer.onResize(0u, 0u);
                    }
                    while ((fbWidth == 0 || fbHeight == 0) && !glfwWindowShouldClose(m_window->getGLFWwindow()))
                    {
                        glfwWaitEvents();
                        glfwGetFramebufferSize(m_window->getGLFWwindow(), &fbWidth, &fbHeight);
                    }
                    if (fbWidth > 0 && fbHeight > 0)
                    {
                        m_renderer.onResize(static_cast<uint32_t>(fbWidth), static_cast<uint32_t>(fbHeight));
                    }
                    Time::init();
                    continue;
                }
            }

            Time::tick();
            const float deltaTime = Time::getDeltaTime();

            m_graphUpdateTimer += deltaTime;
            if (m_graphUpdateTimer >= 1.0f / 60.0f)
            {
                m_graphUpdateTimer = 0.0f;
                if (!m_frameTimes.empty())
                {
                    m_frameTimes[m_frameTimeIndex]    = deltaTime * 1000.0f; // store as ms
                    m_gpuFrameTimes[m_frameTimeIndex] = m_renderer.getGpuFrameTime();
                    m_frameTimeIndex                  = (m_frameTimeIndex + 1) % m_frameTimes.size();
                }
            }

            Window::pollEvents();

            if (!m_pendingWorldLoad.empty())
            {
                ImGui_ImplVulkan_NewFrame();
                ImGui_ImplGlfw_NewFrame();
                ImGui::NewFrame();

                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
                ImGui::Begin("Loading Screen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);

                constexpr auto loadingText = "Loading World...";
                const ImVec2 textSize      = ImGui::CalcTextSize(loadingText);
                auto pos                   = ImVec2((ImGui::GetIO().DisplaySize.x - textSize.x) * 0.5f,
                                                    (ImGui::GetIO().DisplaySize.y - textSize.y) * 0.5f);
                ImGui::SetCursorPos(pos);
                ImGui::Text("%s", loadingText);
                ImGui::End();

                ImGui::Render();

                std::vector<Chunk*> emptyChunks;
                m_renderer.drawFrame(m_camera->getViewMatrix(), emptyChunks);

                switchWorld(m_pendingWorldLoad);
                m_pendingWorldLoad = "";
                Time::init();
                continue;
            }

            if (m_actionManager.isActionPressed(InputAction::Exit))
            {
                glfwSetWindowShouldClose(m_window->getGLFWwindow(), GLFW_TRUE);
            }

            const bool tabPressed = m_actionManager.isActionPressed(InputAction::ToggleCursor);
            if (tabPressed && !m_tabPressedLastFrame)
            {
                m_cursorEnabled = !m_cursorEnabled;
                m_window->enableCursor(m_cursorEnabled);
                m_camera->resetMouse();
            }
            m_tabPressedLastFrame = tabPressed;

            ImGuiIO& io = ImGui::GetIO();
            if (m_cursorEnabled)
            {
                io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
            }
            else
            {
                io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
            }

            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();

            ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_Once);
            ImGui::SetNextWindowSize(ImVec2(350.0f, 250.0f), ImGuiCond_FirstUseEver);
            ImGui::Begin("Debug Info");

            m_worldSizeUpdateTimer += deltaTime;
            if (m_worldSizeUpdateTimer >= 1.0f && !m_worldSizeFuture.valid())
            {
                m_worldSizeUpdateTimer = 0.0f;
                std::string pathToScan = m_world->getWorldPath();
                m_worldSizeFuture      = std::async(std::launch::async, [pathToScan]()
                                                    {
                    uintmax_t size = 0;
                    if (std::filesystem::exists(pathToScan))
                    {
                        std::error_code ec;
                        for (const auto& entry: std::filesystem::recursive_directory_iterator(
                                 pathToScan,
                                 std::filesystem::directory_options::skip_permission_denied,
                                 ec))
                        {
                            if (entry.is_regular_file(ec)) { size += entry.file_size(ec); }
                        }
                    }
                    return size; });
            }

            if (m_worldSizeFuture.valid() && m_worldSizeFuture.wait_for(std::chrono::seconds(0)) ==
                                                 std::future_status::ready)
            {
                m_currentWorldSize = m_worldSizeFuture.get();
            }

            std::string pathStr         = m_world->getWorldPath();
            std::string activeWorldName = pathStr;
            if (pathStr.length() > 6)
            {
                activeWorldName = pathStr.substr(6, pathStr.length() - 7);
            }
            ImGui::Text("World: %s (%.2f MB)", activeWorldName.c_str(),
                        static_cast<float>(m_currentWorldSize) / (1024.0f * 1024.0f));
            ImGui::Text("Coordinates: %.2f, %.2f, %.2f", m_camera->getPosition().x, m_camera->getPosition().y, m_camera->getPosition().z);
            ImGui::Separator();

            ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);

            int32_t currentRd = m_world->getRenderDistance();
            int currentRdInt  = currentRd;
            if (ImGui::SliderInt("Render Distance", &currentRdInt, 2, 32))
            {
                m_world->setRenderDistance(currentRdInt);
            }

            float memLimit = m_world->getMemoryLimitGB();
            if (ImGui::SliderFloat("RAM Limit (GB)", &memLimit, 1.0f, 64.0f))
            {
                m_world->setMemoryLimitGB(memLimit);
            }

            ImGui::Text("RAM Usage: %.2f GB / %.1f GB", m_world->getEstimatedMemoryUsageGB(), m_world->getMemoryLimitGB());

            const auto& activeChunks = m_world->getActiveChunks();
            ImGui::Text("Active Chunks: %zu", activeChunks.size());
            ImGui::Text("Drawn Chunks: %u", m_renderer.getDrawnChunksCount());
            ImGui::Text("Queued Chunks (Generating): %zu", m_world->getQueuedChunksCount());
            ImGui::Text("Pending Deletion (Saving): %zu", m_world->getChunksToDeleteCount());

            uint32_t totalIndices = 0u;
            for (const auto& chunk : activeChunks)
            {
                totalIndices += chunk->getIndexCount();
            }
            const uint32_t totalVertices = (totalIndices / 6) * 4;

            ImGui::Text("Total Quads (Faces): %u", totalIndices / 6);
            ImGui::Text("Total Vertices: %u", totalVertices);
            ImGui::Text("Total Indices: %u", totalIndices);

            ImGui::End();

            ImGui::SetNextWindowPos(ImVec2(10.0f, 270.0f), ImGuiCond_Once);
            ImGui::SetNextWindowSize(ImVec2(350.0f, 200.0f), ImGuiCond_FirstUseEver);
            ImGui::Begin("World Selection");
            ImGui::Text("Available Worlds:");
            if (std::filesystem::exists("saves"))
            {
                for (const auto& entry : std::filesystem::directory_iterator("saves"))
                {
                    if (entry.is_directory())
                    {
                        std::string worldName = entry.path().filename().string();
                        if (ImGui::Button(worldName.c_str()))
                        {
                            m_pendingWorldLoad = worldName;
                        }
                    }
                }
            }
            ImGui::Separator();

            static std::array<char, 128> worldNameBuffer = {"new_world"};
            ImGui::InputText("New World Name", worldNameBuffer.data(), worldNameBuffer.size());
            if (ImGui::Button("Create / Load World"))
            {
                m_pendingWorldLoad = std::string(worldNameBuffer.data());
            }
            ImGui::End();

            ImGui::SetNextWindowPos(ImVec2(10.0f, 480.0f), ImGuiCond_Once);
            ImGui::SetNextWindowSize(ImVec2(350.0f, 240.0f), ImGuiCond_FirstUseEver);
            ImGui::Begin("Performance Profiler");

            float avgCpu = std::ranges::fold_left(m_frameTimes, 0.0f, std::plus{});
            float avgGpu = std::ranges::fold_left(m_gpuFrameTimes, 0.0f, std::plus{});
            avgCpu /= static_cast<float>(m_frameTimes.size());
            avgGpu /= static_cast<float>(m_gpuFrameTimes.size());

            ImGui::Text("CPU Frame Time: %.2f ms", avgCpu);
            ImGui::PlotLines("##CPUGraph", m_frameTimes.data(), static_cast<int>(m_frameTimes.size()),
                             static_cast<int>(m_frameTimeIndex),
                             "CPU Frame Time (ms)", 0.0f, 30.0f, ImVec2(ImGui::GetContentRegionAvail().x, 60.0f));

            ImGui::Text("GPU Frame Time: %.2f ms", avgGpu);
            ImGui::PlotLines("##GPUGraph", m_gpuFrameTimes.data(), static_cast<int>(m_gpuFrameTimes.size()),
                             static_cast<int>(m_frameTimeIndex),
                             "GPU Frame Time (ms)", 0.0f, 30.0f, ImVec2(ImGui::GetContentRegionAvail().x, 60.0f));

            ImGui::End();

            // Lighting, Atmosphere, HDR/ACES Post-Processing & GI Controls
            RenderSettings& renderSettings = m_renderer.getSettingsMutable();
            if (renderSettings.autoCycleDay)
            {
                renderSettings.timeOfDay = std::fmod(renderSettings.timeOfDay + deltaTime * renderSettings.daySpeed, 24.0f);
                if (renderSettings.timeOfDay < 0.0f)
                {
                    renderSettings.timeOfDay += 24.0f;
                }
            }

            const float displayWidth = ImGui::GetIO().DisplaySize.x;
            ImGui::SetNextWindowPos(ImVec2(std::max(displayWidth - 380.0f, 370.0f), 10.0f), ImGuiCond_Once);
            ImGui::SetNextWindowSize(ImVec2(370.0f, 520.0f), ImGuiCond_FirstUseEver);
            ImGui::Begin("Lighting & Atmosphere");

            const int32_t hours   = static_cast<int32_t>(std::floor(renderSettings.timeOfDay)) % 24;
            const int32_t minutes = static_cast<int32_t>(std::floor((renderSettings.timeOfDay - std::floor(renderSettings.timeOfDay)) * 60.0f));
            ImGui::Text("Time of Day: %02d:%02d", hours, minutes);
            ImGui::SliderFloat("Hour##TimeOfDay", &renderSettings.timeOfDay, 0.0f, 24.0f, "%.2f h");

            if (ImGui::Button("Dawn"))
            {
                renderSettings.timeOfDay = 6.35f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Noon"))
            {
                renderSettings.timeOfDay = 12.0f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Sunset"))
            {
                renderSettings.timeOfDay = 17.75f;
            }
            ImGui::SameLine();
            if (ImGui::Button("Night"))
            {
                renderSettings.timeOfDay = 23.0f;
            }

            ImGui::Checkbox("Auto Day/Night Cycle", &renderSettings.autoCycleDay);
            if (renderSettings.autoCycleDay)
            {
                ImGui::SliderFloat("Cycle Speed (h/s)", &renderSettings.daySpeed, 0.05f, 4.0f, "%.2f");
            }
            ImGui::SliderFloat("Sun Azimuth", &renderSettings.sunAzimuth, 0.0f, 360.0f, "%.0f deg");
            ImGui::SliderFloat("Sun Intensity", &renderSettings.sunIntensity, 0.2f, 5.0f, "%.2f");
            ImGui::SliderFloat("Ambient Strength", &renderSettings.ambientStrength, 0.1f, 2.5f, "%.2f");

            ImGui::Separator();
            ImGui::TextUnformatted("Atmospheric Fog");
            ImGui::SliderFloat("Fog Density", &renderSettings.fogDensity, 0.0f, 0.04f, "%.4f");
            ImGui::SliderFloat("Fog Start", &renderSettings.fogStart, 0.0f, 50.0f, "%.1f");

            ImGui::Separator();
            ImGui::TextUnformatted("HDR & Post-Processing (ACES)");
            ImGui::Checkbox("ACES Filmic Tone Mapping", &renderSettings.enableToneMapping);
            ImGui::SliderFloat("Exposure", &renderSettings.exposure, 0.2f, 3.0f, "%.2f");
            ImGui::SliderFloat("Bloom Strength", &renderSettings.bloomStrength, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Bloom Threshold", &renderSettings.bloomThreshold, 0.5f, 3.0f, "%.2f");
            ImGui::SliderFloat("Saturation", &renderSettings.saturation, 0.0f, 2.0f, "%.2f");
            ImGui::SliderFloat("Contrast", &renderSettings.contrast, 0.6f, 1.6f, "%.2f");
            ImGui::SliderFloat("Vignette", &renderSettings.vignetteStrength, 0.0f, 0.5f, "%.2f");

            ImGui::Separator();
            const bool hwRTSupported = m_renderer.isRayTracingEnabled();
            ImGui::Text("Hardware Ray Tracing GI: %s", hwRTSupported ? "Supported" : "Unavailable");
            if (hwRTSupported)
            {
                ImGui::Checkbox("Enable RT Voxel Shadows & GI", &renderSettings.enableRayTracingGI);
                if (renderSettings.enableRayTracingGI)
                {
                    ImGui::SliderFloat("RT Shadow & GI Strength", &renderSettings.giBlendFactor, 0.0f, 1.0f, "%.2f");
                }
            }

            ImGui::Separator();
            ImGui::TextUnformatted("GPU Culling");
            ImGui::Checkbox("Distance Culling", &renderSettings.enableDistanceCulling);
            if (renderSettings.enableDistanceCulling)
            {
                ImGui::SliderFloat("Max Draw Distance", &renderSettings.maxDrawDistance, 10.0f, 150.0f, "%.0f");
            }

            ImGui::Separator();
            if (ImGui::Button("Reset Defaults"))
            {
                renderSettings = RenderSettings{};
            }

            ImGui::End();

            // Rysowanie celownika (crosshair) na środku ekranu
            ImDrawList* drawList           = ImGui::GetBackgroundDrawList();
            const auto center              = ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
            constexpr float crosshairSize  = 8.0f;
            constexpr ImU32 crosshairColor = IM_COL32(255, 255, 255, 200);
            constexpr float thickness      = 2.0f;

            drawList->AddLine(ImVec2(center.x - crosshairSize, center.y), ImVec2(center.x + crosshairSize, center.y),
                              crosshairColor, thickness);
            drawList->AddLine(ImVec2(center.x, center.y - crosshairSize), ImVec2(center.x, center.y + crosshairSize),
                              crosshairColor, thickness);

            ImGui::Render();

            if (!m_cursorEnabled)
            {
                m_camera->update(deltaTime);

                if (m_clickCooldown > 0.0f)
                {
                    m_clickCooldown -= deltaTime;
                }
                else
                {
                    const bool leftClick  = m_actionManager.isActionPressed(InputAction::Interact);
                    const bool rightClick = m_actionManager.isActionPressed(InputAction::SecondaryInteract);

                    if (leftClick || rightClick)
                    {
                        m_world->processPlayerInteraction(m_camera->getPosition(), m_camera->getFront(), leftClick, rightClick);
                        m_clickCooldown = 0.05f;
                    }
                }
            }
            m_world->update(m_camera->getPosition(), m_camera->getFront(), deltaTime);
            m_renderer.drawFrame(m_camera->getViewMatrix(), m_world->getActiveChunks());
        }
    }

    void VoxelEngine::cleanup()
    {
        savePlayerState();
        m_renderer.deviceWaitIdle();
        m_world.reset();
        m_renderer.cleanup();
    }
} // namespace voxl
