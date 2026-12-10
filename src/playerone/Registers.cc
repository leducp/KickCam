#include <algorithm>
#include <array>
#include <format>

#include "RegisterHelpers.h"
#include "kickcam/bytes.h"
#include "playerone/Program.h"
#include "playerone/Registers.h"
#include "uvc/Registers.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        constexpr FeatureVisibility EXPERT = FeatureVisibility::expert;
        constexpr int64_t THROUGHPUT_STEP = LINK_RATE / 100;
        constexpr double SHORT_EXPOSURE_MAX = LONG_EXPOSURE - 1.0; // us

        std::string number(double value)
        {
            return std::format("{}", value);
        }

        std::function<result<void>(double)> within(double& field, double minimum, double maximum)
        {
            return [&field, minimum, maximum](double value) -> result<void>
                   {
                       if (not (value >= minimum and value <= maximum))
                       {
                           return make_unexpected(Errc::out_of_range);
                       }
                       field = value;
                       return {};
                   };
        }
    }

    Registers::Registers(Model const& model, VendorRequests& requests, Identity const& identity)
        : VirtualRegisters{"PlayerOne"}
        , model_{model}
        , requests_{requests}
        , settings_{defaults(model)}
    {
        Settings& s = settings_;
        add_identity(*this, identity.vendor, identity.model, identity.serial, identity.firmware);
        add({.name = "DeviceTemperatureSelector", .kind = FeatureKind::enumeration, .category = "DeviceControl", .access = RO, .visibility = EXPERT,
             .entries = {{"Sensor", 0}}, .selected = {"DeviceTemperature"}, .constant = "0"});
        add({.name = "DeviceTemperature", .kind = FeatureKind::integer, .category = "DeviceControl", .access = RO, .visibility = EXPERT, .is_signed = true,
             .unit = "C", .formula_to = "ROUND(FROM * 10)", .formula_from = "TO / 10",
             .get = [this]() -> result<int64_t>
             {
                 std::array<uint8_t, 8> temperatures{};
                 auto done = requests_.read(TEMPERATURES, temperatures);
                 if (not done)
                 {
                     return std::unexpected(done.error());
                 }
                 return static_cast<int16_t>(load<std::endian::little, uint16_t>(temperatures.data()));
             }});
        add({.name = "DeviceLinkThroughputLimitMode", .kind = FeatureKind::enumeration, .category = "DeviceControl", .access = RO, .visibility = EXPERT,
             .entries = {{"On", 1}}, .constant = "1"});
        add({.name = "DeviceLinkThroughputLimit", .kind = FeatureKind::integer, .category = "DeviceControl", .visibility = EXPERT, .stream_locked = true,
             .min = std::to_string(THROUGHPUT_MIN * THROUGHPUT_STEP), .max = std::to_string(100 * THROUGHPUT_STEP),
             .inc = std::to_string(THROUGHPUT_STEP), .unit = "Bps",
             .get = [&s] { return s.throughput * THROUGHPUT_STEP; },
             .set = [&s](int64_t value) -> result<void>
             {
                 if (value % THROUGHPUT_STEP != 0 or value < THROUGHPUT_MIN * THROUGHPUT_STEP or value > 100 * THROUGHPUT_STEP)
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 s.throughput = static_cast<uint32_t>(value / THROUGHPUT_STEP);
                 return {};
             }});

        add({.name = "SensorWidth", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this] { return int64_t{model_.sensor_width}; }});
        add({.name = "SensorHeight", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this] { return int64_t{model_.sensor_height}; }});
        add({.name = "WidthMax", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{width_max(model_, s.binning)}; }});
        add({.name = "HeightMax", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{height_max(model_, s.binning)}; }});
        add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = std::to_string(SIZE_MIN), .p_max = "PlayerOne_WidthLimit", .inc = "4",
             .get = [&s] { return int64_t{s.width}; },
             .set = [this, &s](int64_t value) { return place(s.width, value, SIZE_MIN, 4, s.offset_x, width_max(model_, s.binning)); }});
        add({.name = "Height", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = std::to_string(SIZE_MIN), .p_max = "PlayerOne_HeightLimit", .inc = "2",
             .get = [&s] { return int64_t{s.height}; },
             .set = [this, &s](int64_t value) { return place(s.height, value, SIZE_MIN, 2, s.offset_y, height_max(model_, s.binning)); }});
        add({.name = "OffsetX", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = "0", .p_max = "PlayerOne_OffsetXLimit", .p_inc = "PlayerOne_OffsetXInc",
             .get = [&s] { return int64_t{s.offset_x}; },
             .set = [this, &s](int64_t value)
             {
                 return place(s.offset_x, value, 0, offset_x_increment(s.binning), s.width, width_max(model_, s.binning));
             }});
        add({.name = "OffsetY", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = "0", .p_max = "PlayerOne_OffsetYLimit", .inc = "2",
             .get = [&s] { return int64_t{s.offset_y}; },
             .set = [this, &s](int64_t value) { return place(s.offset_y, value, 0, 2, s.height, height_max(model_, s.binning)); }});
        add({.name = "PlayerOne_WidthLimit", .kind = FeatureKind::integer, .access = RO,
             .get = [this, &s] { return int64_t{width_max(model_, s.binning) - s.offset_x}; }});
        add({.name = "PlayerOne_HeightLimit", .kind = FeatureKind::integer, .access = RO,
             .get = [this, &s] { return int64_t{height_max(model_, s.binning) - s.offset_y}; }});
        add({.name = "PlayerOne_OffsetXLimit", .kind = FeatureKind::integer, .access = RO,
             .get = [this, &s] { return int64_t{round_down(width_max(model_, s.binning) - s.width, offset_x_increment(s.binning))}; }});
        add({.name = "PlayerOne_OffsetYLimit", .kind = FeatureKind::integer, .access = RO,
             .get = [this, &s] { return int64_t{height_max(model_, s.binning) - s.height}; }});
        add({.name = "PlayerOne_OffsetXInc", .kind = FeatureKind::integer, .access = RO,
             .get = [&s] { return int64_t{offset_x_increment(s.binning)}; }});
        add({.name = "PixelFormat", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
             .entries = {{uvc::pixel_format_name(model_.pixel_format_8bit), model_.pixel_format_8bit},
                 {uvc::pixel_format_name(model_.pixel_format_16bit), model_.pixel_format_16bit}},
             .get = [&s] { return int64_t{s.pixel_format}; },
             .set = [this, &s](int64_t value) -> result<void>
             {
                 if (value != model_.pixel_format_8bit and value != model_.pixel_format_16bit)
                 {
                     return make_unexpected(Errc::invalid_value);
                 }
                 s.pixel_format = static_cast<uint32_t>(value);
                 return {};
             }});
        add_binning(*this, s.binning, BINNING_MAX, [this] { clamp_geometry(); });
        for (std::string axis : {"Horizontal", "Vertical"})
        {
            add({.name = "Binning" + axis + "Mode", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .visibility = EXPERT,
                 .stream_locked = true,
                 .entries = {{"Average", 0}, {"Sum", 1}},
                 .get = [&s] { return int64_t{s.sum}; }, .set = choice([&s](bool on) { s.sum = on; })});
        }

        add_acquisition_mode(*this, s.single_frame);
        add_acquisition();
        // A long exposure is host-timed from the start: it cannot begin or end while acquiring.
        add({.name = "ExposureTime", .kind = FeatureKind::floating, .category = "AcquisitionControl",
             .locked = [this, &s]() -> result<bool> { return acquiring() and s.exposure >= LONG_EXPOSURE; },
             .min = number(EXPOSURE_MIN), .p_max = "PlayerOne_ExposureTimeLimit", .unit = "us",
             .get_float = [&s] { return s.exposure; },
             .set_float = [this, &s](double value) -> result<void>
             {
                 if (not (value >= EXPOSURE_MIN and value <= EXPOSURE_MAX))
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 if (acquiring() and value >= LONG_EXPOSURE)
                 {
                     return make_unexpected(Errc::out_of_range, std::format("ExposureTime of {} s or more while acquiring",
                                                                            LONG_EXPOSURE / 1e6));
                 }
                 Settings candidate = s;
                 candidate.exposure = value;
                 return commit(acquiring(), s, candidate, [&] { return write_exposure(requests_, model_, candidate); });
             }});
        add({.name = "PlayerOne_ExposureTimeLimit", .kind = FeatureKind::floating, .access = RO,
             .get_float = [this, &s]
             {
                 if (acquiring() and s.exposure < LONG_EXPOSURE)
                 {
                     return SHORT_EXPOSURE_MAX;
                 }
                 return EXPOSURE_MAX;
             }});
        add({.name = "AcquisitionFrameRateEnable", .kind = FeatureKind::boolean, .category = "AcquisitionControl", .visibility = EXPERT, .stream_locked = true,
             .get = [&s] { return int64_t{s.rate_enabled}; }, .set = choice([&s](bool on) { s.rate_enabled = on; })});
        add({.name = "AcquisitionFrameRate", .kind = FeatureKind::floating, .category = "AcquisitionControl",
             .locked = [this, &s]() -> result<bool> { return params_locked() or not s.rate_enabled; }, .min = number(RATE_MIN), .max = number(RATE_MAX), .unit = "Hz",
             .get_float = [&s] { return s.rate; }, .set_float = within(s.rate, RATE_MIN, RATE_MAX)});
        add({.name = "AcquisitionResultingFrameRate", .kind = FeatureKind::floating, .category = "AcquisitionControl", .access = RO,
             .visibility = EXPERT, .unit = "Hz", .get_float = [this, &s] { return frame_rate(model_, s); }});

        add({.name = "Gain", .kind = FeatureKind::integer, .category = "AnalogControl", .min = "0", .max = std::to_string(model_.gain_max),
             .inc = "1", .unit = "dB", .formula_to = "ROUND(FROM * 10)", .formula_from = "TO / 10",
             .get = [&s] { return int64_t{s.gain}; },
             .set = [this, &s](int64_t value) -> result<void>
             {
                 if (value < 0 or value > model_.gain_max)
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 Settings candidate = s;
                 candidate.gain = static_cast<uint32_t>(value);
                 return commit(acquiring(), s, candidate, [&] { return write_gain(requests_, model_, candidate.gain); });
             }});
        add({.name = "BlackLevel", .kind = FeatureKind::integer, .category = "AnalogControl", .visibility = EXPERT, .min = "0",
             .max = std::to_string(BLACK_LEVEL_MAX), .inc = "1", .formula_to = "ROUND(FROM)", .formula_from = "TO",
             .get = [&s] { return int64_t{s.black_level}; },
             .set = [this, &s](int64_t value) -> result<void>
             {
                 if (value < 0 or value > BLACK_LEVEL_MAX)
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 Settings candidate = s;
                 candidate.black_level = static_cast<uint32_t>(value);
                 return commit(acquiring(), s, candidate, [&] { return write_black_level(requests_, model_, candidate); });
             }});
        add({.name = "BalanceRatioSelector", .kind = FeatureKind::enumeration, .category = "AnalogControl", .visibility = EXPERT,
             .entries = {{"Red", 0}, {"Green", 1}, {"Blue", 2}}, .selected = {"BalanceRatio"},
             .get = [this] { return int64_t{balance_}; },
             .set = [this](int64_t value) -> result<void>
             {
                 if (value < 0 or value > 2)
                 {
                     return make_unexpected(Errc::invalid_value);
                 }
                 balance_ = static_cast<uint32_t>(value);
                 return {};
             }});
        std::string const unity = std::to_string(BALANCE_UNITY);
        add({.name = "BalanceRatio", .kind = FeatureKind::integer, .category = "AnalogControl", .visibility = EXPERT, .min = std::to_string(BALANCE_MIN),
             .max = std::to_string(BALANCE_MAX), .inc = "1", .formula_to = "ROUND(FROM * " + unity + ")",
             .formula_from = "TO / " + unity,
             .get = [this, &s] { return int64_t{s.balance[balance_]}; },
             .set = [this, &s](int64_t value) -> result<void>
             {
                 if (value < BALANCE_MIN or value > BALANCE_MAX)
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 Settings candidate = s;
                 candidate.balance[balance_] = static_cast<uint16_t>(value);
                 return commit(acquiring(), s, candidate, [&] { return write_balance(requests_, candidate); });
             }});

        add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{payload_size(model_, s)}; }});
        add_params_lock([this] { return acquiring(); });
        add({.name = "SensorMode", .kind = FeatureKind::enumeration, .category = "PlayerOneControl", .custom = true, .stream_locked = true,
             .entries = {{"Normal", 0}, {"LowNoise", 1}},
             .get = [&s] { return static_cast<int64_t>(s.mode); },
             .set = choice([&s](bool on) { s.mode = static_cast<SensorMode>(on); })});
    }

    Settings const& Registers::settings() const
    {
        return settings_;
    }

    std::string Registers::xml() const
    {
        return VirtualRegisters::xml(model_.name, "PlayerOne", {"DeviceControl", "ImageFormatControl", "AcquisitionControl",
                                                                "AnalogControl", "TransportLayerControl", "PlayerOneControl"});
    }

    void Registers::clamp_geometry()
    {
        Settings& s = settings_;
        uint32_t const increment = offset_x_increment(s.binning);
        s.width = std::min(s.width, width_max(model_, s.binning));
        s.height = std::min(s.height, height_max(model_, s.binning));
        s.offset_x = round_down(std::min(s.offset_x, width_max(model_, s.binning) - s.width), increment);
        s.offset_y = std::min(s.offset_y, height_max(model_, s.binning) - s.height);
    }
}
