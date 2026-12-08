#ifndef KICKCAM_GENAPI_NODE_BASE_H
#define KICKCAM_GENAPI_NODE_BASE_H

#include "kickcam/Error.h"
#include "kickcam/genapi/Node.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    // The most restrictive of two accesses: RO and WO together give NA.
    Access combine(Access a, Access b);

    // Fails on an error, and on NI or NA.
    result<void> check_usable(result<Access> mode);

    // Fails on an error, NI, NA and WO.
    result<void> check_readable(result<Access> mode);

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

    // Getters share a cached value within one top-level read. They never write, so cached values cannot outlive a
    // write.
    template<typename T>
    class Memo
    {
    public:
        template<typename Compute>
        T get(Evaluation& evaluation, Compute compute)
        {
            if (evaluation.depth == 0)
            {
                ++evaluation.epoch;
            }
            uint64_t const epoch = evaluation.epoch;
            if (epoch_ != epoch)
            {
                ++evaluation.depth;
                value_ = compute();
                --evaluation.depth;
                epoch_ = epoch;
            }
            return value_;
        }

    private:
        uint64_t epoch_{0};
        T value_{};
    };

    template<typename Interface>
    class NodeBase : public Interface
    {
    public:
        NodeBase(std::string name, Evaluation& evaluation)
            : evaluation_{evaluation}
            , name_{std::move(name)}
        {
        }

        std::string const& name() const override
        {
            return name_;
        }

        result<Access> access() const override
        {
            return access_.get(evaluation_, [this] { return conditions.lock(unlocked_access()); });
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
            auto writable = conditions.check_writable(unlocked_access());
            if (not writable and (writable.error() == Errc::not_implemented or writable.error() == Errc::not_available
                                  or writable.error() == Errc::not_writable or writable.error() == Errc::locked))
            {
                writable.error().detail = name_;
            }
            return writable;
        }

        Evaluation& evaluation_;

    private:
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
        mutable Memo<result<Access>> access_;
    };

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

    private:
        mutable Memo<result<T>> value_;
    };
}

#endif
