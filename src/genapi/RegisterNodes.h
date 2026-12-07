#ifndef KICKCAM_GENAPI_REGISTER_NODES_H
#define KICKCAM_GENAPI_REGISTER_NODES_H

#include "kickcam/Error.h"
#include "genapi/Nodes.h"

namespace kickcam::genapi
{
    struct RegisterAccess
    {
        // Sum of the Address, pAddress, IntSwissKnife and pIndex elements.
        result<uint64_t> address() const;

        // NA on a chunk or event port.
        result<Access> access() const;

        // String and raw registers, whose pLength may change. A length below 0 or above 1 MiB fails with
        // Errc::out_of_range.
        result<std::size_t> size() const;
        result<std::vector<uint8_t>> read_bytes() const;
        result<void> write_bytes(std::span<uint8_t const> data) const;

        // Integer and float registers: a constant length of 1 to 8 bytes, checked by the parser.
        uint32_t bits() const;
        result<uint64_t> read_uint() const;
        result<void> write_uint(uint64_t value) const;

        // Replaces the bits under mask and keeps the others, reading and writing the same address.
        result<void> update_uint(uint64_t mask, uint64_t value) const;

        // pIndex: the index times the offset, or times the register length without an offset.
        struct Index
        {
            IntValue index;
            std::optional<IntValue> offset;
        };

        std::vector<IntValue> offsets;
        std::vector<Index> indexes;
        IntValue length;
        Access mode{Access::RO};
        PortNode* port{nullptr};
        bool big_endian{false};
    };

    class IntRegNode final : public NumericBase<Integer, int64_t>
    {
    public:
        using NumericBase::NumericBase;

        result<int64_t> min() const override;
        result<int64_t> max() const override;
        result<int64_t> inc() const override;

        RegisterAccess reg;
        bool is_signed{false};

    private:
        result<Access> own_access() const override;
        result<int64_t> read() const override;
        result<void> write(int64_t value) override;
    };

    class MaskedIntRegNode final : public NumericBase<Integer, int64_t>
    {
    public:
        using NumericBase::NumericBase;

        result<int64_t> min() const override;
        result<int64_t> max() const override;
        result<int64_t> inc() const override;

        RegisterAccess reg;
        bool is_signed{false};
        uint32_t lsb{0}; // bit 0 is the least significant bit of the register, whatever its byte order
        uint32_t msb{0};

    private:
        result<Access> own_access() const override;
        result<int64_t> read() const override;
        result<void> write(int64_t value) override;
    };

    class FloatRegNode final : public NumericBase<Float, double>
    {
    public:
        using NumericBase::NumericBase;

        result<double> min() const override;
        result<double> max() const override;
        result<std::optional<double>> inc() const override;

        RegisterAccess reg;

    private:
        result<Access> own_access() const override;
        result<double> read() const override;
        result<void> write(double value) override;
    };

    class StringRegNode final : public NodeBase<String>
    {
    public:
        using NodeBase::NodeBase;

        result<std::string> get() const override;
        result<void> set(std::string_view value) override;

        RegisterAccess reg;

    private:
        result<Access> own_access() const override;
    };

    class RegisterNode final : public NodeBase<Register>
    {
    public:
        using NodeBase::NodeBase;

        result<std::vector<uint8_t>> get() const override;
        result<void> set(std::span<uint8_t const> data) override;

        RegisterAccess reg;

    private:
        result<Access> own_access() const override;
    };
}

#endif
