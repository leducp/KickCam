#ifndef KICKCAM_TOUPTEK_REGISTERS_H
#define KICKCAM_TOUPTEK_REGISTERS_H

#include <cstdint>
#include <functional>
#include <string>

#include "VirtualDevice.h"
#include "kickcam/Error.h"
#include "touptek/Model.h"
#include "touptek/VendorRequests.h"
#include "touptek/Settings.h"

namespace kickcam::touptek
{
    struct Identity
    {
        std::string vendor;
        std::string model;
        std::string serial;
        std::string firmware;
        std::string hardware;
    };

    // What AcquisitionStart, AcquisitionStop and TriggerSoftware drive: the stream.
    class Acquisition
    {
    public:
        virtual ~Acquisition() = default;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual result<void> trigger() = 0;
        virtual bool acquiring() const = 0;
    };

    // The features, over the settings. Exposure, gain and black level reach the camera at once while acquiring; the
    // other settings at the next acquisition start, and are locked while acquiring.
    class Registers : public VirtualDevice
    {
    public:
        Registers(Model const& model, VendorRequests& requests, Identity const& identity);
        Registers(Registers const&) = delete; // the features capture this

        Settings const& settings() const;
        std::string xml() const;

        // AcquisitionStart fails with Errc::not_available while no acquisition is attached.
        void attach(Acquisition* acquisition);
        bool attached() const;

    private:
        bool acquiring() const;
        void clamp_geometry();
        result<void> commit(Settings const& candidate, std::function<result<void>()> const& program);

        Model const& model_;
        VendorRequests& requests_;
        Settings settings_;
        Acquisition* acquisition_{nullptr};
    };
}

#endif
