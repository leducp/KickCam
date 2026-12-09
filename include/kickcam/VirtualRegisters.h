#ifndef KICKCAM_VIRTUAL_REGISTERS_H
#define KICKCAM_VIRTUAL_REGISTERS_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Node.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    constexpr std::size_t VIRTUAL_FEATURES_MAX = 4096;

    enum class FeatureKind
    {
        integer,
        floating,
        boolean,
        enumeration,
        command,
        string,
    };

    enum class FeatureVisibility
    {
        beginner,
        expert,
        invisible,
    };

    struct FeatureEntry
    {
        std::string name;
        int64_t value;
        std::string display_name{};
        std::string available{}; // a feature that reads 0 while the entry is not available
    };

    struct VirtualFeature
    {
        std::string name;
        FeatureKind kind;
        std::string category{}; // none: a helper other features point to
        std::string display_name{};
        std::string description{};
        genapi::Access access{genapi::Access::RW};
        FeatureVisibility visibility{FeatureVisibility::beginner};
        bool custom{false};     // not an SFNC feature: the Custom NameSpace
        int length{4};          // 1, 2, 4 or 8; a float is always 8
        bool is_signed{false};
        // Choose at most one lock. A locked feature rejects writes with Errc::locked.
        bool stream_locked{false};              // locked while params_locked()
        std::function<result<bool>()> locked{}; // a dynamic lock, read through a register of its own
        // Each bound is either a number or a feature reference.
        std::string min{};
        std::string p_min{};
        std::string max{};
        std::string p_max{};
        std::string inc{};
        std::string p_inc{};
        std::string unit{};
        std::string formula_to{}; // a Converter in front of an integer register
        std::string formula_from{};
        std::vector<FeatureEntry> entries{};
        std::vector<std::string> selected{};
        std::string constant{};              // the node's Value: no register
        std::function<result<int64_t>()> get{};
        std::function<result<void>(int64_t)> set{};
        std::function<result<double>()> get_float{};
        std::function<result<void>(double)> set_float{};
    };

    // Feature registers start at 0x1000'0000, 16 bytes apart, with the lock 8 bytes after each value. Access must match
    // the address and size. DeviceScanType reads Areascan3D when a feature belongs to Scan3dControl.
    class VirtualRegisters : public genapi::Port
    {
    public:
        // The stream behind AcquisitionStart and AcquisitionStop.
        class Acquisition
        {
        public:
            virtual ~Acquisition() = default;

            // Errc::busy leaves a start under way: the next AcquisitionStart resumes it from ready_at().
            virtual result<void> start() = 0;
            // Also called while not acquiring: a stream may still owe its stop sequence.
            virtual result<void> stop() = 0;
            virtual bool acquiring() const = 0;
            virtual steady_clock::time_point ready_at() const;
        };

        VirtualRegisters(std::string prefix);
        VirtualRegisters(VirtualRegisters const&) = delete; // the features capture this
        VirtualRegisters& operator=(VirtualRegisters const&) = delete;

        // Asserts that the name is new, that the register space has room, and an access of RO, WO or RW.
        void add(VirtualFeature feature);

        // The host sets TLParamsLocked before AcquisitionStart and clears it after AcquisitionStop. It also reads 1
        // during acquisition.
        void add_params_lock(std::function<bool()> acquiring);
        bool params_locked() const;

        // AcquisitionStart fails with Errc::not_available while nothing is attached and does nothing while acquiring,
        // unless it resumes a busy start. AcquisitionStop ends a busy start.
        void add_acquisition();
        void attach(Acquisition* acquisition);
        Acquisition* acquisition() const;
        bool acquiring() const;
        // When a busy start can resume: the attached acquisition's ready_at(), min without one.
        steady_clock::time_point ready_at() const;

        bool contains(std::string_view name) const;
        uint64_t address(std::string_view name) const;

        // Root lists nonempty categories in this order. Every feature's category must appear.
        std::string xml(std::string_view model, std::string_view vendor, std::vector<std::string> const& categories) const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        std::size_t index_of(std::string_view name) const;
        VirtualFeature const* at(uint64_t address, std::size_t size) const;
        result<bool> is_locked(VirtualFeature const& feature) const;
        void describe(std::string& xml, VirtualFeature const& feature, uint64_t address) const;

        std::string prefix_;
        std::vector<VirtualFeature> features_;
        std::function<bool()> acquiring_{};
        Acquisition* acquisition_{nullptr};
        bool starting_{false}; // the last start answered busy
        bool host_locked_{false};
    };
}

#endif
