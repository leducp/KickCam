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

    class Acquisition : public VirtualRegisters::Acquisition
    {
    public:
        virtual result<void> trigger() = 0;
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

        // Hides VirtualRegisters::attach: TriggerSoftware calls the attached acquisition.
        void attach(touptek::Acquisition* acquisition);

    private:
        void clamp_geometry();

        Model const& model_;
        VendorRequests& requests_;
        Settings settings_;
        touptek::Acquisition* acquisition_{nullptr};
    };
}

#endif
