#ifndef KICKCAM_PLAYERONE_REGISTERS_H
#define KICKCAM_PLAYERONE_REGISTERS_H

#include <cstdint>
#include <functional>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/VirtualRegisters.h"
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

    class Acquisition
    {
    public:
        virtual ~Acquisition() = default;

        virtual result<void> start() = 0;
        virtual result<void> stop() = 0;
        virtual bool acquiring() const = 0;
    };

    // Gain, black level and white balance apply immediately. Other settings wait for acquisition start and stay locked
    // during acquisition.
    class Registers : public VirtualRegisters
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
