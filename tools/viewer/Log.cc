#include "Log.h"

#include <format>
#include <utility>

#include "imgui.h"

namespace kickcam::viewer
{
    namespace
    {
        constexpr std::size_t LINES = 500;
    }

    void Log::info(std::string text, std::string key)
    {
        add(std::move(text), std::move(key), false);
    }

    void Log::error(std::string text, std::string key)
    {
        latest_error_ = text;
        add(std::move(text), std::move(key), true);
    }

    std::string const& Log::latest_error() const
    {
        return latest_error_;
    }

    void Log::add(std::string text, std::string key, bool error)
    {
        if (key.empty())
        {
            key = text;
        }
        auto const now = steady_clock::now();
        if (not lines_.empty() and lines_.back().key == key and lines_.back().error == error)
        {
            Line& last = lines_.back();
            last.time = now;
            last.text = std::move(text);
            ++last.repeats;
            return;
        }
        if (lines_.size() == LINES)
        {
            lines_.pop_front();
        }
        lines_.push_back({now, std::move(text), std::move(key), error, 1});
    }

    void Log::draw()
    {
        ImGui::BeginDisabled(lines_.empty());
        if (ImGui::Button("Clear"))
        {
            lines_.clear();
            latest_error_.clear();
        }
        ImGui::EndDisabled();
        ImGui::BeginChild("lines", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        for (Line const& line : lines_)
        {
            std::string text = std::format("{:10.3f}  {}", std::chrono::duration<double>(line.time - start_).count(), line.text);
            if (line.repeats > 1)
            {
                text += std::format(" (x{})", line.repeats);
            }
            if (line.error)
            {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", text.c_str());
            }
            else
            {
                ImGui::TextUnformatted(text.c_str());
            }
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
        {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }
}
