#ifndef KICKCAM_VIRTUAL_DEVICE_H
#define KICKCAM_VIRTUAL_DEVICE_H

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

    // A feature and the register behind it.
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
        // Both locks also make the register refuse writes with Errc::locked while they hold.
        bool stream_locked{false};              // locked while params_locked()
        std::function<result<bool>()> locked{}; // a dynamic lock, read through a register of its own
        // A bound is a number (min) or the feature that holds it (p_min), never both.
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
        std::vector<std::string> selected{}; // the features this selector selects
        std::string constant{};              // the node's Value: no register
        std::function<result<int64_t>()> get{};
        std::function<result<void>(int64_t)> set{};
        std::function<result<double>()> get_float{};
        std::function<result<void>(double)> set_float{};
    };

    // "Power Line Frequency" gives "PowerLineFrequency"; the prefix goes before a leading digit or an empty result.
    std::string identifier(std::string_view label, std::string_view prefix);

    // The features of a device KickCam describes itself: their GenICam XML, and the register space it addresses. A
    // feature's value is at 0x1000_0000 + 16 * its index, clear of the GigE Vision bootstrap registers, and its lock 8
    // bytes further. Only exact accesses succeed. Starts with the SFNC version, DeviceTLType and DeviceScanType, which
    // reads Areascan3D once a feature is in Scan3dControl.
    class VirtualDevice : public genapi::Port
    {
    public:
        // prefix: of the names of the registers and helper nodes.
        VirtualDevice(std::string prefix);
        VirtualDevice(VirtualDevice const&) = delete; // the features capture this

        // Asserts that the name is new and that the register space has room.
        void add(Feature feature);

        // Adds TLParamsLocked, in TransportLayerControl: the host writes 1 before AcquisitionStart and 0 after
        // AcquisitionStop, and it reads 1 while acquiring as well.
        void add_params_lock(std::function<bool()> acquiring);
        // What TLParamsLocked reads.
        bool params_locked() const;

        bool contains(std::string_view name) const;
        uint64_t address(std::string_view name) const;

        // Root lists the categories in this order, without the empty ones. Asserts that they hold every feature's category.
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
