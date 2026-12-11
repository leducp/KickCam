#include <array>

#include "kickcam/bytes.h"
#include "playerone/Program.h"

namespace kickcam::playerone
{
    namespace
    {
        constexpr uint8_t RUN = 0x00;
        constexpr uint8_t OUTPUT_FORMAT = 0x02;
        constexpr uint8_t LONG_MODE = 0x03;
        constexpr uint8_t BINNING = 0x04;
        constexpr uint8_t LONG_PHASE = 0x06;
        constexpr uint8_t CROP = 0x08;
        constexpr uint8_t WINDOW = 0x0C;
        constexpr uint8_t FRAME_TIMING = 0x14;
        constexpr uint8_t BALANCE_MODE = 0x19;
        constexpr uint8_t BALANCE = 0x1A;
        constexpr uint8_t EXPOSURE = 0x20;
        constexpr uint8_t COOLER = 0x25;
        constexpr uint8_t PACING = 0x28;
        constexpr uint8_t GEOMETRY_CHANGE = 0x38;

        constexpr uint16_t STANDBY = 0x000;
        constexpr uint16_t POWER = 0x19e;
        constexpr uint16_t WINDOW_ROWS = 0x008;
        constexpr uint16_t WINDOW_COLUMNS = 0x18c;
        constexpr uint16_t ROW_START = 0x006;
        constexpr uint16_t COLUMN_START = 0x0a6;
        constexpr uint16_t COLUMN_UPDATE = 0x0a5;
        constexpr uint16_t SHUTTER = 0x016;
        constexpr uint16_t ANALOG_CODE = 0x030;
        constexpr uint16_t BLACK_LEVEL = 0x040;

        class Writer
        {
        public:
            Writer(VendorRequests& requests)
                : requests_{requests}
            {
            }

            Writer& sensor(uint16_t reg, uint8_t value)
            {
                if (done_)
                {
                    done_ = requests_.sensor(reg, value);
                }
                return *this;
            }

            Writer& sensor16(uint16_t reg, uint16_t value)
            {
                std::array<uint8_t, 2> bytes{};
                store<std::endian::little>(bytes.data(), value);
                if (done_)
                {
                    done_ = requests_.sensor_burst(reg, bytes);
                }
                return *this;
            }

            Writer& sensor_pair(uint16_t reg, uint16_t value)
            {
                std::array<uint8_t, 4> bytes{};
                store<std::endian::little>(bytes.data(), value);
                store<std::endian::little>(bytes.data() + 2, value);
                if (done_)
                {
                    done_ = requests_.sensor_burst(reg, bytes);
                }
                return *this;
            }

            Writer& controller(uint8_t reg, uint8_t value)
            {
                if (done_)
                {
                    done_ = requests_.controller(reg, value);
                }
                return *this;
            }

            Writer& controller_burst(uint8_t reg, std::span<uint8_t const> values)
            {
                if (done_)
                {
                    done_ = requests_.controller_burst(reg, values);
                }
                return *this;
            }

            Writer& attenuator(uint8_t value)
            {
                if (done_)
                {
                    done_ = requests_.attenuator(value);
                }
                return *this;
            }

            Writer& stream(bool enable)
            {
                if (done_)
                {
                    done_ = requests_.stream(enable);
                }
                return *this;
            }

            result<void> done() const
            {
                return done_;
            }

        private:
            VendorRequests& requests_;
            result<void> done_{};
        };

        void gain_block(Writer& writer, Model const& model, uint32_t gain)
        {
            GainWrites const writes = gain_writes(model, gain);
            writer.sensor(0x02d, writes.m)
            .attenuator(writes.attenuation)
            .sensor(0x04d, writes.k)
            .sensor(0x1c4, writes.q1)
            .sensor(0x1c5, writes.q2)
            .sensor(0x1c6, writes.q2)
            .sensor16(ANALOG_CODE, writes.code);
        }

        void exposure_block(Writer& writer, Model const& model, Settings const& settings)
        {
            Timing const frame = timing(model, settings);
            std::array<uint8_t, 2> pace{};
            store<std::endian::little>(pace.data(), pacing(settings.throughput));
            std::array<uint8_t, 5> frame_timing{};
            store<std::endian::little>(frame_timing.data(), frame.line_period);
            store<std::endian::little>(std::span{frame_timing}.subspan(2), frame.frame_length);
            std::array<uint8_t, 4> ticks{};
            store<std::endian::little>(ticks.data(), frame.ticks);
            uint8_t long_mode = 0;
            if (frame.long_exposure)
            {
                long_mode = 1;
            }
            writer.sensor16(SHUTTER, frame.shutter)
            .controller_burst(PACING, pace)
            .controller_burst(FRAME_TIMING, frame_timing)
            .controller(LONG_MODE, long_mode)
            .controller_burst(EXPOSURE, ticks);
        }

        void balance_block(Writer& writer, Settings const& settings)
        {
            std::array<uint8_t, 6> bytes{};
            for (std::size_t i = 0; i < settings.balance.size(); ++i)
            {
                store<std::endian::little>(bytes.data() + 2 * i, settings.balance[i]);
            }
            writer.controller(BALANCE_MODE, 0x01).controller_burst(BALANCE, bytes);
        }
    }

    result<void> power_up(VendorRequests& requests, Model const& model)
    {
        Writer writer{requests};
        writer.controller(RUN, 0x04).controller(RUN, 0x00).sensor(POWER, 0x01).sensor(STANDBY, 0x04);
        for (SensorWrite const& write : model.wake)
        {
            writer.sensor(write.reg, write.value);
        }
        return writer.done();
    }

    result<void> wake(VendorRequests& requests)
    {
        Writer writer{requests};
        writer.controller(RUN, 0x00).sensor(POWER, 0x05).sensor(STANDBY, 0x05).stream(false).controller(RUN, 0x01)
        .controller(BALANCE_MODE, 0x01);
        return writer.done();
    }

    result<void> apply(VendorRequests& requests, Model const& model, Settings const& settings)
    {
        Writer writer{requests};
        auto const& table = model.tables[table_of(model, settings)];
        for (std::size_t i = 0; i < TABLE_SIZE; ++i)
        {
            writer.sensor(model.table_registers[i], table[i]);
        }

        uint32_t const window_width = settings.width * settings.binning;
        uint32_t const window_height = settings.height * settings.binning;
        uint32_t rows = window_height;
        if (settings.mode == SensorMode::normal)
        {
            rows += 2;
        }
        uint8_t format = 0x01;
        if (sixteen_bit(model, settings))
        {
            format = 0x82;
        }
        uint8_t binning = static_cast<uint8_t>(0x80 | (settings.binning - 1));
        if (settings.sum)
        {
            binning |= 0x10;
        }
        std::array<uint8_t, 8> window{};
        store<std::endian::little>(window.data(), static_cast<uint16_t>(window_width));
        store<std::endian::little>(window.data() + 2, static_cast<uint16_t>(window_height));
        store<std::endian::little>(window.data() + 4, payload_size(model, settings) / 4);
        constexpr std::array<uint8_t, 4> crop{0x00, 0x00, 0x12, 0x00};
        uint16_t const black_level = black_level_code(model, settings);

        writer.sensor16(WINDOW_ROWS, static_cast<uint16_t>(rows))
        .sensor16(WINDOW_COLUMNS, static_cast<uint16_t>(window_width + 4))
        .controller(OUTPUT_FORMAT, format)
        .controller(BINNING, binning)
        .controller(GEOMETRY_CHANGE, 0x00)
        .controller_burst(WINDOW, window)
        .sensor_pair(BLACK_LEVEL, black_level)
        .sensor16(ROW_START, static_cast<uint16_t>(settings.offset_y * settings.binning + 15))
        .sensor16(COLUMN_START, static_cast<uint16_t>(settings.offset_x * settings.binning / 16))
        .sensor(COLUMN_UPDATE, 0x01)
        .controller_burst(CROP, crop);

        exposure_block(writer, model, settings);
        gain_block(writer, model, settings.gain);
        writer.sensor_pair(BLACK_LEVEL, black_level);
        balance_block(writer, settings);
        return writer.done();
    }

    result<void> write_gain(VendorRequests& requests, Model const& model, uint32_t gain)
    {
        Writer writer{requests};
        gain_block(writer, model, gain);
        return writer.done();
    }

    result<void> write_exposure(VendorRequests& requests, Model const& model, Settings const& settings)
    {
        Writer writer{requests};
        exposure_block(writer, model, settings);
        return writer.done();
    }

    result<void> write_black_level(VendorRequests& requests, Model const& model, Settings const& settings)
    {
        return Writer{requests}.sensor_pair(BLACK_LEVEL, black_level_code(model, settings)).done();
    }

    result<void> write_balance(VendorRequests& requests, Settings const& settings)
    {
        Writer writer{requests};
        balance_block(writer, settings);
        return writer.done();
    }

    result<void> arm(VendorRequests& requests)
    {
        return Writer{requests}.stream(true).sensor(STANDBY, 0x04).sensor(POWER, 0x01).done();
    }

    result<void> go(VendorRequests& requests)
    {
        return requests.controller(RUN, 0x10);
    }

    result<void> halt(VendorRequests& requests)
    {
        return Writer{requests}.controller(RUN, 0x00).sensor(POWER, 0x05).sensor(STANDBY, 0x05).stream(false).done();
    }

    result<void> long_step(VendorRequests& requests, int step)
    {
        Writer writer{requests};
        switch (step)
        {
            case 0: { writer.controller(LONG_PHASE, 0x01); break; }
            case 1: { writer.sensor(POWER, 0x05).controller(LONG_PHASE, 0x03).controller(LONG_PHASE, 0x07); break; }
            case 2:
            {
                writer.controller(LONG_PHASE, 0x03).sensor(POWER, 0x01).controller(LONG_PHASE, 0x01).controller(LONG_PHASE, 0x09);
                break;
            }
            default: { writer.controller(LONG_PHASE, 0x00); break; }
        }
        return writer.done();
    }

    result<void> rest(VendorRequests& requests)
    {
        return requests.controller(COOLER, 0x00);
    }
}
