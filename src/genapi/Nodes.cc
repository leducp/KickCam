#include <format>

#include "kickcam/Error.h"
#include "genapi/Nodes.h"

namespace kickcam::genapi
{
    result<int64_t> IntegerNode::min() const
    {
        if (minimum)
        {
            return minimum->get();
        }
        return select(index, indexed, value).and_then([](IntValue const* current) { return current->min(); });
    }

    result<int64_t> IntegerNode::max() const
    {
        if (maximum)
        {
            return maximum->get();
        }
        return select(index, indexed, value).and_then([](IntValue const* current) { return current->max(); });
    }

    result<int64_t> IntegerNode::inc() const
    {
        if (increment)
        {
            return increment->get();
        }
        return select(index, indexed, value).and_then([](IntValue const* current) { return current->inc(); });
    }

    result<Access> IntegerNode::own_access() const
    {
        return select(index, indexed, value).and_then([](IntValue const* current) { return current->access(); });
    }

    result<int64_t> IntegerNode::read() const
    {
        return select(index, indexed, value).and_then([](IntValue const* current) { return current->get(); });
    }

    result<void> IntegerNode::write(int64_t new_value)
    {
        auto current = select(index, indexed, value);
        if (not current)
        {
            return std::unexpected(current.error());
        }
        auto written = (*current)->set(new_value);
        if (not written)
        {
            return written;
        }
        for (IntValue& copy : copies)
        {
            auto copied = copy.set(new_value);
            if (not copied)
            {
                return copied;
            }
        }
        return {};
    }

    result<double> FloatNode::min() const
    {
        if (minimum)
        {
            return minimum->get();
        }
        return select(index, indexed, value).and_then([](FloatValue const* current) { return current->min(); });
    }

    result<double> FloatNode::max() const
    {
        if (maximum)
        {
            return maximum->get();
        }
        return select(index, indexed, value).and_then([](FloatValue const* current) { return current->max(); });
    }

    result<std::optional<double>> FloatNode::inc() const
    {
        if (increment)
        {
            return increment->get();
        }
        return select(index, indexed, value).and_then([](FloatValue const* current) { return current->inc(); });
    }

    result<Access> FloatNode::own_access() const
    {
        return select(index, indexed, value).and_then([](FloatValue const* current) { return current->access(); });
    }

    result<double> FloatNode::read() const
    {
        return select(index, indexed, value).and_then([](FloatValue const* current) { return current->get(); });
    }

    result<void> FloatNode::write(double new_value)
    {
        return select(index, indexed, value).and_then([new_value](FloatValue* current) { return current->set(new_value); });
    }

    result<bool> BooleanNode::get() const
    {
        auto readable = check_readable();
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        auto raw = value.get();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        if (*raw == on)
        {
            return true;
        }
        if (*raw == off)
        {
            return false;
        }
        return make_unexpected(Errc::invalid_value);
    }

    result<void> BooleanNode::set(bool new_value)
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        if (new_value)
        {
            return value.set(on);
        }
        return value.set(off);
    }

    result<Access> BooleanNode::own_access() const
    {
        return value.access();
    }

    result<void> CommandNode::execute()
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        auto command = command_value.get();
        if (not command)
        {
            return std::unexpected(command.error());
        }
        return value.set(*command);
    }

    result<bool> CommandNode::is_done() const
    {
        auto mode = access();
        if (not mode)
        {
            return std::unexpected(mode.error());
        }
        if (*mode == Access::WO)
        {
            return true;
        }
        auto readable = genapi::check_readable(mode);
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        auto current = value.get();
        if (not current)
        {
            return std::unexpected(current.error());
        }
        auto command = command_value.get();
        if (not command)
        {
            return std::unexpected(command.error());
        }
        return *current != *command;
    }

    result<Access> CommandNode::own_access() const
    {
        return value.access();
    }

    int64_t EnumEntryNode::value() const
    {
        return entry_value;
    }

    result<std::string_view> EnumerationNode::get() const
    {
        auto raw = get_int();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        for (auto const& entry : entry_nodes)
        {
            if (entry->value() == *raw)
            {
                return entry->name();
            }
        }
        return make_unexpected(Errc::invalid_value);
    }

    result<void> EnumerationNode::set(std::string_view entry_name)
    {
        for (auto const& entry : entry_nodes)
        {
            if (entry->name() == entry_name)
            {
                return set_int(entry->value());
            }
        }
        return make_unexpected(Errc::invalid_value, std::format("{} has no entry {}", name(), entry_name));
    }

    result<int64_t> EnumerationNode::get_int() const
    {
        auto readable = check_readable();
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        return value.get();
    }

    result<void> EnumerationNode::set_int(int64_t new_value)
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        for (auto const& entry : entry_nodes)
        {
            if (entry->value() == new_value)
            {
                auto usable = check_usable(entry->access());
                if (not usable)
                {
                    return usable;
                }
                return value.set(new_value);
            }
        }
        return make_unexpected(Errc::invalid_value, std::format("{} has no entry of value {}", name(), new_value));
    }

    std::vector<EnumEntry const*> EnumerationNode::entries() const
    {
        std::vector<EnumEntry const*> list;
        for (auto const& entry : entry_nodes)
        {
            list.push_back(entry.get());
        }
        return list;
    }

    result<Access> EnumerationNode::own_access() const
    {
        return value.access();
    }

    result<std::string> StringNode::get() const
    {
        auto readable = check_readable();
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        if (node == nullptr)
        {
            return constant;
        }
        return node->get();
    }

    result<void> StringNode::set(std::string_view new_value)
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        if (node == nullptr)
        {
            constant = new_value;
            return {};
        }
        return node->set(new_value);
    }

    result<Access> StringNode::own_access() const
    {
        if (node == nullptr)
        {
            return Access::RW;
        }
        return node->access();
    }

    std::span<Node* const> CategoryNode::features() const
    {
        return feature_list;
    }

    result<Access> CategoryNode::own_access() const
    {
        return Access::RO;
    }

    result<void> PortNode::read(uint64_t address, std::span<uint8_t> data) const
    {
        auto usable = check_usable(access());
        if (not usable)
        {
            return usable;
        }
        return port->read(address, data);
    }

    result<void> PortNode::write(uint64_t address, std::span<uint8_t const> data) const
    {
        auto usable = check_usable(access());
        if (not usable)
        {
            return usable;
        }
        return port->write(address, data);
    }

    result<Access> PortNode::own_access() const
    {
        if (chunk or event_id)
        {
            return Access::NA;
        }
        return Access::RW;
    }
}
