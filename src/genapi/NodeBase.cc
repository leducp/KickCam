#include <format>
#include <type_traits>

#include "kickcam/Error.h"
#include "genapi/NodeBase.h"

namespace kickcam::genapi
{
    bool readable(Access access)
    {
        return access == Access::RO or access == Access::RW;
    }

    bool writable(Access access)
    {
        return access == Access::WO or access == Access::RW;
    }

    Access combine(Access a, Access b)
    {
        if (a == b or b == Access::RW)
        {
            return a;
        }
        if (a == Access::RW)
        {
            return b;
        }
        if (a == Access::NI or b == Access::NI)
        {
            return Access::NI;
        }
        return Access::NA;
    }

    result<Access> Conditions::presence() const
    {
        auto implemented = is_implemented.get();
        if (not implemented)
        {
            return std::unexpected(implemented.error());
        }
        if (*implemented == 0)
        {
            return Access::NI;
        }
        auto available = is_available.get();
        if (not available)
        {
            return std::unexpected(available.error());
        }
        if (*available == 0)
        {
            return Access::NA;
        }
        return Access::RW;
    }

    result<Access> Conditions::lock(result<Access> unlocked) const
    {
        if (not unlocked or *unlocked == Access::NI or *unlocked == Access::NA)
        {
            return unlocked;
        }
        auto locked = is_locked.get();
        if (not locked)
        {
            return std::unexpected(locked.error());
        }
        if (*locked != 0)
        {
            return combine(*unlocked, Access::RO);
        }
        return unlocked;
    }

    result<void> check_usable(result<Access> mode)
    {
        if (not mode)
        {
            return std::unexpected(mode.error());
        }
        if (*mode == Access::NI)
        {
            return make_unexpected(Errc::not_implemented);
        }
        if (*mode == Access::NA)
        {
            return make_unexpected(Errc::not_available);
        }
        return {};
    }

    result<void> check_readable(result<Access> mode)
    {
        auto usable = check_usable(mode);
        if (not usable)
        {
            return usable;
        }
        if (not readable(*mode))
        {
            return make_unexpected(Errc::not_readable);
        }
        return {};
    }

    result<void> Conditions::check_writable(result<Access> unlocked) const
    {
        auto usable = check_usable(unlocked);
        if (not usable)
        {
            return usable;
        }
        if (not writable(*unlocked))
        {
            return make_unexpected(Errc::not_writable);
        }
        auto locked = is_locked.get();
        if (not locked)
        {
            return std::unexpected(locked.error());
        }
        if (*locked != 0)
        {
            return make_unexpected(Errc::locked);
        }
        return {};
    }

    template<typename Interface, typename T>
    result<T> NumericBase<Interface, T>::get() const
    {
        return value_.get(this->evaluation_, [this]() -> result<T>
        {
            auto readable = this->check_readable();
            if (not readable)
            {
                return std::unexpected(readable.error());
            }
            return read();
        });
    }

    template<typename Interface, typename T>
    result<void> NumericBase<Interface, T>::set(T value)
    {
        auto writable = this->check_writable();
        if (not writable)
        {
            return writable;
        }
        auto lowest = this->min();
        if (not lowest)
        {
            return std::unexpected(lowest.error());
        }
        auto highest = this->max();
        if (not highest)
        {
            return std::unexpected(highest.error());
        }
        if (value < *lowest)
        {
            return make_unexpected(Errc::out_of_range, std::format("{} {} below minimum {}", this->name(), value, *lowest));
        }
        if (not (value <= *highest))
        {
            return make_unexpected(Errc::out_of_range, std::format("{} {} above maximum {}", this->name(), value, *highest));
        }
        if constexpr (std::is_integral_v<T>)
        {
            auto step = this->inc();
            if (not step)
            {
                return std::unexpected(step.error());
            }
            // The signed difference can overflow when min is INT64_MIN.
            uint64_t const offset = static_cast<uint64_t>(value) - static_cast<uint64_t>(*lowest);
            if (*step > 1 and offset % static_cast<uint64_t>(*step) != 0)
            {
                return make_unexpected(Errc::out_of_range,
                                       std::format("{} {} off the increment {} from minimum {}", this->name(), value, *step, *lowest));
            }
        }
        return write(value);
    }

    template class NumericBase<Integer, int64_t>;
    template class NumericBase<Float, double>;
}
