#include <algorithm>
#include <bit>
#include <cmath>

#include "kickcam/bytes.h"
#include "playerone/Program.h"
#include "playerone/Registers.h"

namespace kickcam::playerone
{
    namespace
    {
        std::size_t size_of(uint64_t address)
        {
            using namespace address;
            if (address >= VENDOR and address <= FIRMWARE and (address - VENDOR) % STRING_SIZE == 0)
            {
                return STRING_SIZE;
            }
            if (address == EXPOSURE_TIME or address == FRAME_RATE)
            {
                return 8;
            }
            if (address <= SENSOR_HEIGHT and address % 4 == 0 and address != EXPOSURE_TIME + 4 and address != FRAME_RATE + 4
                and address != FRAME_RATE_ENABLE + 4)
            {
                return 4;
            }
            return 0;
        }

        bool locked_while_acquiring(uint64_t address)
        {
            using namespace address;
            switch (address)
            {
                case PIXEL_FORMAT:
                case WIDTH:
                case HEIGHT:
                case OFFSET_X:
                case OFFSET_Y:
                case BINNING:
                case BINNING_MODE:
                case SENSOR_MODE:
                case ACQUISITION_MODE:
                case EXPOSURE_TIME:
                case FRAME_RATE_ENABLE:
                case FRAME_RATE:
                case THROUGHPUT:
                {
                    return true;
                }
                default:
                {
                    return false;
                }
            }
        }

        uint32_t round_down(uint32_t value, uint32_t step)
        {
            return value / step * step;
        }
    }

    Registers::Registers(Model const& model, Requests& requests, Identity identity)
        : model_{model}
        , requests_{requests}
        , identity_{std::move(identity)}
        , settings_{defaults(model)}
    {
    }

    Settings const& Registers::settings() const
    {
        return settings_;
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

    result<void> Registers::read(uint64_t address, std::span<uint8_t> data)
    {
        std::size_t const size = size_of(address);
        if (size == 0 or data.size() != size)
        {
            return make_unexpected(Errc::invalid_address);
        }
        if (size == address::STRING_SIZE)
        {
            std::string const* text = &identity_.vendor;
            switch (address)
            {
                case address::MODEL:  { text = &identity_.model;    break; }
                case address::SERIAL: { text = &identity_.serial;   break; }
                case address::FIRMWARE: { text = &identity_.firmware; break; }
                default:              { break; }
            }
            std::ranges::fill(data, 0);
            std::copy_n(text->begin(), std::min(text->size(), data.size() - 1), data.begin());
            return {};
        }
        if (address == address::ACQUISITION_START or address == address::ACQUISITION_STOP)
        {
            return make_unexpected(Errc::not_readable);
        }
        auto value = value_at(address);
        if (not value)
        {
            return std::unexpected(value.error());
        }
        kickcam::store<std::endian::little>(data, *value);
        return {};
    }

    result<void> Registers::write(uint64_t address, std::span<uint8_t const> data)
    {
        std::size_t const size = size_of(address);
        if (size == 0 or data.size() != size)
        {
            return make_unexpected(Errc::invalid_address);
        }
        if (locked_while_acquiring(address) and acquiring())
        {
            return make_unexpected(Errc::locked);
        }
        return store(address, load<std::endian::little>(data));
    }

    result<uint64_t> Registers::value_at(uint64_t address)
    {
        using namespace address;
        Settings const& s = settings_;
        switch (address)
        {
            case PIXEL_FORMAT:      { return s.pixel_format; }
            case WIDTH:             { return s.width; }
            case HEIGHT:            { return s.height; }
            case OFFSET_X:          { return s.offset_x; }
            case OFFSET_Y:          { return s.offset_y; }
            case WIDTH_MAX:         { return width_max(model_, s.binning); }
            case HEIGHT_MAX:        { return height_max(model_, s.binning); }
            case WIDTH_LIMIT:       { return width_max(model_, s.binning) - s.offset_x; }
            case HEIGHT_LIMIT:      { return height_max(model_, s.binning) - s.offset_y; }
            case OFFSET_X_LIMIT:    { return round_down(width_max(model_, s.binning) - s.width, offset_x_increment(s.binning)); }
            case OFFSET_Y_LIMIT:    { return height_max(model_, s.binning) - s.height; }
            case OFFSET_X_INC:      { return offset_x_increment(s.binning); }
            case BINNING:           { return s.binning; }
            case BINNING_MODE:      { return static_cast<uint64_t>(s.sum); }
            case SENSOR_MODE:       { return static_cast<uint64_t>(s.mode); }
            case PAYLOAD_SIZE:      { return payload_size(model_, s); }
            case TL_PARAMS_LOCKED:  { return static_cast<uint64_t>(acquiring()); }
            case ACQUISITION_MODE:  { return static_cast<uint64_t>(s.single_frame); }
            case EXPOSURE_TIME:     { return std::bit_cast<uint64_t>(s.exposure); }
            case FRAME_RATE_ENABLE: { return static_cast<uint64_t>(s.rate_enabled); }
            case FRAME_RATE:        { return std::bit_cast<uint64_t>(s.rate); }
            case THROUGHPUT:        { return s.throughput * THROUGHPUT_STEP; }
            case GAIN:              { return s.gain; }
            case BLACK_LEVEL:       { return s.black_level; }
            case BALANCE:
            case BALANCE + 4:
            case BALANCE + 8:       { return s.balance[(address - BALANCE) / 4]; }
            case SENSOR_WIDTH:      { return model_.sensor_width; }
            case SENSOR_HEIGHT:     { return model_.sensor_height; }
            case TEMPERATURE:
            {
                std::array<uint8_t, 8> temperatures{};
                auto done = requests_.read(TEMPERATURES, temperatures);
                if (not done)
                {
                    return std::unexpected(done.error());
                }
                auto const tenths = static_cast<int16_t>(load<std::endian::little, uint16_t>(temperatures.data()));
                return static_cast<uint32_t>(static_cast<int32_t>(tenths));
            }
            default:
            {
                return make_unexpected(Errc::invalid_address);
            }
        }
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

    result<void> Registers::store(uint64_t address, uint64_t value)
    {
        using namespace address;
        Settings& s = settings_;
        switch (address)
        {
            case PIXEL_FORMAT:
            {
                if (value != model_.pixel_format_8bit and value != model_.pixel_format_16bit)
                {
                    return make_unexpected(Errc::invalid_value);
                }
                s.pixel_format = static_cast<uint32_t>(value);
                return {};
            }
            case WIDTH:
            {
                if (value < SIZE_MIN or value % 4 != 0 or value + s.offset_x > width_max(model_, s.binning))
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.width = static_cast<uint32_t>(value);
                return {};
            }
            case HEIGHT:
            {
                if (value < SIZE_MIN or value % 2 != 0 or value + s.offset_y > height_max(model_, s.binning))
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.height = static_cast<uint32_t>(value);
                return {};
            }
            case OFFSET_X:
            {
                if (value % offset_x_increment(s.binning) != 0 or value + s.width > width_max(model_, s.binning))
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.offset_x = static_cast<uint32_t>(value);
                return {};
            }
            case OFFSET_Y:
            {
                if (value % 2 != 0 or value + s.height > height_max(model_, s.binning))
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.offset_y = static_cast<uint32_t>(value);
                return {};
            }
            case BINNING:
            {
                if (value < 1 or value > BINNING_MAX)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.binning = static_cast<uint32_t>(value);
                clamp_geometry();
                return {};
            }
            case BINNING_MODE:
            case SENSOR_MODE:
            case ACQUISITION_MODE:
            case FRAME_RATE_ENABLE:
            {
                if (value > 1)
                {
                    return make_unexpected(Errc::invalid_value);
                }
                bool const on = value == 1;
                switch (address)
                {
                    case BINNING_MODE:     { s.sum = on; break; }
                    case SENSOR_MODE:      { s.mode = static_cast<SensorMode>(value); break; }
                    case ACQUISITION_MODE: { s.single_frame = on; break; }
                    default:               { s.rate_enabled = on; break; }
                }
                return {};
            }
            case ACQUISITION_START:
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
            }
            case ACQUISITION_STOP:
            {
                if (not acquiring())
                {
                    return {};
                }
                return acquisition_->stop();
            }
            case EXPOSURE_TIME:
            case FRAME_RATE:
            {
                double const number = std::bit_cast<double>(value);
                double minimum = EXPOSURE_MIN;
                double maximum = EXPOSURE_MAX;
                if (address == FRAME_RATE)
                {
                    minimum = RATE_MIN;
                    maximum = RATE_MAX;
                }
                if (not (number >= minimum and number <= maximum))
                {
                    return make_unexpected(Errc::out_of_range);
                }
                if (address == FRAME_RATE)
                {
                    s.rate = number;
                }
                else
                {
                    s.exposure = number;
                }
                return {};
            }
            case THROUGHPUT:
            {
                if (value % THROUGHPUT_STEP != 0 or value < THROUGHPUT_MIN * THROUGHPUT_STEP or value > 100 * THROUGHPUT_STEP)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                s.throughput = static_cast<uint32_t>(value / THROUGHPUT_STEP);
                return {};
            }
            case GAIN:
            {
                if (value > model_.gain_max)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                if (acquiring())
                {
                    auto done = write_gain(requests_, model_, static_cast<uint32_t>(value));
                    if (not done)
                    {
                        return done;
                    }
                }
                s.gain = static_cast<uint32_t>(value);
                return {};
            }
            case BLACK_LEVEL:
            {
                if (value > BLACK_LEVEL_MAX)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                Settings candidate = s;
                candidate.black_level = static_cast<uint32_t>(value);
                if (acquiring())
                {
                    auto done = write_black_level(requests_, model_, candidate);
                    if (not done)
                    {
                        return done;
                    }
                }
                s = candidate;
                return {};
            }
            case BALANCE:
            case BALANCE + 4:
            case BALANCE + 8:
            {
                if (value < BALANCE_MIN or value > BALANCE_MAX)
                {
                    return make_unexpected(Errc::out_of_range);
                }
                Settings candidate = s;
                candidate.balance[(address - BALANCE) / 4] = static_cast<uint16_t>(value);
                if (acquiring())
                {
                    auto done = write_balance(requests_, candidate);
                    if (not done)
                    {
                        return done;
                    }
                }
                s = candidate;
                return {};
            }
            default:
            {
                return make_unexpected(Errc::not_writable);
            }
        }
    }
}
