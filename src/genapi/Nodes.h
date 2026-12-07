#ifndef KICKCAM_GENAPI_NODES_H
#define KICKCAM_GENAPI_NODES_H

#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/genapi/Port.h"
#include "genapi/NodeBase.h"
#include "genapi/Value.h"

namespace kickcam::genapi
{
    class IntegerNode final : public NumericBase<Integer, int64_t>
    {
    public:
        using NumericBase::NumericBase;

        result<int64_t> min() const override;
        result<int64_t> max() const override;
        result<int64_t> inc() const override;

        IntValue value; // the default too, when pIndex selects no ValueIndexed
        std::optional<IntValue> index;
        std::vector<std::pair<int64_t, IntValue>> indexed;
        std::vector<IntValue> copies;
        std::optional<IntValue> minimum;
        std::optional<IntValue> maximum;
        std::optional<IntValue> increment;

    private:
        result<Access> own_access() const override;
        result<int64_t> read() const override;
        result<void> write(int64_t value) override;
    };

    class FloatNode final : public NumericBase<Float, double>
    {
    public:
        using NumericBase::NumericBase;

        result<double> min() const override;
        result<double> max() const override;
        result<std::optional<double>> inc() const override;

        FloatValue value; // the default too, when pIndex selects no ValueIndexed
        std::optional<IntValue> index;
        std::vector<std::pair<int64_t, FloatValue>> indexed;
        std::optional<FloatValue> minimum;
        std::optional<FloatValue> maximum;
        std::optional<FloatValue> increment;

    private:
        result<Access> own_access() const override;
        result<double> read() const override;
        result<void> write(double value) override;
    };

    class BooleanNode final : public NodeBase<Boolean>
    {
    public:
        using NodeBase::NodeBase;

        result<bool> get() const override;
        result<void> set(bool value) override;

        IntValue value;
        int64_t on{1};
        int64_t off{0};

    private:
        result<Access> own_access() const override;
    };

    class CommandNode final : public NodeBase<Command>
    {
    public:
        using NodeBase::NodeBase;

        result<void> execute() override;
        result<bool> is_done() const override;

        IntValue value;
        IntValue command_value;

    private:
        result<Access> own_access() const override;
    };

    class EnumEntryNode final : public NodeBase<EnumEntry>
    {
    public:
        using NodeBase::NodeBase;

        int64_t value() const override;

        int64_t entry_value{0};
    };

    class EnumerationNode final : public NodeBase<Enumeration>
    {
    public:
        using NodeBase::NodeBase;

        result<std::string_view> get() const override;
        result<void> set(std::string_view entry) override;
        result<int64_t> get_int() const override;
        result<void> set_int(int64_t value) override;
        std::vector<EnumEntry const*> entries() const override;

        IntValue value;
        std::vector<std::unique_ptr<EnumEntryNode>> entry_nodes;

    private:
        result<Access> own_access() const override;
    };

    class StringNode final : public NodeBase<String>
    {
    public:
        using NodeBase::NodeBase;

        result<std::string> get() const override;
        result<void> set(std::string_view value) override;

        std::string constant;
        String* node{nullptr};

    private:
        result<Access> own_access() const override;
    };

    class CategoryNode final : public NodeBase<Category>
    {
    public:
        using NodeBase::NodeBase;

        std::span<Node* const> features() const override;

        std::vector<Node*> feature_list;

    private:
        result<Access> own_access() const override;
    };

    class PortNode final : public NodeBase<Node>
    {
    public:
        using NodeBase::NodeBase;

        // Every access to a chunk or event port fails with Errc::not_available.
        result<void> read(uint64_t address, std::span<uint8_t> data) const;
        result<void> write(uint64_t address, std::span<uint8_t const> data) const;

        Port* port{nullptr};
        bool chunk{false};
        std::optional<uint64_t> event_id;

    private:
        result<Access> own_access() const override;
    };
}

#endif
