#ifndef KICKCAM_GENAPI_NODE_H
#define KICKCAM_GENAPI_NODE_H

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "kickcam/Error.h"

namespace kickcam::genapi
{
    enum class Access
    {
        NI, // not implemented
        NA, // not available
        WO,
        RO,
        RW,
    };

    // RO or RW.
    bool readable(Access access);

    // WO or RW.
    bool writable(Access access);

    class Node
    {
    public:
        virtual ~Node() = default;

        virtual std::string const& name() const = 0;

        // Combines the node's own access with pIsImplemented, pIsAvailable, ImposedAccessMode and pIsLocked.
        virtual result<Access> access() const = 0;
    };

    class Integer : public Node
    {
    public:
        virtual result<int64_t> get() const = 0;

        // Fails with Errc::out_of_range when the value is outside min and max, or off the inc grid.
        virtual result<void> set(int64_t value) = 0;

        virtual result<int64_t> min() const = 0;
        virtual result<int64_t> max() const = 0;
        virtual result<int64_t> inc() const = 0;

        // Empty when the XML gives none.
        virtual std::string const& unit() const = 0;
    };

    class Float : public Node
    {
    public:
        virtual result<double> get() const = 0;

        // Fails with Errc::out_of_range when the value is outside min and max. The device rounds or rejects a value off inc.
        virtual result<void> set(double value) = 0;

        virtual result<double> min() const = 0;
        virtual result<double> max() const = 0;

        // Empty when the feature has no increment.
        virtual result<std::optional<double>> inc() const = 0;

        // Empty when the XML gives none.
        virtual std::string const& unit() const = 0;
    };

    class Boolean : public Node
    {
    public:
        virtual result<bool> get() const = 0;
        virtual result<void> set(bool value) = 0;
    };

    class Command : public Node
    {
    public:
        virtual result<void> execute() = 0;

        // A command whose register cannot be read is always done.
        virtual result<bool> is_done() const = 0;
    };

    class EnumEntry : public Node
    {
    public:
        virtual int64_t value() const = 0;
    };

    class Enumeration : public Node
    {
    public:
        // Name of the current entry.
        virtual result<std::string_view> get() const = 0;
        virtual result<void> set(std::string_view entry) = 0;

        virtual result<int64_t> get_int() const = 0;
        virtual result<void> set_int(int64_t value) = 0;

        // Entries belong to their enumeration and are not in the node map: their names repeat across enumerations.
        virtual std::vector<EnumEntry const*> entries() const = 0;
    };

    class String : public Node
    {
    public:
        virtual result<std::string> get() const = 0;

        // Fails with Errc::out_of_range when the value does not fit the register.
        virtual result<void> set(std::string_view value) = 0;
    };

    class Register : public Node
    {
    public:
        virtual result<std::vector<uint8_t>> get() const = 0;

        // Fails with Errc::out_of_range when the size differs from the register length.
        virtual result<void> set(std::span<uint8_t const> data) = 0;
    };

    class Category : public Node
    {
    public:
        virtual std::span<Node* const> features() const = 0;
    };
}

#endif
