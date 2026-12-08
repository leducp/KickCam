#include <format>
#include <tuple>

#include "RegisterHelpers.h"

namespace kickcam
{
    uint32_t round_down(uint32_t value, uint32_t step)
    {
        return value / step * step;
    }

    std::string register_xml(std::string_view tag, std::string_view name, std::string_view space, uint64_t address, int length,
                             std::string_view access, std::string_view tail)
    {
        return std::format(R"(    <{0} Name="{1}"{2}>
        <Address>0x{3:04X}</Address>
        <Length>{4}</Length>
        <AccessMode>{5}</AccessMode>
        <pPort>Device</pPort>
        <Cachable>NoCache</Cachable>
{6}    </{0}>
)", tag, name, space, address, length, access, tail);
    }

    result<void> place(uint32_t& field, int64_t value, int64_t minimum, int64_t step, int64_t other, int64_t limit)
    {
        if (value < minimum or value % step != 0 or value + other > limit)
        {
            return make_unexpected(Errc::out_of_range);
        }
        field = static_cast<uint32_t>(value);
        return {};
    }

    std::function<result<void>(int64_t)> choice(std::function<void(bool)> apply)
    {
        return [apply = std::move(apply)](int64_t value) -> result<void>
               {
                   if (value < 0 or value > 1)
                   {
                       return make_unexpected(Errc::invalid_value);
                   }
                   apply(value == 1);
                   return {};
               };
    }

    void add_identity(VirtualRegisters& registers, std::string const& vendor, std::string const& model, std::string const& serial,
                      std::string const& firmware)
    {
        constexpr FeatureVisibility BEGINNER = FeatureVisibility::beginner;
        for (auto const& [name, value, visibility] : {std::tuple{"DeviceVendorName", vendor, BEGINNER}, {"DeviceModelName", model, BEGINNER},
                                                      {"DeviceSerialNumber", serial, FeatureVisibility::expert}, {"DeviceFirmwareVersion", firmware, BEGINNER}})
        {
            registers.add({.name = name, .kind = FeatureKind::string, .category = "DeviceControl", .access = genapi::Access::RO, .visibility = visibility,
                           .constant = value});
        }
    }

    void add_binning(VirtualRegisters& registers, uint32_t& binning, uint32_t maximum, std::function<void()> changed)
    {
        for (std::string axis : {"Horizontal", "Vertical"})
        {
            registers.add({.name = "Binning" + axis, .kind = FeatureKind::integer, .category = "ImageFormatControl", .visibility = FeatureVisibility::expert,
                           .stream_locked = true, .min = "1", .max = std::to_string(maximum), .inc = "1",
                           .get = [&binning] { return int64_t{binning}; },
                           .set = [&binning, maximum, changed](int64_t value) -> result<void>
                           {
                               if (value < 1 or value > maximum)
                               {
                                   return make_unexpected(Errc::out_of_range);
                               }
                               binning = static_cast<uint32_t>(value);
                               changed();
                               return {};
                           }});
        }
    }

    void add_acquisition_mode(VirtualRegisters& registers, bool& single_frame)
    {
        registers.add({.name = "AcquisitionMode", .kind = FeatureKind::enumeration, .category = "AcquisitionControl", .stream_locked = true,
                       .entries = {{"Continuous", 0}, {"SingleFrame", 1}},
                       .get = [&single_frame] { return int64_t{single_frame}; },
                       .set = choice([&single_frame](bool on) { single_frame = on; })});
    }
}
