#include "LiveView.h"

#include <algorithm>
#include <cmath>

#include "Theme.h"

namespace kickcam::ui
{
    namespace
    {
        constexpr float MAX_ZOOM = 32.0f;
        constexpr float MIN_ZOOM_OF_FIT = 0.25f;
        constexpr float CLICK = 4.0f; // screen pixels: a shorter drag is a click

        void tag(ImDrawList* drawing, char const* text, ImVec2 at, bool right_aligned)
        {
            ImVec2 const size = ImGui::CalcTextSize(text);
            float const padding = scaled(6.0f);
            ImVec2 corner = at;
            if (right_aligned)
            {
                corner.x -= size.x + 2.0f * padding;
            }
            drawing->AddRectFilled(corner, ImVec2(corner.x + size.x + 2.0f * padding, corner.y + size.y + padding),
                                   IM_COL32(10, 12, 14, 205), scaled(3.0f));
            drawing->AddText(ImVec2(corner.x + padding, corner.y + padding / 2.0f), IM_COL32(255, 255, 255, 255), text);
        }
    }

    ImVec2 LiveView::image_min() const
    {
        return ImVec2(view_min_.x + offset_.x, view_min_.y + offset_.y);
    }

    processing::Point LiveView::in_frame(ImVec2 screen) const
    {
        ImVec2 const origin = image_min();
        double x = (screen.x - origin.x) / scale_;
        double y = (screen.y - origin.y) / scale_;
        if (picture_.mirror_x)
        {
            x = picture_.width - x;
        }
        if (picture_.mirror_y)
        {
            y = picture_.height - y;
        }
        return {x, y};
    }

    ImVec2 LiveView::on_screen(double x, double y) const
    {
        if (picture_.mirror_x)
        {
            x = picture_.width - x;
        }
        if (picture_.mirror_y)
        {
            y = picture_.height - y;
        }
        ImVec2 const origin = image_min();
        return ImVec2(origin.x + static_cast<float>(x) * scale_, origin.y + static_cast<float>(y) * scale_);
    }

    void LiveView::draw(Picture const& picture, bool picking)
    {
        ImVec2 const region(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::max(ImGui::GetContentRegionAvail().y, 1.0f));
        view_min_ = ImGui::GetCursorScreenPos();
        view_max_ = ImVec2(view_min_.x + region.x, view_min_.y + region.y);
        picture_ = picture;
        ImDrawList* drawing = ImGui::GetWindowDrawList();
        drawing->AddRectFilled(view_min_, view_max_, colour::VIEW);
        if (picture.width == 0 or picture.height == 0)
        {
            ImGui::Dummy(region);
            hovered_.reset();
            return;
        }

        float const width = static_cast<float>(picture.width);
        float const height = static_cast<float>(picture.height);
        float const fit_scale = std::min(region.x / width, region.y / height);
        if (fitted_)
        {
            scale_ = fit_scale;
            offset_ = ImVec2((region.x - width * scale_) / 2.0f, (region.y - height * scale_) / 2.0f);
        }

        // Lets the overlays drawn after the view take the mouse.
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##view", region, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        bool const hovered = ImGui::IsItemHovered();
        bool const active = ImGui::IsItemActive();
        ImGuiIO const& io = ImGui::GetIO();
        ImVec2 const mouse = io.MousePos;

        if (hovered and io.MouseWheel != 0.0f)
        {
            float const next = std::clamp(scale_ * std::pow(1.25f, io.MouseWheel), fit_scale * MIN_ZOOM_OF_FIT, MAX_ZOOM);
            ImVec2 const at(mouse.x - view_min_.x, mouse.y - view_min_.y);
            offset_ = ImVec2(at.x - (at.x - offset_.x) * next / scale_, at.y - (at.y - offset_.y) * next / scale_);
            scale_ = next;
            fitted_ = false;
        }
        if (active and ImGui::IsMouseDragging(ImGuiMouseButton_Right))
        {
            offset_ = ImVec2(offset_.x + io.MouseDelta.x, offset_.y + io.MouseDelta.y);
            fitted_ = false;
        }
        if (hovered and ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right))
        {
            fit();
            scale_ = fit_scale;
            offset_ = ImVec2((region.x - width * scale_) / 2.0f, (region.y - height * scale_) / 2.0f);
        }

        ImVec2 const origin = image_min();
        ImVec2 const end(origin.x + width * scale_, origin.y + height * scale_);
        float const split_x = origin.x + (end.x - origin.x) * split_;
        if (picture.before != 0 and hovered and ImGui::IsMouseClicked(ImGuiMouseButton_Left)
            and std::abs(mouse.x - split_x) < scaled(14.0f))
        {
            splitting_ = true;
        }
        if (splitting_)
        {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                split_ = std::clamp((mouse.x - origin.x) / std::max(end.x - origin.x, 1.0f), 0.02f, 0.98f);
            }
            else
            {
                splitting_ = false;
            }
        }
        bool const on_image = mouse.x >= origin.x and mouse.x < end.x and mouse.y >= origin.y and mouse.y < end.y;
        if (picking and not splitting_ and hovered and on_image and ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            boxing_ = true;
            box_from_ = mouse;
        }
        if (boxing_)
        {
            box_to_ = mouse;
            if (not ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                boxing_ = false;
                picked_ = std::array{in_frame(box_from_), in_frame(box_to_)};
                if (std::abs(box_to_.x - box_from_.x) < CLICK and std::abs(box_to_.y - box_from_.y) < CLICK)
                {
                    picked_ = std::array{in_frame(box_from_), in_frame(box_from_)};
                }
            }
        }

        hovered_.reset();
        if (hovered and on_image)
        {
            hovered_ = in_frame(mouse);
        }

        drawing->PushClipRect(view_min_, view_max_, true);
        drawing->AddImage(ImTextureRef(static_cast<ImTextureID>(picture.texture)), origin, end);
        if (picture.before != 0)
        {
            drawing->PushClipRect(view_min_, ImVec2(std::clamp(split_x, view_min_.x, view_max_.x), view_max_.y), true);
            drawing->AddImage(ImTextureRef(static_cast<ImTextureID>(picture.before)), origin, end);
            drawing->PopClipRect();
            float const middle = (std::max(origin.y, view_min_.y) + std::min(end.y, view_max_.y)) / 2.0f;
            drawing->AddLine(ImVec2(split_x, origin.y), ImVec2(split_x, end.y), IM_COL32(255, 255, 255, 255), scaled(2.0f));
            drawing->AddCircleFilled(ImVec2(split_x, middle), scaled(11.0f), IM_COL32(255, 255, 255, 255));
            ImVec2 const arrows = ImGui::CalcTextSize("<>");
            drawing->AddText(ImVec2(split_x - arrows.x / 2.0f, middle - arrows.y / 2.0f), IM_COL32(17, 17, 17, 255), "<>");
            float const top = std::max(origin.y, view_min_.y) + scaled(12.0f);
            tag(drawing, "Before", ImVec2(split_x - scaled(10.0f), top), true);
            tag(drawing, "After", ImVec2(split_x + scaled(10.0f), top), false);
        }
        if (boxing_)
        {
            drawing->AddRect(ImVec2(std::min(box_from_.x, box_to_.x), std::min(box_from_.y, box_to_.y)),
                             ImVec2(std::max(box_from_.x, box_to_.x), std::max(box_from_.y, box_to_.y)), IM_COL32(255, 255, 255, 255),
                             0.0f, 0, scaled(1.5f));
        }
        drawing->PopClipRect();
    }

    void LiveView::fit()
    {
        fitted_ = true;
    }

    void LiveView::one_to_one()
    {
        ImVec2 const region(view_max_.x - view_min_.x, view_max_.y - view_min_.y);
        scale_ = 1.0f;
        offset_ = ImVec2((region.x - static_cast<float>(picture_.width)) / 2.0f, (region.y - static_cast<float>(picture_.height)) / 2.0f);
        fitted_ = false;
    }

    std::optional<processing::Region> LiveView::visible() const
    {
        if (fitted_ or picture_.width == 0 or picture_.height == 0)
        {
            return std::nullopt;
        }
        processing::Point const a = in_frame(view_min_);
        processing::Point const b = in_frame(view_max_);
        double const width = picture_.width;
        double const height = picture_.height;
        double const x0 = std::clamp(std::min(a.x, b.x), 0.0, width);
        double const x1 = std::clamp(std::max(a.x, b.x), 0.0, width);
        double const y0 = std::clamp(std::min(a.y, b.y), 0.0, height);
        double const y1 = std::clamp(std::max(a.y, b.y), 0.0, height);
        if (x1 - x0 >= width and y1 - y0 >= height)
        {
            return std::nullopt;
        }
        return processing::Region{static_cast<uint32_t>(x0), static_cast<uint32_t>(y0), static_cast<uint32_t>(x1 - x0),
                                  static_cast<uint32_t>(y1 - y0)};
    }

    float LiveView::zoom() const
    {
        return scale_;
    }

    ImVec2 LiveView::view_min() const
    {
        return view_min_;
    }

    ImVec2 LiveView::view_max() const
    {
        return view_max_;
    }

    std::optional<processing::Point> LiveView::hovered() const
    {
        return hovered_;
    }

    std::optional<processing::Region> LiveView::take_picked(uint32_t small)
    {
        if (not picked_ or picture_.width == 0)
        {
            return std::nullopt;
        }
        auto const [a, b] = *picked_;
        picked_.reset();
        double left = std::min(a.x, b.x);
        double top = std::min(a.y, b.y);
        double right = std::max(a.x, b.x);
        double bottom = std::max(a.y, b.y);
        if (right - left < 2.0 and bottom - top < 2.0)
        {
            left -= small / 2.0;
            top -= small / 2.0;
            right = left + small;
            bottom = top + small;
        }
        double const width = picture_.width;
        double const height = picture_.height;
        left = std::clamp(left, 0.0, width - 1.0);
        top = std::clamp(top, 0.0, height - 1.0);
        right = std::clamp(right, left + 1.0, width);
        bottom = std::clamp(bottom, top + 1.0, height);
        return processing::Region{static_cast<uint32_t>(left), static_cast<uint32_t>(top), static_cast<uint32_t>(right - left),
                                  static_cast<uint32_t>(bottom - top)};
    }

    float LiveView::split() const
    {
        return split_;
    }
}
