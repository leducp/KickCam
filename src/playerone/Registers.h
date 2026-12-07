#ifndef KICKCAM_PLAYERONE_REGISTERS_H
#define KICKCAM_PLAYERONE_REGISTERS_H

#include <cstdint>
#include <functional>
#include <string>

#include "VirtualDevice.h"
#include "kickcam/Error.h"
#include "playerone/Model.h"
#include "playerone/Requests.h"
#include "playerone/Settings.h"

namespace kickcam::playerone
{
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

    // The features, over the settings. Gain, black level and white balance reach the camera at once; the other settings
    // at the next acquisition start, and are locked while acquiring.
    class Registers : public VirtualDevice
    {
    public:
        Registers(Model const& model, Requests& requests, Identity const& identity);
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
        Requests& requests_;
        Settings settings_;
        uint32_t balance_{0}; // BalanceRatioSelector: red, green, blue
        Acquisition* acquisition_{nullptr};
    };
}

#endif
