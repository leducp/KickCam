#include "GuiApp.h"

#include <cstdio>

#define GL_SILENCE_DEPRECATION
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

namespace kickcam::viewer
{
    namespace
    {
        void report_error(int error, char const* description)
        {
            std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
        }
    }

    GuiApp::GuiApp(std::string const& title, int width, int height)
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

        // macOS sizes windows in points and already renders them at the Retina scale.
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (monitor != nullptr)
        {
            float y_scale = 1.0f;
            glfwGetMonitorContentScale(monitor, &scale_, &y_scale);
            if (scale_ < 1.0f)
            {
                scale_ = 1.0f;
            }
        }
#endif

        window_ = glfwCreateWindow(static_cast<int>(width * scale_), static_cast<int>(height * scale_), title.c_str(), nullptr, nullptr);
        if (window_ == nullptr)
        {
            glfwTerminate();
            return;
        }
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
        ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                     | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
        return true;
    }

    void GuiApp::end_frame()
    {
        ImGui::End();
        ImGui::Render();

        // An iconified window gets no display refresh to wait for: the loop would spin.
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
