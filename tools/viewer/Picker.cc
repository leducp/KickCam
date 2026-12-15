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

    std::optional<Discovered> Picker::draw()
    {
        if (frames_to_discovery_ == 0)
        {
            found_ = discover(timeout_);
            found_.cameras.push_back(fake_camera());
            message_.clear();
            for (Error const& error : found_.errors)
            {
                if (not message_.empty())
                {
                    message_ += '\n';
                }
                message_ += error.message();
            }
        }
        if (frames_to_discovery_ >= 0)
        {
            --frames_to_discovery_;
        }

        std::optional<Discovered> chosen;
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
        ImGui::Separator();
        if (found_.cameras.empty())
        {
            ImGui::TextDisabled("none found");
        }
        for (Discovered const& camera : found_.cameras)
        {
            std::string name = name_of(camera.info);
            if (not camera.source.empty())
            {
                name = camera.source;
            }
            std::string const label = std::format("{}{}   {}##{}", name, serial_of(camera.info), camera.location, camera.spec);
            if (ImGui::Selectable(label.c_str()))
            {
                chosen = camera;
            }
        }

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
