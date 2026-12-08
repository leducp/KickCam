#include <algorithm>
#include <format>
#include <tuple>

#include "touptek/Program.h"
#include "touptek/Registers.h"

namespace kickcam::touptek
{
    namespace
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        constexpr genapi::Access WO = genapi::Access::WO;
        constexpr Visibility BEGINNER = Visibility::beginner;
        constexpr Visibility EXPERT = Visibility::expert;

        uint32_t round_down(uint32_t value, uint32_t step)
        {
            return value / step * step;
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

        template<typename Apply>
        std::function<result<void>(int64_t)> choice(Apply apply)
        {
            return [apply](int64_t value) -> result<void>
                   {
                       if (value < 0 or value > 1)
                       {
                           return make_unexpected(Errc::invalid_value);
                       }
                       apply(value == 1);
                       return {};
                   };
        }
    }

    Registers::Registers(Model const& model, VendorRequests& requests, Identity const& identity)
        : VirtualRegisters{"Touptek"}
        , model_{model}
        , requests_{requests}
        , settings_{defaults(model)}
    {
        Settings& s = settings_;
        for (auto const& [name, value, visibility] : {std::tuple{"DeviceVendorName", identity.vendor, BEGINNER}, {"DeviceModelName", identity.model, BEGINNER},
                                                      {"DeviceSerialNumber", identity.serial, EXPERT}, {"DeviceFirmwareVersion", identity.firmware, BEGINNER},
                                                      {"DeviceVersion", identity.hardware, BEGINNER}})
        {
            add({.name = name, .kind = Kind::string, .category = "DeviceControl", .access = RO, .visibility = visibility, .constant = value});
        }
        add({.name = "DeviceTemperatureSelector", .kind = Kind::enumeration, .category = "DeviceControl", .access = RO, .visibility = EXPERT,
             .entries = {{"Sensor", 0}}, .selected = {"DeviceTemperature"}, .constant = "0"});
        add({.name = "DeviceTemperature", .kind = Kind::integer, .category = "DeviceControl", .access = RO, .visibility = EXPERT, .is_signed = true,
             .unit = "C", .formula_to = "ROUND(FROM * 256)", .formula_from = "TO / 256",
             .get = [this]() -> result<int64_t>
             {
                 auto temperature = requests_.temperature();
                 if (not temperature)
                 {
                     return std::unexpected(temperature.error());
                 }
                 return int64_t{*temperature};
             }});

        add({.name = "SensorWidth", .kind = Kind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this] { return int64_t{model_.sensor_width}; }});
        add({.name = "SensorHeight", .kind = Kind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this] { return int64_t{model_.sensor_height}; }});
        add({.name = "WidthMax", .kind = Kind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{width_max(model_, s.binning)}; }});
        add({.name = "HeightMax", .kind = Kind::integer, .category = "ImageFormatControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{height_max(model_, s.binning)}; }});
        add({.name = "Width", .kind = Kind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = std::to_string(model_.width_min), .p_max = "Touptek_WidthLimit", .inc = std::to_string(model_.width_step),
             .get = [&s] { return int64_t{s.width}; },
             .set = [this, &s](int64_t value)
             {
                 return place(s.width, value, model_.width_min, model_.width_step, s.offset_x, width_max(model_, s.binning));
             }});
        add({.name = "Height", .kind = Kind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = std::to_string(model_.height_min), .p_max = "Touptek_HeightLimit", .inc = "1",
             .get = [&s] { return int64_t{s.height}; },
             .set = [this, &s](int64_t value) { return place(s.height, value, model_.height_min, 1, s.offset_y, height_max(model_, s.binning)); }});
        add({.name = "OffsetX", .kind = Kind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = "0", .p_max = "Touptek_OffsetXLimit", .p_inc = "Touptek_OffsetXInc",
             .get = [&s] { return int64_t{s.offset_x}; },
             .set = [this, &s](int64_t value)
             {
                 return place(s.offset_x, value, 0, offset_x_step(model_, s.binning), s.width, width_max(model_, s.binning));
             }});
        add({.name = "OffsetY", .kind = Kind::integer, .category = "ImageFormatControl", .stream_locked = true,
             .min = "0", .p_max = "Touptek_OffsetYLimit", .inc = std::to_string(model_.offset_y_step),
             .get = [&s] { return int64_t{s.offset_y}; },
             .set = [this, &s](int64_t value)
             {
                 return place(s.offset_y, value, 0, model_.offset_y_step, s.height, height_max(model_, s.binning));
             }});
        add({.name = "Touptek_WidthLimit", .kind = Kind::integer, .access = RO,
             .get = [this, &s] { return int64_t{round_down(width_max(model_, s.binning) - s.offset_x, model_.width_step)}; }});
        add({.name = "Touptek_HeightLimit", .kind = Kind::integer, .access = RO,
             .get = [this, &s] { return int64_t{height_max(model_, s.binning) - s.offset_y}; }});
        add({.name = "Touptek_OffsetXLimit", .kind = Kind::integer, .access = RO,
             .get = [this, &s] { return int64_t{round_down(width_max(model_, s.binning) - s.width, offset_x_step(model_, s.binning))}; }});
        add({.name = "Touptek_OffsetYLimit", .kind = Kind::integer, .access = RO,
             .get = [this, &s] { return int64_t{round_down(height_max(model_, s.binning) - s.height, model_.offset_y_step)}; }});
        add({.name = "Touptek_OffsetXInc", .kind = Kind::integer, .access = RO,
             .get = [this, &s] { return int64_t{offset_x_step(model_, s.binning)}; }});
        add({.name = "PixelFormat", .kind = Kind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
             .entries = {{"BayerRG8", model_.pixel_format_8bit}, {"BayerRG16", model_.pixel_format_16bit}},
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
        for (std::string axis : {"Horizontal", "Vertical"})
        {
            add({.name = "Binning" + axis, .kind = Kind::integer, .category = "ImageFormatControl", .visibility = EXPERT, .stream_locked = true,
                 .min = "1", .max = std::to_string(BINNING_MAX), .inc = "1",
                 .get = [&s] { return int64_t{s.binning}; },
                 .set = [this, &s](int64_t value) -> result<void>
                 {
                     if (value < 1 or value > BINNING_MAX)
                     {
                         return make_unexpected(Errc::out_of_range);
                     }
                     s.binning = static_cast<uint32_t>(value);
                     clamp_geometry();
                     return {};
                 }});
        }

        add({.name = "AcquisitionMode", .kind = Kind::enumeration, .category = "AcquisitionControl", .stream_locked = true,
             .entries = {{"Continuous", 0}, {"SingleFrame", 1}},
             .get = [&s] { return int64_t{s.single_frame}; }, .set = choice([&s](bool on) { s.single_frame = on; })});
        add({.name = "AcquisitionStart", .kind = Kind::command, .category = "AcquisitionControl", .access = WO,
             .set = [this](int64_t) -> result<void>
             {
                 if (acquisition_ == nullptr)
                 {
                     return make_unexpected(Errc::not_available);
                 }
                 if (acquisition_->acquiring())
                 {
                     return {};
                 }
                 return acquisition_->start();
             }});
        add({.name = "AcquisitionStop", .kind = Kind::command, .category = "AcquisitionControl", .access = WO,
             .set = [this](int64_t) -> result<void>
             {
                 if (acquisition_ == nullptr)
                 {
                     return {};
                 }
                 return acquisition_->stop();
             }});
        add({.name = "ExposureTime", .kind = Kind::floating, .category = "AcquisitionControl",
             .min = std::format("{}", EXPOSURE_MIN), .max = std::format("{}", EXPOSURE_MAX), .unit = "us",
             .get_float = [&s] { return s.exposure; },
             .set_float = [this, &s](double value) -> result<void>
             {
                 if (not (value >= EXPOSURE_MIN and value <= EXPOSURE_MAX))
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 Settings candidate = s;
                 candidate.exposure = value;
                 return commit(candidate, [&] { return write_exposure(requests_, model_, candidate); });
             }});
        add({.name = "AcquisitionFrameRate", .kind = Kind::floating, .category = "AcquisitionControl", .access = RO, .unit = "Hz",
             .get_float = [this, &s] { return frame_rate(model_, s); }});
        add({.name = "TriggerSelector", .kind = Kind::enumeration, .category = "AcquisitionControl", .access = RO, .visibility = EXPERT,
             .entries = {{"FrameStart", 0}}, .selected = {"TriggerMode", "TriggerSource", "TriggerSoftware"}, .constant = "0"});
        add({.name = "TriggerMode", .kind = Kind::enumeration, .category = "AcquisitionControl", .visibility = EXPERT, .stream_locked = true,
             .entries = {{"Off", 0}, {"On", 1}},
             .get = [&s] { return int64_t{s.triggered}; }, .set = choice([&s](bool on) { s.triggered = on; })});
        add({.name = "TriggerSource", .kind = Kind::enumeration, .category = "AcquisitionControl", .access = RO, .visibility = EXPERT,
             .entries = {{"Software", 0}}, .constant = "0"});
        add({.name = "TriggerSoftware", .kind = Kind::command, .category = "AcquisitionControl", .access = WO, .visibility = EXPERT,
             .set = [this, &s](int64_t) -> result<void>
             {
                 if (not s.triggered or not acquiring())
                 {
                     return make_unexpected(Errc::not_available);
                 }
                 return acquisition_->trigger();
             }});

        add({.name = "Gain", .kind = Kind::integer, .category = "AnalogControl", .min = "0", .max = std::to_string(model_.gain_max),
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
                 return commit(candidate, [&] { return write_gain(requests_, candidate.gain); });
             }});
        add({.name = "BlackLevel", .kind = Kind::integer, .category = "AnalogControl", .visibility = EXPERT, .min = "0",
             .max = std::to_string(model_.black_level_max), .inc = "1", .formula_to = "ROUND(FROM)", .formula_from = "TO",
             .get = [&s] { return int64_t{s.black_level}; },
             .set = [this, &s](int64_t value) -> result<void>
             {
                 if (value < 0 or value > model_.black_level_max)
                 {
                     return make_unexpected(Errc::out_of_range);
                 }
                 Settings candidate = s;
                 candidate.black_level = static_cast<uint32_t>(value);
                 return commit(candidate, [&] { return write_black_level(requests_, model_, candidate); });
             }});

        add({.name = "PayloadSize", .kind = Kind::integer, .category = "TransportLayerControl", .access = RO, .visibility = EXPERT,
             .get = [this, &s] { return int64_t{payload_size(model_, s)}; }});
        add_params_lock([this] { return acquiring(); });
    }

    Settings const& Registers::settings() const
    {
        return settings_;
    }

    std::string Registers::xml() const
    {
        return VirtualRegisters::xml(model_.name, "Touptek", {"DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl",
                                                              "TransportLayerControl"});
    }

    void Registers::attach(Acquisition* acquisition)
    {
        acquisition_ = acquisition;
    }

    bool Registers::attached() const
    {
        return acquisition_ != nullptr;
    }

    bool Registers::acquiring() const
    {
        return acquisition_ != nullptr and acquisition_->acquiring();
    }

    void Registers::clamp_geometry()
    {
        Settings& s = settings_;
        s.width = round_down(std::min(s.width, width_max(model_, s.binning)), model_.width_step);
        s.height = std::min(s.height, height_max(model_, s.binning));
        s.offset_x = round_down(std::min(s.offset_x, width_max(model_, s.binning) - s.width), offset_x_step(model_, s.binning));
        s.offset_y = round_down(std::min(s.offset_y, height_max(model_, s.binning) - s.height), model_.offset_y_step);
    }

    result<void> Registers::commit(Settings const& candidate, std::function<result<void>()> const& program)
    {
        if (acquiring())
        {
            auto done = program();
            if (not done)
            {
                return done;
            }
        }
        settings_ = candidate;
        return {};
    }
}
