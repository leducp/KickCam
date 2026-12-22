#include "GuiApp.h"

#include <algorithm>
#include <print>

#define GL_SILENCE_DEPRECATION
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

namespace kickcam::ui
{
    namespace
    {
        // Below, the toolbar and the overlays of the image no longer fit side by side.
        constexpr int MIN_WIDTH = 1180;
        constexpr int MIN_HEIGHT = 700;

        void report_error(int error, char const* description)
        {
            std::println(stderr, "GLFW error {}: {}", error, description);
        }
    }

    GuiApp::GuiApp(std::string const& title, int width, int height, bool menu_bar)
        : menu_bar_{menu_bar}
    {
        glfwSetErrorCallback(report_error);
        if (not glfwInit())
        {
            return;
        }

#if defined(__APPLE__)
        glsl_version_ = "#version 150";
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
        glsl_version_ = "#version 130";
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

        // Wayland and macOS already scale the framebuffer: the helper returns 1.0 there.
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (monitor != nullptr)
        {
            scale_ = std::max(1.0f, ImGui_ImplGlfw_GetContentScaleForMonitor(monitor));
        }
#endif

        window_ = glfwCreateWindow(static_cast<int>(width * scale_), static_cast<int>(height * scale_), title.c_str(), nullptr, nullptr);
        if (window_ == nullptr)
        {
            glfwTerminate();
            return;
        }
        glfwSetWindowSizeLimits(window_, static_cast<int>(MIN_WIDTH * scale_), static_cast<int>(MIN_HEIGHT * scale_), GLFW_DONT_CARE,
                                GLFW_DONT_CARE);
        glfwMakeContextCurrent(window_);
        glfwSwapInterval(1);

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::StyleColorsDark();
        ImGui::GetStyle().ScaleAllSizes(scale_);
        ImGui::GetStyle().FontScaleDpi = scale_;

        ImGui_ImplGlfw_InitForOpenGL(window_, true);
        ImGui_ImplOpenGL3_Init(glsl_version_);
    }

    GuiApp::~GuiApp()
    {
        if (window_ == nullptr)
        {
            return;
        }
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(window_);
        glfwTerminate();
    }

    bool GuiApp::valid() const
    {
        return window_ != nullptr;
    }

    bool GuiApp::begin_frame()
    {
        glfwPollEvents();
        if (glfwWindowShouldClose(window_))
        {
            return false;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        ImGuiViewport const* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus
                                 | ImGuiWindowFlags_NoSavedSettings;
        if (menu_bar_)
        {
            flags |= ImGuiWindowFlags_MenuBar;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        }
        ImGui::Begin("##main", nullptr, flags);
        if (menu_bar_)
        {
            ImGui::PopStyleVar();
        }
        return true;
    }

    void GuiApp::cancel_close()
    {
        glfwSetWindowShouldClose(window_, GLFW_FALSE);
    }

    void GuiApp::end_frame()
    {
        ImGui::End();
        ImGui::Render();

        // Minimized windows receive no refresh events.
        if (glfwGetWindowAttrib(window_, GLFW_ICONIFIED) != 0)
        {
            glfwWaitEventsTimeout(0.01);
            return;
        }

        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window_, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.10f, 0.10f, 0.12f, 1.00f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window_);
    }

    float GuiApp::scale() const
    {
        return scale_;
    }

    char const* GuiApp::glsl_version() const
    {
        return glsl_version_;
    }
}
