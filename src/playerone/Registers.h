#ifndef KICKCAM_PLAYERONE_REGISTERS_H
#define KICKCAM_PLAYERONE_REGISTERS_H

#include <cstdint>
#include <functional>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/VirtualRegisters.h"
#include "playerone/Model.h"
#include "playerone/VendorRequests.h"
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

    // Gain, black level, white balance and an exposure below LONG_EXPOSURE apply immediately. Other settings wait for
    // acquisition start and stay locked during acquisition.
    class Registers : public VirtualRegisters
    {
    public:
        Registers(Model const& model, VendorRequests& requests, Identity const& identity);
        Registers(Registers const&) = delete; // the features capture this

        Settings const& settings() const;
        std::string xml() const;

    private:
        void clamp_geometry();

        Model const& model_;
        VendorRequests& requests_;
        Settings settings_;
        uint32_t balance_{0}; // BalanceRatioSelector: red, green, blue
    };
}

#endif
