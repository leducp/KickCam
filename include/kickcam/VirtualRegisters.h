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
#include "kickcam/genapi/Node.h"
#include "kickcam/genapi/Port.h"

namespace kickcam
{
    constexpr std::size_t FEATURES_MAX = 4096;

    enum class Kind
    {
        integer,
        floating,
        boolean,
        enumeration,
        command,
        string,
    };

    enum class Visibility
    {
        beginner,
        expert,
        invisible,
    };

    struct Entry
    {
        std::string name;
        int64_t value;
        std::string display_name{};
        std::string available{}; // a feature that reads 0 while the entry is not available
    };

    struct Feature
    {
        std::string name;
        Kind kind;
        std::string category{}; // none: a helper other features point to
        std::string display_name{};
        std::string description{};
        genapi::Access access{genapi::Access::RW};
        Visibility visibility{Visibility::beginner};
        bool custom{false};     // not an SFNC feature: the Custom NameSpace
        int length{4};          // 8 for a 64-bit integer; a float is always 8
        bool is_signed{false};
        // Both locks make register writes fail with Errc::locked.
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
        std::vector<Entry> entries{};
        std::vector<std::string> selected{};
        std::string constant{};              // the node's Value: no register
        std::function<result<int64_t>()> get{};
        std::function<result<void>(int64_t)> set{};
        std::function<result<double>()> get_float{};
        std::function<result<void>(double)> set_float{};
    };

    // Converts labels to PascalCase. Prefixes an empty result or a leading digit.
    std::string identifier(std::string_view label, std::string_view prefix);

    // Feature registers start at 0x1000'0000, 16 bytes apart, with the lock 8 bytes after each value. Access must match
    // the address and size. DeviceScanType reads Areascan3D when a feature belongs to Scan3dControl.
    class VirtualRegisters : public genapi::Port
    {
    public:
        VirtualRegisters(std::string prefix);
        VirtualRegisters(VirtualRegisters const&) = delete; // the features capture this

        // Asserts that the name is new and that the register space has room.
        void add(Feature feature);

        // The host sets TLParamsLocked before AcquisitionStart and clears it after AcquisitionStop. It also reads 1
        // during acquisition.
        void add_params_lock(std::function<bool()> acquiring);
        bool params_locked() const;

        bool contains(std::string_view name) const;
        uint64_t address(std::string_view name) const;

        // Root lists nonempty categories in this order. Every feature's category must appear.
        std::string xml(std::string_view model, std::string_view vendor, std::vector<std::string> const& categories) const;

        result<void> read(uint64_t address, std::span<uint8_t> data) override;
        result<void> write(uint64_t address, std::span<uint8_t const> data) override;

    private:
        // features_.size() when absent.
        std::size_t index_of(std::string_view name) const;
        // nullptr when no register of this size starts at address.
        Feature const* at(uint64_t address, std::size_t size) const;
        result<bool> is_locked(Feature const& feature) const;
        void describe(std::string& xml, Feature const& feature, uint64_t address) const;

        std::string prefix_;
        std::vector<Feature> features_;
        std::function<bool()> acquiring_{};
        bool host_locked_{false};
    };
}

#endif
