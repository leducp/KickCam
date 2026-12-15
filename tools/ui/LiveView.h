#ifndef KICKCAM_TOOLS_UI_LIVE_VIEW_H
#define KICKCAM_TOOLS_UI_LIVE_VIEW_H

#include <array>
#include <cstdint>
#include <optional>

#include "imgui.h"

#include "kickcam/processing/ColorChecker.h"
#include "kickcam/processing/Format.h"

namespace kickcam::ui
{
    struct Picture
    {
        unsigned int texture{0};
        unsigned int before{0}; // shown left of the split when set
        uint32_t width{0};
        uint32_t height{0};
        bool mirror_x{false}; // the display mirrors the texture
        bool mirror_y{false};
    };

    // An image filling the rest of the window: the wheel zooms around the cursor, a right drag pans, a right
    // double-click fits. While picking, a left drag from the image chooses a box.
    class LiveView
    {
    public:
        void draw(Picture const& picture, bool picking);
        void fit();
        void one_to_one();
        // Screen pixels per image pixel.
        float zoom() const;

        // A frame point, in pixels, on the screen: overlays follow the display's mirroring.
        ImVec2 on_screen(double x, double y) const;
        ImVec2 view_min() const;
        ImVec2 view_max() const;
        // The frame point under the cursor, while over the image.
        std::optional<processing::Point> hovered() const;
        // The frame area on screen while zoomed in; none when the whole image shows.
        std::optional<processing::Region> visible() const;
        // Once, the box dragged while picking; a click gives a square of side small centred on it.
        std::optional<processing::Region> take_picked(uint32_t small);
        float split() const;

    private:
        ImVec2 image_min() const;
        processing::Point in_frame(ImVec2 screen) const;

        Picture picture_{};
        float scale_{1.0f};
        ImVec2 offset_{0.0f, 0.0f}; // of the image's top left from the view's
        bool fitted_{true};
        ImVec2 view_min_{};
        ImVec2 view_max_{};
        float split_{0.5f};
        bool splitting_{false};
        bool boxing_{false};
        ImVec2 box_from_{};
        ImVec2 box_to_{};
        std::optional<std::array<processing::Point, 2>> picked_; // frame corners of the last box
        std::optional<processing::Point> hovered_;
    };
}

#endif
