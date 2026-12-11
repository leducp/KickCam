#include "kickcam/Parameters.h"

#include <algorithm>
#include <array>
#include <format>
#include <unordered_set>

namespace kickcam
{
    namespace
    {
        constexpr std::array<std::string_view, 4> DEVICE_PREFIXES{"Device", "Gev", "TL", "UserSet"};

        bool kept(genapi::Node& node)
        {
            if (dynamic_cast<genapi::Command*>(&node) != nullptr or dynamic_cast<genapi::Register*>(&node) != nullptr)
            {
                return false;
            }
            for (std::string_view prefix : DEVICE_PREFIXES)
            {
                if (node.name().starts_with(prefix))
                {
                    return false;
                }
            }
            auto access = node.access();
            return access and *access == genapi::Access::RW;
        }
    }

    result<Setting> setting_of(std::string_view text)
    {
        auto const equal = text.find('=');
        if (equal == std::string_view::npos or equal == 0)
        {
            return make_unexpected(Errc::invalid_value, std::format("{}: expected FEATURE=VALUE", text));
        }
        return Setting{std::string{text.substr(0, equal)}, std::string{text.substr(equal + 1)}};
    }

    std::vector<Setting> read_parameters(genapi::NodeMap& features)
    {
        std::vector<Setting> settings;
        auto const* root = features.get<genapi::Category>("Root");
        if (root == nullptr)
        {
            return settings;
        }
        struct Level
        {
            genapi::Category const* category;
            std::size_t next;
        };
        std::vector<Level> path{{root, 0}};
        std::unordered_set<genapi::Node const*> seen{root};
        while (not path.empty())
        {
            Level& level = path.back();
            if (level.next == level.category->features().size())
            {
                path.pop_back();
                continue;
            }
            genapi::Node* node = level.category->features()[level.next];
            ++level.next;
            if (not seen.insert(node).second)
            {
                continue;
            }
            if (auto const* sub = dynamic_cast<genapi::Category const*>(node))
            {
                path.push_back({sub, 0});
                continue;
            }
            if (not kept(*node))
            {
                continue;
            }
            auto text = genapi::to_text(*node);
            if (text and not text->contains('\n'))
            {
                settings.push_back({node->name(), std::move(*text)});
            }
        }
        return settings;
    }

    std::vector<Error> write_parameters(genapi::NodeMap& features, std::span<Setting const> settings)
    {
        std::vector<Setting const*> pending;
        for (Setting const& setting : settings)
        {
            pending.push_back(&setting);
        }
        std::vector<Error> errors;
        while (true)
        {
            errors.clear();
            std::vector<Setting const*> failed;
            for (Setting const* setting : pending)
            {
                if (auto written = genapi::set_from_text(features, setting->feature, setting->value); not written)
                {
                    failed.push_back(setting);
                    errors.push_back(std::move(written.error()));
                }
            }
            if (failed.empty() or failed.size() == pending.size())
            {
                return errors;
            }
            pending = std::move(failed);
        }
    }

    std::string format_settings(std::span<Setting const> settings)
    {
        std::string text;
        for (Setting const& setting : settings)
        {
            text += std::format("{}={}\n", setting.feature, setting.value);
        }
        return text;
    }

    result<std::vector<Setting>> parse_settings(std::string_view text)
    {
        std::vector<Setting> settings;
        std::size_t number = 0;
        while (not text.empty())
        {
            ++number;
            std::size_t const end = text.find('\n');
            std::string_view line = text.substr(0, end);
            text.remove_prefix(std::min(end, text.size() - 1) + 1);
            if (line.ends_with('\r'))
            {
                line.remove_suffix(1);
            }
            if (line.empty() or line.starts_with('#'))
            {
                continue;
            }
            auto setting = setting_of(line);
            if (not setting)
            {
                return make_unexpected(Errc::invalid_value, std::format("line {}: {}", number, setting.error().detail));
            }
            settings.push_back(std::move(*setting));
        }
        return settings;
    }
}
