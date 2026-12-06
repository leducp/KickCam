#ifndef KICKCAM_PLAYERONE_REGISTERS_H
#define KICKCAM_PLAYERONE_REGISTERS_H

#include <cstdint>
#include <span>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"
#include "playerone/Model.h"
#include "playerone/Requests.h"
#include "playerone/Settings.h"

namespace kickcam::playerone
{
    // Little-endian registers, 4 bytes unless noted. Only exact accesses succeed.
    namespace address
    {
        constexpr uint64_t PIXEL_FORMAT = 0x0000;
        constexpr uint64_t WIDTH = 0x0004;
        constexpr uint64_t HEIGHT = 0x0008;
        constexpr uint64_t OFFSET_X = 0x000C;
        constexpr uint64_t OFFSET_Y = 0x0010;
        constexpr uint64_t WIDTH_MAX = 0x0014;
        constexpr uint64_t HEIGHT_MAX = 0x0018;
        constexpr uint64_t WIDTH_LIMIT = 0x001C;    // at the current offset
        constexpr uint64_t HEIGHT_LIMIT = 0x0020;
        constexpr uint64_t OFFSET_X_LIMIT = 0x0024; // at the current size
        constexpr uint64_t OFFSET_Y_LIMIT = 0x0028;
        constexpr uint64_t OFFSET_X_INC = 0x002C;
        constexpr uint64_t BINNING = 0x0030;
        constexpr uint64_t BINNING_MODE = 0x0034;   // 0 average, 1 sum
        constexpr uint64_t SENSOR_MODE = 0x0038;
        constexpr uint64_t PAYLOAD_SIZE = 0x003C;
        constexpr uint64_t TL_PARAMS_LOCKED = 0x0040;
        constexpr uint64_t ACQUISITION_MODE = 0x0044; // 0 continuous, 1 single frame
        constexpr uint64_t ACQUISITION_START = 0x0048;
        constexpr uint64_t ACQUISITION_STOP = 0x004C;
        constexpr uint64_t EXPOSURE_TIME = 0x0050;  // double, us
        constexpr uint64_t FRAME_RATE_ENABLE = 0x0058;
        constexpr uint64_t FRAME_RATE = 0x0060;     // double
        constexpr uint64_t THROUGHPUT = 0x0068;     // bytes per second
        constexpr uint64_t GAIN = 0x006C;           // 0.1 dB
        constexpr uint64_t BLACK_LEVEL = 0x0070;
        constexpr uint64_t BALANCE = 0x0074;        // + 4 * (red, green, blue)
        constexpr uint64_t TEMPERATURE = 0x0080;    // 0.1 C, signed
        constexpr uint64_t SENSOR_WIDTH = 0x0084;
        constexpr uint64_t SENSOR_HEIGHT = 0x0088;
        constexpr uint64_t VENDOR = 0x0100;         // strings of STRING_SIZE bytes
        constexpr uint64_t MODEL = 0x0120;
        constexpr uint64_t SERIAL = 0x0140;
        constexpr uint64_t FIRMWARE = 0x0160;
        constexpr uint64_t STRING_SIZE = 0x20;
    }

    constexpr uint64_t THROUGHPUT_STEP = LINK_RATE / 100;

    struct Identity
    {
        std::string vendor;
        std::string model;
        std::string serial;
        std::string firmware;
    };

    // What AcquisitionStart and AcquisitionStop drive: the stream.
    class Acquisition
    {
    public:
        virtual ~Acquisition() = default;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual bool acquiring() const = 0;
    };

    // The register space the XML describes, over the settings. Gain, black level and white balance reach the camera at
    // once; the other settings at the next acquisition start, and are locked while acquiring.
    class Registers : public genapi::Port
    {
    public:
        Registers(Model const& model, Requests& requests, Identity identity);

        Settings const& settings() const;

        // AcquisitionStart fails with Errc::not_available while no acquisition is attached.
        void attach(Acquisition* acquisition);
        bool attached() const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        bool acquiring() const;
        result<uint64_t> value_at(uint64_t address);
        result<void> store(uint64_t address, uint64_t value);
        void clamp_geometry();

        Model const& model_;
        Requests& requests_;
        Identity identity_;
        Settings settings_;
        Acquisition* acquisition_{nullptr};
    };
}

#endif
