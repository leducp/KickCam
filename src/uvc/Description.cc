#include <algorithm>
#include <cassert>
#include <format>
#include <set>
#include <string_view>
#include <vector>

#include "Text.h"
#include "kickcam/PixelFormat.h"
#include "uvc/Registers.h"

namespace kickcam::uvc
{
    namespace
    {
        std::string unique(std::string const& name, std::set<std::string>& taken, VirtualRegisters const* device = nullptr)
        {
            std::string candidate = name;
            for (int n = 2; taken.contains(candidate) or (device != nullptr and device->contains(candidate)); ++n)
            {
                candidate = name + std::to_string(n);
            }
            taken.insert(candidate);
            return candidate;
        }

        std::string sfnc_name(Meaning meaning)
        {
            switch (meaning)
            {
                case Meaning::exposure_time_100us:
                case Meaning::exposure_time_us:    { return "ExposureTime"; }
                case Meaning::exposure_auto:
                case Meaning::exposure_auto_bool:  { return "ExposureAuto"; }
                case Meaning::gain:                { return "Gain"; }
                case Meaning::gain_auto:           { return "GainAuto"; }
                case Meaning::white_balance_auto:  { return "BalanceWhiteAuto"; }
                case Meaning::gamma_x100:          { return "Gamma"; }
                case Meaning::focus_auto:          { return "FocusAuto"; }
                case Meaning::iris_x100:           { return "Aperture"; }
                case Meaning::none:                { break; }
            }
            return {};
        }

        bool has_entry(Control const& control, int64_t index)
        {
            for (MenuEntry const& entry : control.entries)
            {
                if (entry.index == index)
                {
                    return true;
                }
            }
            return false;
        }

        std::vector<FeatureEntry> entries_of(Control const& control)
        {
            std::vector<FeatureEntry> entries;
            std::set<std::string> taken;
            switch (control.meaning)
            {
                case Meaning::gain_auto:
                case Meaning::white_balance_auto:
                case Meaning::exposure_auto_bool:
                case Meaning::focus_auto:
                {
                    assert(control.type == ControlType::boolean);
                    entries.push_back({"Off", 0});
                    entries.push_back({"Continuous", 1});
                    return entries;
                }
                case Meaning::exposure_auto:
                {
                    assert(control.type == ControlType::menu);
                    taken = {"Off", "Continuous"};
                    if (has_entry(control, exposure_mode::MANUAL))
                    {
                        entries.push_back({"Off", exposure_mode::MANUAL});
                    }
                    int64_t continuous = exposure_mode::AUTO;
                    if (has_entry(control, exposure_mode::APERTURE_PRIORITY))
                    {
                        continuous = exposure_mode::APERTURE_PRIORITY;
                    }
                    if (has_entry(control, continuous))
                    {
                        entries.push_back({"Continuous", continuous});
                    }
                    // Keep device labels for other modes so every reported value can be read.
                    for (MenuEntry const& entry : control.entries)
                    {
                        if (entry.index != exposure_mode::MANUAL and entry.index != continuous)
                        {
                            entries.push_back({unique(identifier(entry.name, "Value"), taken), entry.index, entry.name});
                        }
                    }
                    return entries;
                }
                default:
                {
                    break;
                }
            }
            for (MenuEntry const& entry : control.entries)
            {
                if (control.type == ControlType::integer_menu)
                {
                    std::string number = std::to_string(entry.value);
                    if (entry.value < 0)
                    {
                        number = "Minus" + std::to_string(0 - static_cast<uint64_t>(entry.value));
                    }
                    entries.push_back({unique("Value" + number, taken), entry.index});
                }
                else
                {
                    entries.push_back({unique(identifier(entry.name, "Value"), taken), entry.index, entry.name});
                }
            }
            return entries;
        }

        std::vector<std::string> const CATEGORIES
        {
            "DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl", "OpticControl", "TransportLayerControl", "UvcControl",
        };
    }

    std::string pixel_format_name(uint32_t value)
    {
        switch (value)
        {
            case pfnc::Mono8:                         { return "Mono8"; }
            case pfnc::Mono16:                        { return "Mono16"; }
            case pfnc::BayerGR8:                      { return "BayerGR8"; }
            case pfnc::BayerRG8:                      { return "BayerRG8"; }
            case pfnc::BayerGB8:                      { return "BayerGB8"; }
            case pfnc::BayerBG8:                      { return "BayerBG8"; }
            case pfnc::BayerGR12:                     { return "BayerGR12"; }
            case pfnc::BayerRG12:                     { return "BayerRG12"; }
            case pfnc::BayerGB12:                     { return "BayerGB12"; }
            case pfnc::BayerBG12:                     { return "BayerBG12"; }
            case pfnc::BayerGR16:                     { return "BayerGR16"; }
            case pfnc::BayerRG16:                     { return "BayerRG16"; }
            case pfnc::BayerGB16:                     { return "BayerGB16"; }
            case pfnc::BayerBG16:                     { return "BayerBG16"; }
            case pfnc::BayerGR12Packed:               { return "BayerGR12Packed"; }
            case pfnc::BayerRG12Packed:               { return "BayerRG12Packed"; }
            case pfnc::BayerGB12Packed:               { return "BayerGB12Packed"; }
            case pfnc::BayerBG12Packed:               { return "BayerBG12Packed"; }
            case pfnc::RGB8:                          { return "RGB8"; }
            case pfnc::BGR8:                          { return "BGR8"; }
            case pfnc::YCbCr601_422_8:                { return "YCbCr601_422_8"; }
            case pfnc::YCbCr601_422_8_CbYCrY:         { return "YCbCr601_422_8_CbYCrY"; }
            case pfnc::YCbCr420_8_YY_CbCr_Semiplanar: { return "YCbCr420_8_YY_CbCr_Semiplanar"; }
            case pfnc::Coord3D_C16:                   { return "Coord3D_C16"; }
            case pfnc::JPEG:                          { return "JPEG"; }
            default:                                  { return std::format("PixelFormat{:08X}", value); }
        }
    }

    std::string Registers::xml(std::vector<std::string> const& categories) const
    {
        std::vector<std::string> all = CATEGORIES;
        all.insert(all.end(), categories.begin(), categories.end());
        return VirtualRegisters::xml(model_.info.model, model_.info.vendor, all);
    }

    void Registers::add_controls(std::vector<Control> const& controls, std::string const& category, Controls& io)
    {
        std::set<std::string> taken{CATEGORIES.begin(), CATEGORIES.end()};
        taken.insert({"Root", "Device", category});
        taken.insert(model_.reserved.begin(), model_.reserved.end());
        // The TSTC USB20 WEB CAMERA lists pan, tilt and zoom but fails every read of them. A busy control stays.
        std::vector<bool> readable(controls.size(), true);
        for (std::size_t i = 0; i < controls.size(); ++i)
        {
            Control const& control = controls[i];
            if (control.write_only or control.type == ControlType::button)
            {
                continue;
            }
            auto value = io.get_control(i);
            readable[i] = value or value.error() == Errc::busy;
        }

        std::vector<std::string> names(controls.size());
        for (bool sfnc : {true, false})
        {
            for (std::size_t i = 0; i < controls.size(); ++i)
            {
                Control const& control = controls[i];
                if (not readable[i] or (control.meaning != Meaning::none) != sfnc)
                {
                    continue;
                }
                std::string preferred = sfnc_name(control.meaning);
                if (not sfnc)
                {
                    preferred = identifier(control.name, "Uvc");
                }
                names[i] = unique(preferred, taken, this);
            }
        }

        for (std::size_t i = 0; i < controls.size(); ++i)
        {
            if (not readable[i])
            {
                continue;
            }
            Control const& control = controls[i];
            VirtualFeature feature{.name = names[i], .kind = FeatureKind::integer, .category = "AnalogControl", .display_name = control.name,
                                   .is_signed = control.type != ControlType::bitmask,
                                   .locked = [this, &io, i, meaning = control.meaning] { return mapped(control_locked(io, i, meaning), Errc::not_readable); },
                                   .get = [&io, i] { return mapped(io.get_control(i), Errc::not_readable); },
                                   // The D455 returns EACCES for colour gain under auto exposure.
                                   .set = [&io, i](int64_t value) { return mapped(io.set_control(i, value), Errc::locked); }};
            switch (control.meaning)
            {
                case Meaning::exposure_time_100us:
                case Meaning::exposure_time_us:
                case Meaning::exposure_auto:
                case Meaning::exposure_auto_bool: { feature.category = "AcquisitionControl"; break; }
                case Meaning::focus_auto:
                case Meaning::iris_x100:          { feature.category = "OpticControl"; break; }
                case Meaning::white_balance_auto: { feature.visibility = FeatureVisibility::expert; break; }
                case Meaning::none:               { feature.category = category; feature.custom = true; break; }
                default:                          { break; }
            }
            if (control.type == ControlType::integer64)
            {
                feature.length = 8;
            }
            if (control.read_only)
            {
                feature.access = genapi::Access::RO;
            }
            if (control.write_only or control.type == ControlType::button)
            {
                feature.access = genapi::Access::WO;
            }

            bool const as_enumeration = control.type == ControlType::boolean and control.meaning != Meaning::none;
            if (control.type == ControlType::menu or control.type == ControlType::integer_menu or as_enumeration)
            {
                feature.kind = FeatureKind::enumeration;
                feature.entries = entries_of(control);
                if (feature.entries.empty())
                {
                    continue;
                }
            }
            else if (control.type == ControlType::boolean)
            {
                feature.kind = FeatureKind::boolean;
            }
            else if (control.type == ControlType::button)
            {
                feature.kind = FeatureKind::command;
            }
            else
            {
                feature.min = std::to_string(control.minimum);
                feature.max = std::to_string(control.maximum);
                feature.inc = std::to_string(std::max<int64_t>(control.step, 1));
                switch (control.meaning)
                {
                    case Meaning::exposure_time_100us:
                    {
                        feature.formula_to = "ROUND(FROM / 100)";
                        feature.formula_from = "TO * 100";
                        feature.unit = "us";
                        break;
                    }
                    case Meaning::exposure_time_us:
                    {
                        feature.formula_to = "ROUND(FROM)";
                        feature.formula_from = "TO";
                        feature.unit = "us";
                        break;
                    }
                    case Meaning::gain:
                    {
                        feature.formula_to = "ROUND(FROM)";
                        feature.formula_from = "TO";
                        feature.description = "In device units, not dB.";
                        break;
                    }
                    case Meaning::gamma_x100:
                    case Meaning::iris_x100:
                    {
                        feature.formula_to = "ROUND(FROM * 100)";
                        feature.formula_from = "TO / 100";
                        break;
                    }
                    default:
                    {
                        break;
                    }
                }
                assert(feature.formula_to.empty() or control.type == ControlType::integer or control.type == ControlType::integer64);
            }
            add(std::move(feature));
        }
    }
}
