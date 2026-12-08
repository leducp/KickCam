#include <array>
#include <string_view>

#include "kickcam/bytes.h"
#include "realsense/Features.h"

namespace kickcam::realsense
{
    namespace
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        constexpr FeatureVisibility EXPERT = FeatureVisibility::expert;
        constexpr uint32_t MAINBOARD = 0;
        constexpr uint32_t PROJECTOR = 1;

        result<uint32_t> register_of(uvc::Registers& registers, std::string_view name)
        {
            std::array<uint8_t, 4> bytes{};
            auto done = registers.read(registers.address(name), bytes);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            return load<std::endian::little, uint32_t>(bytes.data());
        }
    }

    Features::Features(Xu& xu, uvc::Registers& registers, Facts facts)
        : xu_{xu}
        , registers_{registers}
        , facts_{std::move(facts)}
    {
        if (not facts_.firmware.empty())
        {
            registers.add({.name = "DeviceFirmwareVersion", .kind = FeatureKind::string, .category = "DeviceControl", .access = RO,
                           .constant = facts_.firmware});
        }
        std::array<uint8_t, 2> length{};
        if (xu_.query(DEPTH_UNIT, selector::TEMPERATURES, request::GET_LEN, length) and load<std::endian::little, uint16_t>(length.data()) == 4)
        {
            registers.add({.name = "DeviceTemperatureSelector", .kind = FeatureKind::enumeration, .category = "DeviceControl", .visibility = EXPERT,
                           .entries = {{"Mainboard", MAINBOARD}, {"Projector", PROJECTOR}}, .selected = {"DeviceTemperature"},
                           .get = [this] { return int64_t{selector_}; },
                           .set = [this](int64_t value) -> result<void>
                           {
                               if (value != MAINBOARD and value != PROJECTOR)
                               {
                                   return make_unexpected(Errc::out_of_range);
                               }
                               selector_ = static_cast<uint32_t>(value);
                               return {};
                           }});
            registers.add({.name = "DeviceTemperature", .kind = FeatureKind::floating, .category = "DeviceControl", .access = RO, .visibility = EXPERT,
                           .unit = "C",
                           .get_float = [this] { return temperature(); }});
        }
        if (facts_.depth.empty())
        {
            return;
        }

        for (auto const& [name, entry] : {std::pair{"Scan3dDistanceUnit", "Millimeter"}, {"Scan3dOutputMode", "ProjectedC"}})
        {
            registers.add({.name = name, .kind = FeatureKind::enumeration, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                           .entries = {{entry, 0}}, .constant = "0"});
        }
        registers.add({.name = "Scan3dCoordinateSelector", .kind = FeatureKind::enumeration, .category = "Scan3dControl", .access = RO,
                       .visibility = EXPERT, .entries = {{"CoordinateC", 0}},
                       .selected = {"Scan3dCoordinateScale", "Scan3dCoordinateOffset", "Scan3dInvalidDataFlag", "Scan3dInvalidDataValue"},
                       .constant = "0"});
        registers.add({.name = "Scan3dCoordinateScale", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .get_float = [this] { return double{facts_.coordinate_scale}; }});
        registers.add({.name = "Scan3dCoordinateOffset", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .constant = "0"});
        registers.add({.name = "Scan3dInvalidDataFlag", .kind = FeatureKind::boolean, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .constant = "true"});
        registers.add({.name = "Scan3dInvalidDataValue", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .constant = "0"});
        registers.add({.name = "Scan3dFocalLength", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .unit = "Pixel", .get_float = [this] { return intrinsic([](Intrinsics const& mode) { return double{mode.fx}; }); }});
        registers.add({.name = "Scan3dAspectRatio", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .get_float = [this] { return intrinsic([](Intrinsics const& mode) { return double{mode.fy} / mode.fx; }); }});
        registers.add({.name = "Scan3dPrincipalPointU", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .unit = "Pixel", .get_float = [this] { return intrinsic([](Intrinsics const& mode) { return double{mode.ppx}; }); }});
        registers.add({.name = "Scan3dPrincipalPointV", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .unit = "Pixel", .get_float = [this] { return intrinsic([](Intrinsics const& mode) { return double{mode.ppy}; }); }});
        registers.add({.name = "Scan3dBaseline", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = RO, .visibility = EXPERT,
                       .unit = "m", .get_float = [this] { return double{facts_.baseline}; }});
    }

    result<double> Features::temperature()
    {
        // D455 temperature bytes are signed: projector valid, mainboard valid, projector C, mainboard C.
        std::array<uint8_t, 4> readings{};
        auto done = xu_.query(DEPTH_UNIT, selector::TEMPERATURES, request::GET_CUR, readings);
        if (not done)
        {
            return std::unexpected(mapped(done.error().code));
        }
        std::size_t valid = 1;
        if (selector_ == PROJECTOR)
        {
            valid = 0;
        }
        if (readings[valid] == 0)
        {
            return make_unexpected(Errc::not_available);
        }
        return static_cast<double>(static_cast<int8_t>(readings[valid + 2]));
    }

    result<double> Features::intrinsic(double (*of)(Intrinsics const&))
    {
        auto width = register_of(registers_, "Width");
        auto height = width.and_then([&](uint32_t) { return register_of(registers_, "Height"); });
        if (not height)
        {
            return std::unexpected(height.error());
        }
        for (Intrinsics const& mode : facts_.depth)
        {
            if (mode.width == *width and mode.height == *height)
            {
                return of(mode);
            }
        }
        return make_unexpected(Errc::not_available);
    }

    void Features::update(Facts facts)
    {
        facts_ = std::move(facts);
    }
}
