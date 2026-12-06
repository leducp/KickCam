#include "Picker.h"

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

    void Picker::discover()
    {
        message_.clear();
        auto devices = gev::discover(timeout_);
        devices_.clear();
        if (devices)
        {
            devices_ = std::move(*devices);
        }
        else
        {
            message_ = std::format("GigE Vision discovery: {}", devices.error().message());
        }
#if defined(__linux__)
        auto sources = uvc::discover();
        sources_.clear();
        if (sources)
        {
            sources_ = std::move(*sources);
        }
        else
        {
            if (not message_.empty())
            {
                message_ += '\n';
            }
            message_ += std::format("UVC discovery: {}", sources.error().message());
        }
        auto cameras = playerone::discover();
        cameras_.clear();
        if (cameras)
        {
            cameras_ = std::move(*cameras);
        }
        else
        {
            if (not message_.empty())
            {
                message_ += '\n';
            }
            message_ += std::format("Player One discovery: {}", cameras.error().message());
        }
#endif
    }

    std::optional<tools::Found> Picker::draw()
    {
        if (frames_to_discovery_ == 0)
        {
            discover();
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
        if (devices_.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (auto const& device : devices_)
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
        if (sources_.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (std::size_t i = 0; i < sources_.size(); ++i)
        {
            bool first = true;
            for (std::size_t j = 0; j < i; ++j)
            {
                first = first and sources_[j].bus != sources_[i].bus;
            }
            if (not first)
            {
                continue;
            }
            ImGui::TextUnformatted(std::format("{}{}   {}", sources_[i].info.model, serial_of(sources_[i].info), sources_[i].bus).c_str());
            ImGui::Indent();
            for (std::size_t j = i; j < sources_.size(); ++j)
            {
                uvc::Discovered const& source = sources_[j];
                if (source.bus == sources_[i].bus
                    and ImGui::Selectable(std::format("{}   {}##{}", source.source, source.id, source.id).c_str()))
                {
                    chosen = source;
                }
            }
            ImGui::Unindent();
        }

        ImGui::SeparatorText("Player One");
        if (cameras_.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (auto const& camera : cameras_)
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
