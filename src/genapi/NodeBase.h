#ifndef KICKCAM_GENAPI_NODE_BASE_H
#define KICKCAM_GENAPI_NODE_BASE_H

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    // The most restrictive of two accesses: RO and WO together give NA.
    Access combine(Access a, Access b);

    // Fails on an error, and on NI or NA.
    result<void> check_usable(result<Access> mode);

    // Fails on an error, NI, NA and WO.
    result<void> check_readable(result<Access> mode);

    // pIsImplemented, pIsAvailable, pIsLocked and ImposedAccessMode of a node.
    struct Conditions
    {
        // NI or NA when pIsImplemented or pIsAvailable is false, RW otherwise.
        result<Access> presence() const;

        // Turns a writable access into a read-only one while pIsLocked is true.
        result<Access> lock(result<Access> unlocked) const;

        result<void> check_writable(result<Access> unlocked) const;

        IntValue is_implemented{int64_t{1}};
        IntValue is_available{int64_t{1}};
        IntValue is_locked{int64_t{0}};
        Access imposed{Access::RW};
    };

    template<typename Interface>
    class NodeBase : public Interface
    {
    public:
        NodeBase(std::string name)
            : name_{std::move(name)}
        {
        }

        std::string const& name() const override
        {
            return name_;
        }

        result<Access> access() const override
        {
            return conditions.lock(unlocked_access());
        }

        Conditions conditions;

    protected:
        virtual result<Access> own_access() const
        {
            return Access::RW;
        }

        result<void> check_readable() const
        {
            return genapi::check_readable(access());
        }

        result<void> check_writable() const
        {
            return conditions.check_writable(unlocked_access());
        }

    private:
        // The node's own access is read only when the node is implemented and available.
        result<Access> unlocked_access() const
        {
            auto presence = conditions.presence();
            if (not presence or *presence != Access::RW)
            {
                return presence;
            }
            return own_access().transform([this](Access own) { return combine(own, conditions.imposed); });
        }

        std::string name_;
    };

    // Checks access, min and max (and inc for integers) around the read and write of Integer and Float nodes.
    template<typename Interface, typename T>
    class NumericBase : public NodeBase<Interface>
    {
    public:
        using NodeBase<Interface>::NodeBase;

        result<T> get() const final;
        result<void> set(T value) final;

        std::string const& unit() const final
        {
            return unit_text;
        }

        std::string unit_text;

    protected:
        virtual result<T> read() const = 0;
        virtual result<void> write(T value) = 0;
    };
}

#endif
