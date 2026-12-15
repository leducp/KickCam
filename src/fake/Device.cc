#include <algorithm>
#include <cassert>
#include <cmath>
#include <format>
#include <numbers>
#include <thread>
#include <tuple>

#include "fake/Device.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/fake/Scene.h"
#include "kickcam/processing/Format.h"

namespace kickcam::fake
{
    namespace
    {
        constexpr uint32_t WIDTH = 1632;
        constexpr uint32_t HEIGHT = 1264;
        constexpr uint32_t WIDTH_MAX = 4096;
        constexpr uint32_t HEIGHT_MAX = 3072;
        constexpr uint32_t SIZE_MIN = 16;
        constexpr uint32_t WIDTH_INC = 4; // the largest packing group
        constexpr uint32_t HEIGHT_INC = 2;
        constexpr double REFERENCE_EXPOSURE = 10000.0; // us: white reaches full scale at 0 dB
        constexpr float FULL_WELL = 10000.0f;          // electrons
        constexpr float READ_NOISE = 3.0f;             // electrons
        constexpr std::size_t NORMALS = 65536;

        struct Named
        {
            char const* name;
            uint32_t value;
        };

        constexpr std::array<Named, 37> FORMATS{{
            {"BayerRG8", pfnc::BayerRG8}, {"BayerGR8", pfnc::BayerGR8}, {"BayerGB8", pfnc::BayerGB8}, {"BayerBG8", pfnc::BayerBG8},
            {"BayerRG10", pfnc::BayerRG10}, {"BayerGR10", pfnc::BayerGR10}, {"BayerGB10", pfnc::BayerGB10}, {"BayerBG10", pfnc::BayerBG10},
            {"BayerRG12", pfnc::BayerRG12}, {"BayerGR12", pfnc::BayerGR12}, {"BayerGB12", pfnc::BayerGB12}, {"BayerBG12", pfnc::BayerBG12},
            {"BayerRG16", pfnc::BayerRG16}, {"BayerGR16", pfnc::BayerGR16}, {"BayerGB16", pfnc::BayerGB16}, {"BayerBG16", pfnc::BayerBG16},
            {"BayerRG10p", pfnc::BayerRG10p}, {"BayerGR10p", pfnc::BayerGR10p}, {"BayerGB10p", pfnc::BayerGB10p},
            {"BayerBG10p", pfnc::BayerBG10p}, {"BayerRG12p", pfnc::BayerRG12p}, {"BayerGR12p", pfnc::BayerGR12p},
            {"BayerGB12p", pfnc::BayerGB12p}, {"BayerBG12p", pfnc::BayerBG12p}, {"BayerRG12Packed", pfnc::BayerRG12Packed},
            {"BayerGR12Packed", pfnc::BayerGR12Packed}, {"BayerGB12Packed", pfnc::BayerGB12Packed},
            {"BayerBG12Packed", pfnc::BayerBG12Packed}, {"Mono8", pfnc::Mono8}, {"Mono10", pfnc::Mono10}, {"Mono12", pfnc::Mono12},
            {"Mono16", pfnc::Mono16}, {"Mono10p", pfnc::Mono10p}, {"Mono12p", pfnc::Mono12p}, {"Mono14p", pfnc::Mono14p},
            {"RGB8", pfnc::RGB8}, {"YCbCr601_422_8", pfnc::YCbCr601_422_8},
        }};

        Pattern pattern_of(TestPattern value)
        {
            switch (value)
            {
                case TestPattern::color_bar:            { return Pattern::color_bars; }
                case TestPattern::grey_horizontal_ramp: { return Pattern::gradient; }
                case TestPattern::siemens_star:         { return Pattern::siemens_star; }
                case TestPattern::zone_plate:           { return Pattern::zone_plate; }
                default:                                { return Pattern::color_checker; }
            }
        }

        int64_t value_of(TestPattern pattern)
        {
            return static_cast<int64_t>(pattern);
        }

        // splitmix64: reproducible on every platform, unlike the standard distributions.
        uint64_t next(uint64_t& state)
        {
            uint64_t z = (state += 0x9E3779B97F4A7C15ull);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }
    }

    result<std::unique_ptr<Device>> Device::open(std::string_view directory)
    {
        if (not directory.empty())
        {
            return make_unexpected(Errc::not_implemented, std::format("{}: playback is not implemented", directory));
        }
        return std::make_unique<Device>();
    }

    Device::Device()
        : categories_{"DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl", "TransportLayerControl"}
        , width_{WIDTH}
        , height_{HEIGHT}
        , pixel_format_{pfnc::BayerRG8}
    {
        for (std::size_t i = 0; i < encode_.size(); ++i)
        {
            encode_[i] = static_cast<uint8_t>(std::lround(255.0f * linear_to_srgb(static_cast<float>(i) / 4095.0f)));
        }
        uint64_t state = 0;
        normals_.resize(NORMALS);
        for (std::size_t i = 0; i < NORMALS; i += 2)
        {
            // u in (0, 1] keeps the logarithm finite.
            double const u = static_cast<double>((next(state) >> 11) + 1) * 0x1p-53;
            double const v = static_cast<double>(next(state) >> 11) * 0x1p-53;
            double const radius = std::sqrt(-2.0 * std::log(u));
            normals_[i] = static_cast<float>(radius * std::cos(2.0 * std::numbers::pi * v));
            normals_[i + 1] = static_cast<float>(radius * std::sin(2.0 * std::numbers::pi * v));
        }
        registers_.add_acquisition();
        registers_.add_params_lock([this] { return acquiring_; });
        add_features();
    }

    Device::~Device()
    {
        assert(stream_ == nullptr);
    }

    void Device::add(VirtualFeature feature)
    {
        if (not feature.category.empty() and not std::ranges::contains(categories_, feature.category))
        {
            categories_.push_back(feature.category);
        }
        registers_.add(std::move(feature));
    }

    void Device::add_features()
    {
        constexpr genapi::Access RO = genapi::Access::RO;
        auto const real = [](double& value)
        {
            auto get = [&value]() -> result<double> { return value; };
            auto set = [&value](double wanted) -> result<void>
            {
                value = wanted;
                return {};
            };
            return std::pair{get, set};
        };
        auto const constant = [this](char const* name, std::string_view category, uint32_t value)
        {
            add({.name = name, .kind = FeatureKind::integer, .category = std::string{category}, .access = genapi::Access::RO,
                 .constant = std::to_string(value)});
        };

        add({.name = "DeviceVendorName", .kind = FeatureKind::string, .category = "DeviceControl", .access = RO, .constant = "KickCam"});
        add({.name = "DeviceModelName", .kind = FeatureKind::string, .category = "DeviceControl", .access = RO, .constant = "Fake camera"});

        constant("SensorWidth", "ImageFormatControl", WIDTH_MAX);
        constant("SensorHeight", "ImageFormatControl", HEIGHT_MAX);
        constant("WidthMax", "ImageFormatControl", WIDTH_MAX);
        constant("HeightMax", "ImageFormatControl", HEIGHT_MAX);
        for (auto [name, size, inc, max] : {std::tuple{"Width", &width_, WIDTH_INC, WIDTH_MAX}, {"Height", &height_, HEIGHT_INC, HEIGHT_MAX}})
        {
            add({.name = name, .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                 .min = std::to_string(SIZE_MIN), .max = std::to_string(max), .inc = std::to_string(inc),
                 .get = [size]() -> result<int64_t> { return *size; },
                 .set = [size, inc, max](int64_t value) -> result<void>
                 {
                     if (value < SIZE_MIN or value > max or value % inc != 0)
                     {
                         return make_unexpected(Errc::out_of_range);
                     }
                     *size = static_cast<uint32_t>(value);
                     return {};
                 }});
        }

        std::vector<FeatureEntry> formats;
        for (Named const& format : FORMATS)
        {
            formats.push_back({format.name, format.value});
        }
        add({.name = "PixelFormat", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
             .entries = std::move(formats),
             .get = [this]() -> result<int64_t> { return pixel_format_; },
             .set = [this](int64_t value) -> result<void>
             {
                 bool const offered = std::ranges::any_of(FORMATS, [value](Named const& format) { return format.value == value; });
                 if (not offered)
                 {
                     return make_unexpected(Errc::invalid_value);
                 }
                 pixel_format_ = static_cast<uint32_t>(value);
                 return {};
             }});
        std::vector<FeatureEntry> patterns;
        for (auto [name, pattern] : {std::pair{"Off", TestPattern::off}, {"ColorBar", TestPattern::color_bar},
                                     {"GreyHorizontalRamp", TestPattern::grey_horizontal_ramp}, {"ColorChecker", TestPattern::color_checker},
                                     {"SiemensStar", TestPattern::siemens_star}, {"ZonePlate", TestPattern::zone_plate}})
        {
            patterns.push_back({name, value_of(pattern)});
        }
        add({.name = "TestPattern", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .entries = std::move(patterns),
             .get = [this]() -> result<int64_t> { return value_of(pattern_); },
             .set = [this](int64_t value) -> result<void>
             {
                 if (value < value_of(TestPattern::off) or value > value_of(TestPattern::zone_plate))
                 {
                     return make_unexpected(Errc::invalid_value);
                 }
                 pattern_ = static_cast<TestPattern>(value);
                 return {};
             }});

        auto [get_rate, set_rate] = real(frame_rate_);
        add({.name = "AcquisitionFrameRate", .kind = FeatureKind::floating, .category = "AcquisitionControl", .min = "1",
             .max = "1000", .unit = "Hz", .get_float = get_rate, .set_float = set_rate});
        auto [get_exposure, set_exposure] = real(exposure_);
        add({.name = "ExposureTime", .kind = FeatureKind::floating, .category = "AcquisitionControl", .min = "10",
             .max = "1000000", .unit = "us", .get_float = get_exposure, .set_float = set_exposure});
        auto [get_gain, set_gain] = real(gain_);
        add({.name = "Gain", .kind = FeatureKind::floating, .category = "AnalogControl", .min = "0", .max = "48", .unit = "dB",
             .get_float = get_gain, .set_float = set_gain});
        auto [get_black, set_black] = real(black_);
        add({.name = "BlackLevel", .kind = FeatureKind::floating, .category = "AnalogControl", .description = "Of full scale",
             .min = "0", .max = "25", .unit = "%", .get_float = get_black, .set_float = set_black});

        add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl", .access = RO,
             .get = [this]() -> result<int64_t>
             {
                 auto format = processing::format_of(pixel_format_);
                 return static_cast<int64_t>(processing::line_bytes(*format, width_) * height_);
             }});

        for (auto [name, colour] : {std::pair{"FakeCastRed", 0}, {"FakeCastGreen", 1}, {"FakeCastBlue", 2}})
        {
            auto [get_cast, set_cast] = real(cast_[static_cast<std::size_t>(colour)]);
            add({.name = name, .kind = FeatureKind::floating, .category = "FakeSensor",
                 .description = "Sensor response to the colour, before the noise and Gain", .custom = true, .min = "0.05",
                 .max = "4", .get_float = get_cast, .set_float = set_cast});
        }
        add({.name = "FakeNoise", .kind = FeatureKind::boolean, .category = "FakeSensor",
             .description = "Shot noise of a 10000 electron full well and 3 electrons of read noise", .custom = true,
             .get = [this]() -> result<int64_t> { return int64_t{noise_}; },
             .set = [this](int64_t value) -> result<void>
             {
                 noise_ = value != 0;
                 return {};
             }});
        add({.name = "FakeNoiseSeed", .kind = FeatureKind::integer, .category = "FakeSensor",
             .description = "Restarts the noise sequence at each AcquisitionStart", .custom = true, .min = "0", .max = "2147483647",
             .get = [this]() -> result<int64_t> { return seed_; },
             .set = [this](int64_t value) -> result<void>
             {
                 seed_ = value;
                 return {};
             }});
    }

    result<std::string> Device::xml()
    {
        return registers_.xml("Fake camera", "KickCam", categories_);
    }

    result<void> Device::read(uint64_t address, std::span<uint8_t> data)
    {
        return registers_.read(address, data);
    }

    result<void> Device::write(uint64_t address, std::span<uint8_t const> data)
    {
        return registers_.write(address, data);
    }

    nanoseconds Device::period() const
    {
        return nanoseconds{std::llround(1e9 / frame_rate_)};
    }

    void Device::prepare()
    {
        scene_.resize(std::size_t{width_} * height_ * 3);
        scene_pattern_.reset();
        row_.resize(std::size_t{width_} * 3);
        random_ = static_cast<uint64_t>(seed_);
    }

    void Device::update_scene()
    {
        if (scene_pattern_ != pattern_)
        {
            render(pattern_of(pattern_), width_, height_, scene_);
            scene_pattern_ = pattern_;
        }
    }

    float Device::normal()
    {
        return normals_[next(random_) >> 48];
    }

    std::size_t Device::expose(std::span<uint8_t> buffer)
    {
        processing::Format const format = *processing::format_of(pixel_format_);
        std::size_t const line = processing::line_bytes(format, width_);
        uint32_t const rows = static_cast<uint32_t>(std::min<std::size_t>(height_, buffer.size() / line));
        update_scene();

        // A sensor: the cast and exposure act on electrons, the gain after the noise. Index 3 is a mono pixel.
        float const sensor = static_cast<float>(exposure_ / REFERENCE_EXPOSURE);
        float const amplifier = static_cast<float>(std::pow(10.0, gain_ / 20.0));
        float const black = static_cast<float>(black_ / 100.0);
        std::array<float, 4> scale{};
        std::array<float, 4> electrons{};
        for (std::size_t c = 0; c < 4; ++c)
        {
            float cast = 1.0f;
            if (c < 3)
            {
                cast = static_cast<float>(cast_[c]);
            }
            scale[c] = sensor * cast * amplifier;
            electrons[c] = sensor * cast * FULL_WELL;
        }
        float const per_electron = amplifier / FULL_WELL;
        auto const signal = [&](std::size_t c, float value)
        {
            float level = black + value * scale[c];
            if (noise_)
            {
                float const charge = value * electrons[c];
                level = black + (charge + normal() * std::sqrt(charge + READ_NOISE * READ_NOISE)) * per_electron;
            }
            return std::clamp(level, 0.0f, 1.0f);
        };
        float const full = static_cast<float>(processing::full_scale(format.depth));
        auto const sample = [full](float level) { return static_cast<uint16_t>(level * full + 0.5f); };
        std::array<float, 3> const luma{static_cast<float>(cast_[0]) * 0.2126f, static_cast<float>(cast_[1]) * 0.7152f,
                                        static_cast<float>(cast_[2]) * 0.0722f};

        for (uint32_t y = 0; y < rows; ++y)
        {
            float const* scene = scene_.data() + std::size_t{y} * width_ * 3;
            uint8_t* out = buffer.data() + y * line;
            switch (format.layout)
            {
                case processing::Layout::bayer:
                {
                    bool const red_row = (y & 1) == static_cast<uint32_t>(format.red_y);
                    for (uint32_t x = 0; x < width_; ++x)
                    {
                        bool const red_column = (x & 1) == static_cast<uint32_t>(format.red_x);
                        std::size_t c = 1;
                        if (red_row and red_column)
                        {
                            c = 0;
                        }
                        else if (not red_row and not red_column)
                        {
                            c = 2;
                        }
                        row_[x] = sample(signal(c, scene[3 * x + c]));
                    }
                    processing::pack(format.depth, row_.data(), width_, out);
                    break;
                }
                case processing::Layout::mono:
                {
                    for (uint32_t x = 0; x < width_; ++x)
                    {
                        float const* rgb = scene + 3 * x;
                        row_[x] = sample(signal(3, luma[0] * rgb[0] + luma[1] * rgb[1] + luma[2] * rgb[2]));
                    }
                    processing::pack(format.depth, row_.data(), width_, out);
                    break;
                }
                case processing::Layout::rgb:
                {
                    for (std::size_t i = 0; i < std::size_t{width_} * 3; ++i)
                    {
                        row_[i] = sample(signal(i % 3, scene[i]));
                    }
                    processing::pack(format.depth, row_.data(), std::size_t{width_} * 3, out);
                    break;
                }
                case processing::Layout::yuyv:
                {
                    for (uint32_t x = 0; x < width_; x += 2)
                    {
                        std::array<float, 6> code{};
                        for (std::size_t i = 0; i < 6; ++i)
                        {
                            code[i] = encode_[static_cast<std::size_t>(signal(i % 3, scene[3 * x + i]) * 4095.0f + 0.5f)] / 255.0f;
                        }
                        auto const luma_of = [&code](std::size_t p)
                        {
                            return 0.299f * code[3 * p] + 0.587f * code[3 * p + 1] + 0.114f * code[3 * p + 2];
                        };
                        float const y0 = luma_of(0);
                        float const y1 = luma_of(1);
                        float const red = (code[0] + code[3]) / 2.0f;
                        float const blue = (code[2] + code[5]) / 2.0f;
                        float const luma_mean = (y0 + y1) / 2.0f;
                        uint8_t* pair = out + 2 * x;
                        pair[0] = static_cast<uint8_t>(16.0f + 219.0f * y0 + 0.5f);
                        pair[1] = static_cast<uint8_t>(128.0f + 224.0f * (blue - luma_mean) / 1.772f + 0.5f);
                        pair[2] = static_cast<uint8_t>(16.0f + 219.0f * y1 + 0.5f);
                        pair[3] = static_cast<uint8_t>(128.0f + 224.0f * (red - luma_mean) / 1.402f + 0.5f);
                    }
                    break;
                }
                default:
                {
                    break;
                }
            }
        }
        return rows * line;
    }

    Stream::Stream(Device& device)
        : device_{&device}
    {
        device.stream_ = this;
        device.registers_.attach(this);
    }

    result<std::unique_ptr<Stream>> Stream::open(Device& device)
    {
        assert(device.stream_ == nullptr);
        return std::unique_ptr<Stream>{new Stream{device}};
    }

    Stream::~Stream()
    {
        std::ignore = close();
    }

    void Stream::queue(std::span<uint8_t> buffer)
    {
        assert(device_ != nullptr);
        assert(count_ < MAX_QUEUED_BUFFERS);
        buffers_[(head_ + count_) % MAX_QUEUED_BUFFERS] = buffer;
        ++count_;
    }

    result<void> Stream::close()
    {
        if (device_ != nullptr)
        {
            device_->acquiring_ = false;
            device_->stream_ = nullptr;
            device_->registers_.attach(nullptr);
            device_ = nullptr;
            count_ = 0;
        }
        return {};
    }

    result<void> Stream::start()
    {
        device_->prepare();
        device_->acquiring_ = true;
        started_ = steady_clock::now();
        last_ = started_ - device_->period();
        block_id_ = 0;
        return {};
    }

    result<void> Stream::stop()
    {
        device_->acquiring_ = false;
        return {};
    }

    bool Stream::acquiring() const
    {
        return device_->acquiring_;
    }

    result<Frame> Stream::next_frame(nanoseconds timeout)
    {
        if (device_ == nullptr or not device_->acquiring_ or count_ == 0)
        {
            return make_unexpected(Errc::timeout);
        }
        Device& device = *device_;
        nanoseconds const period = device.period();
        steady_clock::time_point due = last_ + period;
        steady_clock::time_point now = steady_clock::now();
        if (due > now)
        {
            if (due - now > timeout)
            {
                return make_unexpected(Errc::timeout);
            }
            std::this_thread::sleep_until(due);
            now = steady_clock::now();
        }
        uint64_t const overdue = static_cast<uint64_t>((now - due) / period) + 1;
        if (overdue > count_)
        {
            uint64_t const dropped = overdue - count_;
            due += dropped * period;
            block_id_ += dropped;
            frames_dropped_ += dropped;
        }

        Frame frame{};
        frame.buffer = buffers_[head_];
        head_ = (head_ + 1) % MAX_QUEUED_BUFFERS;
        --count_;
        frame.size = device.expose(frame.buffer);
        frame.status = FrameStatus::complete;
        if (frame.size < processing::line_bytes(*processing::format_of(device.pixel_format_), device.width_) * device.height_)
        {
            frame.status = FrameStatus::too_large;
        }
        frame.block_id = ++block_id_;
        frame.pixel_format = device.pixel_format_;
        frame.width = device.width_;
        frame.height = device.height_;
        frame.device_timestamp = due - started_;
        frame.capture_timestamp = due;
        frame.capture_event = CaptureEvent::end_of_frame;
        frame.host_timestamp = steady_clock::now();
        last_ = due;
        return frame;
    }

    StreamStatus Stream::current_status() const
    {
        return {.capture_mode = CaptureMode::copy, .frames_dropped = frames_dropped_};
    }

    Readiness Stream::current_readiness() const
    {
        if (device_ == nullptr or not device_->acquiring_ or count_ == 0)
        {
            return {};
        }
        return {{}, last_ + device_->period()};
    }
}
