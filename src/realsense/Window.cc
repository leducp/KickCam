#include <bit>
#include <format>

#include "XmlWriter.h"
#include "kickcam/bytes.h"
#include "realsense/Window.h"
#include "uvc/Registers.h"

namespace kickcam::realsense
{
    namespace
    {
        constexpr uint32_t MAINBOARD = 0;
        constexpr uint32_t PROJECTOR = 1;

        result<uint32_t> register_of(genapi::Port& port, uint64_t address)
        {
            std::array<uint8_t, 4> bytes{};
            auto done = port.read(address, bytes);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            return load<std::endian::little, uint32_t>(bytes.data());
        }

        void constant_enumeration(std::string& xml, std::string_view name, std::string_view entry)
        {
            xml += std::format(R"(    <Enumeration Name="{}">
        <ImposedAccessMode>RO</ImposedAccessMode>
        <EnumEntry Name="{}">
            <Value>0</Value>
        </EnumEntry>
        <Value>0</Value>
    </Enumeration>
)", name, entry);
        }

        void constant_float(std::string& xml, std::string_view name, double value, std::string_view unit)
        {
            xml += std::format(R"(    <Float Name="{}">
        <ImposedAccessMode>RO</ImposedAccessMode>
        <Value>{}</Value>
        <Unit>{}</Unit>
    </Float>
)", name, value, unit);
        }

        void register_float(std::string& xml, std::string_view name, uint64_t address, std::string_view unit)
        {
            std::string const reg = std::format("RealSense_{}Reg", name);
            xml += std::format(R"(    <Float Name="{}">
        <pValue>{}</pValue>
        <Unit>{}</Unit>
    </Float>
)", name, reg, unit);
            float_reg(xml, reg, address, "RO");
        }
    }

    Window::Window(Xu& xu, genapi::Port& node, Facts facts)
        : xu_{xu}
        , node_{node}
        , facts_{std::move(facts)}
    {
        std::array<uint8_t, 2> length{};
        if (xu_.query(DEPTH_UNIT, selector::TEMPERATURES, request::GET_LEN, length))
        {
            temperatures_ = load<std::endian::little, uint16_t>(length.data()) == 4;
        }
    }

    result<void> Window::read(uint64_t address, std::span<uint8_t> data)
    {
        if (address == window::TEMPERATURE_SELECTOR and temperatures_)
        {
            if (data.size() != 4)
            {
                return make_unexpected(Errc::invalid_address);
            }
            store<std::endian::little>(data, selector_);
            return {};
        }
        if (data.size() != 8)
        {
            return make_unexpected(Errc::invalid_address);
        }
        auto value = value_at(address);
        if (not value)
        {
            return std::unexpected(value.error());
        }
        store<std::endian::little>(data, std::bit_cast<uint64_t>(*value));
        return {};
    }

    result<double> Window::value_at(uint64_t address)
    {
        if (address == window::TEMPERATURE and temperatures_)
        {
            // {projector valid, mainboard valid, projector C, mainboard C}, the readings as int8.
            std::array<uint8_t, 4> readings{};
            auto done = xu_.query(DEPTH_UNIT, selector::TEMPERATURES, request::GET_CUR, readings);
            if (not done)
            {
                return std::unexpected(mapped(done.error()));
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
        bool const per_mode = address == window::FOCAL_LENGTH or address == window::PRINCIPAL_POINT_U
                            or address == window::PRINCIPAL_POINT_V;
        if (facts_.depth.empty() or not (per_mode or address == window::COORDINATE_SCALE or address == window::BASELINE))
        {
            return make_unexpected(Errc::invalid_address);
        }
        if (address == window::COORDINATE_SCALE)
        {
            return facts_.coordinate_scale;
        }
        if (address == window::BASELINE)
        {
            return facts_.baseline;
        }
        auto width = register_of(node_, uvc::address::WIDTH);
        auto height = width.and_then([&](uint32_t) { return register_of(node_, uvc::address::HEIGHT); });
        if (not height)
        {
            return std::unexpected(height.error());
        }
        for (Intrinsics const& mode : facts_.depth)
        {
            if (mode.width != *width or mode.height != *height)
            {
                continue;
            }
            switch (address)
            {
                case window::FOCAL_LENGTH:      { return mode.fx; }
                case window::PRINCIPAL_POINT_U: { return mode.ppx; }
                default:                        { return mode.ppy; }
            }
        }
        return make_unexpected(Errc::not_available);
    }

    result<void> Window::write(uint64_t address, std::span<uint8_t const> data)
    {
        if (address != window::TEMPERATURE_SELECTOR or not temperatures_ or data.size() != 4)
        {
            return make_unexpected(Errc::not_writable);
        }
        uint32_t const value = load<std::endian::little, uint32_t>(data.data());
        if (value != MAINBOARD and value != PROJECTOR)
        {
            return make_unexpected(Errc::out_of_range);
        }
        selector_ = value;
        return {};
    }

    void Window::update(Facts facts)
    {
        facts_ = std::move(facts);
    }

    uvc::Extension Window::extension(std::size_t controls) const
    {
        uvc::Extension extension{controls, "RealSenseControl", {}, {}, {}};
        std::string& xml = extension.nodes;
        if (not facts_.firmware.empty())
        {
            extension.device_control.push_back("DeviceFirmwareVersion");
            string_node(xml, "DeviceFirmwareVersion", facts_.firmware);
        }
        if (temperatures_)
        {
            extension.device_control.push_back("DeviceTemperatureSelector");
            extension.device_control.push_back("DeviceTemperature");
            enumeration(xml, "DeviceTemperatureSelector", "        <pSelected>DeviceTemperature</pSelected>\n",
                        {{"Mainboard", "", MAINBOARD}, {"Projector", "", PROJECTOR}}, "RealSense_DeviceTemperatureSelectorReg");
            int_reg(xml, "RealSense_DeviceTemperatureSelectorReg", window::TEMPERATURE_SELECTOR, 4, "RW", false);
            register_float(xml, "DeviceTemperature", window::TEMPERATURE, "C");
        }
        if (facts_.depth.empty())
        {
            return extension;
        }

        extension.categories.push_back("Scan3dControl");
        category(xml, "Scan3dControl", {"Scan3dDistanceUnit", "Scan3dOutputMode", "Scan3dCoordinateSelector", "Scan3dCoordinateScale",
                                        "Scan3dInvalidDataFlag", "Scan3dInvalidDataValue", "Scan3dFocalLength", "Scan3dPrincipalPointU",
                                        "Scan3dPrincipalPointV", "Scan3dBaseline"});
        constant_enumeration(xml, "Scan3dDistanceUnit", "Millimeter");
        constant_enumeration(xml, "Scan3dOutputMode", "RectifiedC");
        constant_enumeration(xml, "Scan3dCoordinateSelector", "CoordinateC");
        register_float(xml, "Scan3dCoordinateScale", window::COORDINATE_SCALE, "mm");
        xml += R"(    <Boolean Name="Scan3dInvalidDataFlag">
        <ImposedAccessMode>RO</ImposedAccessMode>
        <Value>true</Value>
    </Boolean>
)";
        constant_float(xml, "Scan3dInvalidDataValue", 0.0, "mm");
        register_float(xml, "Scan3dFocalLength", window::FOCAL_LENGTH, "pixel");
        register_float(xml, "Scan3dPrincipalPointU", window::PRINCIPAL_POINT_U, "pixel");
        register_float(xml, "Scan3dPrincipalPointV", window::PRINCIPAL_POINT_V, "pixel");
        register_float(xml, "Scan3dBaseline", window::BASELINE, "mm");
        return extension;
    }
}
