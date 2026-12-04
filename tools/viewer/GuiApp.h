#ifndef KICKCAM_TOOLS_VIEWER_GUI_APP_H
#define KICKCAM_TOOLS_VIEWER_GUI_APP_H

#include <string>

struct GLFWwindow;

namespace kickcam::viewer
{
    // A GLFW window with an OpenGL 3 context and Dear ImGui. The caller drives the loop:
    //   while (app.begin_frame()) { draw widgets; app.end_frame(); }
    class GuiApp
    {
    public:
        GuiApp(std::string const& title, int width, int height);
        ~GuiApp();

        GuiApp(GuiApp const&) = delete;
        GuiApp& operator=(GuiApp const&) = delete;

        // False when the window or its context could not be created.
        bool valid() const;

        // Polls window events and opens an ImGui frame inside a window that fills the viewport. False once the
        // window is asked to close.
        bool begin_frame();

        // Draws the frame, then waits for the display refresh, or 10 ms while the window is iconified.
        void end_frame();

        // The monitor's content scale, already applied to fonts and style: explicit pixel sizes need it too.
        float scale() const;

        // The #version line for shaders in the window's context: "#version 130" or "#version 150".
        char const* glsl_version() const;

    private:
        GLFWwindow* window_{nullptr};
        float scale_{1.0f};
        char const* glsl_version_{nullptr};
    };
}

#endif
