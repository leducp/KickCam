#include "Picker.h"

#include <algorithm>
#include <format>

#include "imgui.h"

namespace kickcam::viewer
{
    namespace
    {
        std::string serial_of(DeviceInfo const& info)
        {
            if (info.serial.empty())
            {
                return {};
            }
            return "   serial " + info.serial;
        }
    }

    Picker::Picker(milliseconds timeout)
        : timeout_{timeout}
    {
    }

    void Picker::set_message(std::string message)
    {
        message_ = std::move(message);
    }

    std::optional<tools::Found> Picker::draw()
    {
        if (frames_to_discovery_ == 0)
        {
            found_ = tools::discover_all(timeout_);
            message_ = found_.errors;
        }
        if (frames_to_discovery_ >= 0)
        {
            --frames_to_discovery_;
        }

        std::optional<tools::Found> chosen;
        ImGui::SeparatorText("Cameras");
        if (frames_to_discovery_ >= 0)
        {
            ImGui::TextDisabled("discovering...");
            return chosen;
        }
        if (ImGui::Button("Discover"))
        {
            frames_to_discovery_ = 1;
        }

        ImGui::SeparatorText("GigE Vision");
        if (found_.devices.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (auto const& device : found_.devices)
        {
            std::string const label = std::format("{} {}{}   {}##{}", device.info.vendor, device.info.model, serial_of(device.info),
                                                  to_string(device.control.address), to_string(device.mac));
            if (ImGui::Selectable(label.c_str()))
            {
                chosen = device;
            }
        }

#if defined(__linux__)
        // Grouped by physical device: the sources of a bus, in node order.
        ImGui::SeparatorText("UVC");
        if (found_.sources.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (std::size_t i = 0; i < found_.sources.size(); ++i)
        {
            bool first = true;
            for (std::size_t j = 0; j < i; ++j)
            {
                first = first and found_.sources[j].bus != found_.sources[i].bus;
            }
            if (not first)
            {
                continue;
            }
            ImGui::TextUnformatted(std::format("{}{}   {}", found_.sources[i].info.model, serial_of(found_.sources[i].info),
                                               found_.sources[i].bus).c_str());
            ImGui::Indent();
            for (std::size_t j = i; j < found_.sources.size(); ++j)
            {
                uvc::Discovered const& source = found_.sources[j];
                if (source.bus == found_.sources[i].bus
                    and ImGui::Selectable(std::format("{}   {}##{}", source.source, source.id, source.id).c_str()))
                {
                    chosen = source;
                    auto const claimed = std::ranges::find(found_.claimed, source.id, &realsense::Discovered::id);
                    if (claimed != found_.claimed.end())
                    {
                        chosen = *claimed;
                    }
                }
            }
            ImGui::Unindent();
        }

        ImGui::SeparatorText("Player One");
        if (found_.cameras.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (auto const& camera : found_.cameras)
        {
            std::string const label = std::format("{} {}{}   {}##{}", camera.info.vendor, camera.info.model, serial_of(camera.info), camera.bus,
                                                  camera.id);
            if (ImGui::Selectable(label.c_str()))
            {
                chosen = camera;
            }
        }

        ImGui::SeparatorText("USB3 Vision");
        if (found_.usb3.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (auto const& camera : found_.usb3)
        {
            std::string const label = std::format("{} {}{}   {}##{}", camera.info.vendor, camera.info.model, serial_of(camera.info), camera.bus,
                                                  camera.id);
            if (ImGui::Selectable(label.c_str()))
            {
                chosen = camera;
            }
        }
#endif

        if (not message_.empty())
        {
            ImGui::Separator();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", message_.c_str());
            ImGui::PopTextWrapPos();
        }
        return chosen;
    }
}
