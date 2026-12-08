#include <algorithm>
#include <array>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "kickcam/bytes.h"
#include "touptek/Program.h"

namespace kickcam::touptek
{
    namespace
    {
        constexpr uint16_t STANDBY = 0x3000;
        constexpr uint16_t HOLD = 0x3007;
        constexpr uint16_t ARM = 0x3009;
        constexpr uint16_t MODE_END = 0x3101;
        constexpr uint16_t BLACK_LEVEL = 0x3015;
        constexpr uint16_t GAIN = 0x301f;
        constexpr uint16_t SHUTTER = 0x3034;
        constexpr uint16_t WINDOW_X = 0x319c;
        constexpr uint16_t WINDOW_WIDTH = 0x319e;
        constexpr uint16_t WINDOW_Y = 0x31a0;
        constexpr uint16_t WINDOW_HEIGHT = 0x31a2;
        constexpr uint16_t WINDOW_ENABLE_Y = 0x31a4;
        constexpr uint16_t WINDOW_ENABLE_X = 0x31a5;

        constexpr uint16_t FRAME_COUNT = 0x0A00;
        constexpr uint16_t FRAME_LENGTH_HIGH = 0x4000;
        constexpr uint16_t FRAME_LENGTH_LOW = 0x5000;
        constexpr uint16_t LINE_LENGTH = 0x8000;
        constexpr uint16_t OUTPUT_WIDTH = 0xA200;
        constexpr uint16_t OUTPUT_HEIGHT = 0xA400;
        constexpr uint16_t START_X = 0xA600;
        constexpr uint16_t START_Y = 0xA800;

        constexpr std::size_t SERIAL_LENGTH = 32;
        constexpr std::size_t SERIAL_TRAILER = 16;
        constexpr std::size_t SERIAL_FIELD_MIN = 9;

        // The vendor software always pauses there; whether the camera needs it is unknown.
        constexpr milliseconds WAKE_PAUSE{100};
        constexpr milliseconds TABLE_PAUSE{6};
        constexpr milliseconds STANDBY_PAUSE{26};

        // Stops at the first failure; done() returns it.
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

            // Low byte first.
            Writer& sensor16(uint16_t reg, uint16_t value)
            {
                return sensor(reg, static_cast<uint8_t>(value)).sensor(reg + 1, static_cast<uint8_t>(value >> 8));
            }

            Writer& controller(uint16_t reg, uint16_t value)
            {
                if (done_)
                {
                    done_ = requests_.controller(reg, value);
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

        Writer& exposure(Writer& writer, Model const& model, Settings const& settings)
        {
            Timing const t = timing(model, settings);
            return writer.sensor(HOLD, 1)
                   .sensor(SHUTTER, static_cast<uint8_t>(t.shutter))
                   .sensor(SHUTTER + 1, static_cast<uint8_t>(t.shutter >> 8))
                   .sensor(SHUTTER + 2, static_cast<uint8_t>(t.shutter >> 16))
                   .sensor(HOLD, 0)
                   .controller(FRAME_LENGTH_HIGH, static_cast<uint16_t>(t.frame_length >> 16))
                   .controller(FRAME_LENGTH_LOW, static_cast<uint16_t>(t.frame_length));
        }

        Writer& gain(Writer& writer, uint32_t gain)
        {
            return writer.sensor(HOLD, 1).sensor16(GAIN, static_cast<uint16_t>(gain)).sensor(HOLD, 0);
        }

        Writer& black_level(Writer& writer, Model const& model, Settings const& settings)
        {
            return writer.sensor(HOLD, 1).sensor16(BLACK_LEVEL, black_level_code(model, settings)).sensor(HOLD, 0);
        }

        Writer& window(Writer& writer, Model const& model, Settings const& s)
        {
            if (s.binning == 1)
            {
                writer.sensor(WINDOW_ENABLE_X, 1)
                .sensor(WINDOW_ENABLE_Y, 1)
                .sensor16(WINDOW_X, static_cast<uint16_t>(s.offset_x + model.window_x_extra))
                .sensor16(WINDOW_Y, static_cast<uint16_t>(s.offset_y))
                .sensor16(WINDOW_WIDTH, static_cast<uint16_t>(s.width + model.window_width_extra))
                .sensor16(WINDOW_HEIGHT, static_cast<uint16_t>(s.height + model.window_height_extra));
            }
            uint16_t start_x = model.start_x;
            uint16_t start_y = model.start_y;
            if (s.binning != 1)
            {
                start_x = static_cast<uint16_t>(model.start_x + s.offset_x / 10);
                start_y = static_cast<uint16_t>(model.binned_start_y + s.offset_y);
            }
            return writer.controller(OUTPUT_WIDTH, static_cast<uint16_t>(s.width / 10))
                   .controller(OUTPUT_HEIGHT, static_cast<uint16_t>(s.height))
                   .controller(START_X, start_x)
                   .controller(START_Y, start_y);
        }
    }

    result<void> wake(VendorRequests& requests)
    {
        auto done = requests.announce_key();
        for (RunState state : {RunState::reset, RunState::stopped, RunState::reset})
        {
            if (done)
            {
                done = requests.run_state(state);
            }
        }
        if (not done)
        {
            return done;
        }
        std::this_thread::sleep_for(WAKE_PAUSE);
        auto identity = requests.read(IDENTITY);
        if (not identity)
        {
            return std::unexpected(identity.error());
        }
        if (*identity == 0x0000 or *identity == 0x9999)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return {};
    }

    result<std::string> read_serial(VendorRequests& requests)
    {
        std::array<uint8_t, 4> field{};
        auto done = requests.eeprom(0, field);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        std::size_t const offset = load<std::endian::little, uint32_t>(field.data());
        if (offset < SERIAL_FIELD_MIN or offset > EEPROM_SIZE - SERIAL_LENGTH - SERIAL_TRAILER)
        {
            return make_unexpected(Errc::protocol_error);
        }

        // Only reads at offsets aligned on EEPROM_READ_MAX were seen.
        std::string serial(SERIAL_LENGTH, '\0');
        std::size_t const end = offset + SERIAL_LENGTH;
        std::vector<uint8_t> piece;
        for (std::size_t start = offset / EEPROM_READ_MAX * EEPROM_READ_MAX; start < end; start += EEPROM_READ_MAX)
        {
            piece.assign(std::max<std::size_t>(field.size(), std::min(EEPROM_READ_MAX, end - start)), 0);
            done = requests.eeprom(start, piece);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            for (std::size_t i = std::max(start, offset); i < std::min(end, start + piece.size()); ++i)
            {
                serial[i - offset] = static_cast<char>(piece[i - start]);
            }
        }
        serial.resize(std::min(serial.size(), serial.find('\0')));
        return serial;
    }

    milliseconds pause_before(Step step)
    {
        switch (step)
        {
            case Step::stop:
            case Step::arm:
            case Step::init:     { return WAKE_PAUSE; }
            case Step::table:
            case Step::mode:     { return TABLE_PAUSE; }
            case Step::settings: { return STANDBY_PAUSE; }
            case Step::halt:
            case Step::begin:
            case Step::run:      { return 0ms; }
        }
        return 0ms;
    }

    result<void> write_step(VendorRequests& requests, Model const& model, Settings const& settings, Step step)
    {
        Writer writer{requests};
        switch (step)
        {
            case Step::halt:
            {
                writer.controller(FRAME_COUNT, 0).controller(FRAME_COUNT, 0).sensor(ARM, 1);
                break;
            }
            case Step::stop:
            {
                auto done = requests.run_state(RunState::stopped);
                if (done)
                {
                    done = requests.end_stop();
                }
                return done;
            }
            case Step::begin:
            {
                return requests.begin_start();
            }
            case Step::arm:
            {
                writer.sensor(ARM, 1);
                break;
            }
            case Step::init:
            case Step::table:
            {
                std::span<SensorWrite const> writes = std::span{model.init}.first(model.init_pause);
                if (step == Step::table)
                {
                    writes = std::span{model.init}.subspan(model.init_pause);
                }
                for (SensorWrite const& write : writes)
                {
                    writer.sensor(write.reg, write.value);
                }
                break;
            }
            case Step::mode:
            {
                for (SensorWrite const& write : model.setup)
                {
                    writer.sensor(write.reg, write.value);
                }
                for (ModeWrite const& write : model.modes[std::to_underlying(mode_of(model, settings))])
                {
                    if (write.controller)
                    {
                        writer.controller(write.reg, write.value);
                    }
                    else
                    {
                        writer.sensor(write.reg, static_cast<uint8_t>(write.value));
                    }
                }
                writer.sensor(MODE_END, 0x30);
                window(writer, model, settings).controller(LINE_LENGTH, timing(model, settings).line_period);
                exposure(writer, model, settings).sensor(HOLD, 0).sensor(STANDBY, 0);
                break;
            }
            case Step::settings:
            {
                writer.controller(FRAME_COUNT, 0);
                exposure(writer, model, settings);
                gain(writer, settings.gain);
                black_level(writer, model, settings);
                break;
            }
            case Step::run:
            {
                return requests.run_state(RunState::streaming);
            }
        }
        return writer.done();
    }

    result<void> trigger(VendorRequests& requests, uint16_t frames)
    {
        Writer writer{requests};
        return writer.controller(FRAME_COUNT, 0).controller(FRAME_COUNT, frames).done();
    }

    result<void> write_exposure(VendorRequests& requests, Model const& model, Settings const& settings)
    {
        Writer writer{requests};
        return exposure(writer, model, settings).done();
    }

    result<void> write_gain(VendorRequests& requests, uint32_t value)
    {
        Writer writer{requests};
        return gain(writer, value).done();
    }

    result<void> write_black_level(VendorRequests& requests, Model const& model, Settings const& settings)
    {
        Writer writer{requests};
        return black_level(writer, model, settings).done();
    }
}
