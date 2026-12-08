#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <limits>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "genapi/RegisterNodes.h"

namespace kickcam::genapi
{
    namespace
    {
        // pLength can come from the device and exceed any valid register size.
        constexpr int64_t MAX_SIZE = int64_t{1} << 20;

        uint64_t mask(uint32_t bits)
        {
            if (bits >= 64)
            {
                return ~uint64_t{0};
            }
            return (uint64_t{1} << bits) - 1;
        }

        int64_t sign_extend(uint64_t value, uint32_t bits)
        {
            if (bits >= 64)
            {
                return static_cast<int64_t>(value);
            }
            uint32_t const shift = 64 - bits;
            return static_cast<int64_t>(value << shift) >> shift;
        }

        int64_t lowest(uint32_t bits, bool is_signed)
        {
            if (not is_signed)
            {
                return 0;
            }
            return sign_extend(uint64_t{1} << (bits - 1), bits);
        }

        // An unsigned 64-bit register reports INT64_MAX as its limit. Higher values read as negative with the same
        // bits.
        int64_t highest(uint32_t bits, bool is_signed)
        {
            if (is_signed)
            {
                return static_cast<int64_t>(mask(bits - 1));
            }
            if (bits >= 64)
            {
                return std::numeric_limits<int64_t>::max();
            }
            return static_cast<int64_t>(mask(bits));
        }

        result<uint64_t> read_at(RegisterAccess const& reg, uint64_t address)
        {
            std::array<uint8_t, 8> bytes{};
            // The parser limits registers to 8 bytes. GCC needs the bound here.
            std::span<uint8_t> const data{bytes.data(), std::min<std::size_t>(reg.bits() / 8, bytes.size())};
            auto done = reg.port->read(address, data);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            if (reg.big_endian)
            {
                return load<std::endian::big>(data);
            }
            return load<std::endian::little>(data);
        }

        result<void> write_at(RegisterAccess const& reg, uint64_t address, uint64_t value)
        {
            std::array<uint8_t, 8> bytes{};
            // The parser limits registers to 8 bytes. GCC needs the bound here.
            std::span<uint8_t> const data{bytes.data(), std::min<std::size_t>(reg.bits() / 8, bytes.size())};
            if (reg.big_endian)
            {
                store<std::endian::big>(data, value);
            }
            else
            {
                store<std::endian::little>(data, value);
            }
            return reg.port->write(address, data);
        }
    }

    result<uint64_t> RegisterAccess::address() const
    {
        uint64_t sum = 0;
        for (IntValue const& offset : offsets)
        {
            auto value = offset.get();
            if (not value)
            {
                return std::unexpected(value.error());
            }
            sum += static_cast<uint64_t>(*value);
        }
        for (Index const& term : indexes)
        {
            auto index = term.index.get();
            if (not index)
            {
                return std::unexpected(index.error());
            }
            auto step = length.get();
            if (term.offset)
            {
                step = term.offset->get();
            }
            if (not step)
            {
                return std::unexpected(step.error());
            }
            sum += static_cast<uint64_t>(*index) * static_cast<uint64_t>(*step);
        }
        return sum;
    }

    result<std::size_t> RegisterAccess::size() const
    {
        auto value = length.get();
        if (not value)
        {
            return std::unexpected(value.error());
        }
        if (*value < 0 or *value > MAX_SIZE)
        {
            return make_unexpected(Errc::out_of_range);
        }
        return static_cast<std::size_t>(*value);
    }

    result<std::vector<uint8_t>> RegisterAccess::read_bytes() const
    {
        auto count = size();
        if (not count)
        {
            return std::unexpected(count.error());
        }
        auto where = address();
        if (not where)
        {
            return std::unexpected(where.error());
        }
        std::vector<uint8_t> data(*count);
        auto done = port->read(*where, data);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return data;
    }

    result<void> RegisterAccess::write_bytes(std::span<uint8_t const> data) const
    {
        auto where = address();
        if (not where)
        {
            return std::unexpected(where.error());
        }
        return port->write(*where, data);
    }

    result<Access> RegisterAccess::access() const
    {
        return port->access().transform([this](Access port_mode) { return combine(mode, port_mode); });
    }

    uint32_t RegisterAccess::bits() const
    {
        return static_cast<uint32_t>(std::get<int64_t>(length.source) * 8);
    }

    result<uint64_t> RegisterAccess::read_uint() const
    {
        auto where = address();
        if (not where)
        {
            return std::unexpected(where.error());
        }
        return read_at(*this, *where);
    }

    result<void> RegisterAccess::write_uint(uint64_t value) const
    {
        auto where = address();
        if (not where)
        {
            return std::unexpected(where.error());
        }
        return write_at(*this, *where, value);
    }

    result<void> RegisterAccess::update_uint(uint64_t mask, uint64_t value) const
    {
        auto where = address();
        if (not where)
        {
            return std::unexpected(where.error());
        }
        auto raw = read_at(*this, *where);
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        return write_at(*this, *where, (*raw & ~mask) | (value & mask));
    }

    result<int64_t> IntRegNode::min() const
    {
        return lowest(reg.bits(), is_signed);
    }

    result<int64_t> IntRegNode::max() const
    {
        return highest(reg.bits(), is_signed);
    }

    result<int64_t> IntRegNode::inc() const
    {
        return 1;
    }

    result<Access> IntRegNode::own_access() const
    {
        return reg.access();
    }

    result<int64_t> IntRegNode::read() const
    {
        auto raw = reg.read_uint();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        if (not is_signed)
        {
            return static_cast<int64_t>(*raw);
        }
        return sign_extend(*raw, reg.bits());
    }

    result<void> IntRegNode::write(int64_t value)
    {
        return reg.write_uint(static_cast<uint64_t>(value));
    }

    result<int64_t> MaskedIntRegNode::min() const
    {
        return lowest(msb - lsb + 1, is_signed);
    }

    result<int64_t> MaskedIntRegNode::max() const
    {
        return highest(msb - lsb + 1, is_signed);
    }

    result<int64_t> MaskedIntRegNode::inc() const
    {
        return 1;
    }

    result<Access> MaskedIntRegNode::own_access() const
    {
        return reg.access();
    }

    result<int64_t> MaskedIntRegNode::read() const
    {
        auto raw = reg.read_uint();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        uint32_t const width = msb - lsb + 1;
        uint64_t const field = (*raw >> lsb) & mask(width);
        if (is_signed)
        {
            return sign_extend(field, width);
        }
        return static_cast<int64_t>(field);
    }

    result<void> MaskedIntRegNode::write(int64_t value)
    {
        return reg.update_uint(mask(msb - lsb + 1) << lsb, static_cast<uint64_t>(value) << lsb);
    }

    result<double> FloatRegNode::min() const
    {
        if (reg.bits() == 32)
        {
            return std::numeric_limits<float>::lowest();
        }
        return std::numeric_limits<double>::lowest();
    }

    result<double> FloatRegNode::max() const
    {
        if (reg.bits() == 32)
        {
            return std::numeric_limits<float>::max();
        }
        return std::numeric_limits<double>::max();
    }

    result<std::optional<double>> FloatRegNode::inc() const
    {
        return std::nullopt;
    }

    result<Access> FloatRegNode::own_access() const
    {
        return reg.access();
    }

    result<double> FloatRegNode::read() const
    {
        auto raw = reg.read_uint();
        if (not raw)
        {
            return std::unexpected(raw.error());
        }
        if (reg.bits() == 32)
        {
            return static_cast<double>(std::bit_cast<float>(static_cast<uint32_t>(*raw)));
        }
        return std::bit_cast<double>(*raw);
    }

    result<void> FloatRegNode::write(double value)
    {
        if (reg.bits() == 32)
        {
            return reg.write_uint(std::bit_cast<uint32_t>(static_cast<float>(value)));
        }
        return reg.write_uint(std::bit_cast<uint64_t>(value));
    }

    result<std::string> StringRegNode::get() const
    {
        auto readable = check_readable();
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        return reg.read_bytes().transform([](std::vector<uint8_t> const& bytes)
        {
            return std::string(bytes.begin(), std::ranges::find(bytes, 0));
        });
    }

    result<void> StringRegNode::set(std::string_view value)
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        auto size = reg.size();
        if (not size)
        {
            return std::unexpected(size.error());
        }
        if (value.size() > *size)
        {
            return make_unexpected(Errc::out_of_range, std::format("{} holds at most {} bytes, not {}", name(), *size, value.size()));
        }
        std::vector<uint8_t> bytes(*size, 0);
        std::ranges::copy(value, bytes.begin());
        return reg.write_bytes(bytes);
    }

    result<Access> StringRegNode::own_access() const
    {
        return reg.access();
    }

    result<std::vector<uint8_t>> RegisterNode::get() const
    {
        auto readable = check_readable();
        if (not readable)
        {
            return std::unexpected(readable.error());
        }
        return reg.read_bytes();
    }

    result<void> RegisterNode::set(std::span<uint8_t const> data)
    {
        auto writable = check_writable();
        if (not writable)
        {
            return writable;
        }
        auto size = reg.size();
        if (not size)
        {
            return std::unexpected(size.error());
        }
        if (data.size() != *size)
        {
            return make_unexpected(Errc::out_of_range, std::format("{} holds {} bytes, not {}", name(), *size, data.size()));
        }
        return reg.write_bytes(data);
    }

    result<Access> RegisterNode::own_access() const
    {
        return reg.access();
    }
}
