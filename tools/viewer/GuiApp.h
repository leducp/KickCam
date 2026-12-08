#ifndef KICKCAM_TOOLS_VIEWER_GUI_APP_H
#define KICKCAM_TOOLS_VIEWER_GUI_APP_H

#include <string>

struct GLFWwindow;

namespace kickcam::viewer
{
    // Pair each successful begin_frame() with end_frame().
    class GuiApp
    {
    public:
        GuiApp(std::string const& title, int width, int height);
        ~GuiApp();

        GuiApp(GuiApp const&) = delete;
        GuiApp& operator=(GuiApp const&) = delete;

        // False when the window or its context could not be created.
        bool valid() const;

        // Polls events and opens a full-viewport ImGui frame. Returns false on a close request.
        bool begin_frame();

        // Waits for display refresh after drawing, or 10 ms when minimized.
        void end_frame();

        // Fonts and style already include the monitor scale. Apply it to explicit pixel sizes.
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
