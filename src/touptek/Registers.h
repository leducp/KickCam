#ifndef KICKCAM_TOUPTEK_REGISTERS_H
#define KICKCAM_TOUPTEK_REGISTERS_H

#include <cstdint>
#include <functional>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/VirtualRegisters.h"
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

    class Acquisition
    {
    public:
        virtual ~Acquisition() = default;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual result<void> trigger() = 0;
        virtual bool acquiring() const = 0;
    };

    // Exposure, gain and black level apply during acquisition. Other settings wait for the next start and stay locked
    // during acquisition.
    class Registers : public VirtualRegisters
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
