#ifndef KICKCAM_TESTS_UNIT_GENAPI_HELPERS_H
#define KICKCAM_TESTS_UNIT_GENAPI_HELPERS_H

#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "MemoryPort.h"

namespace kickcam::genapi
{
    // A register description with a port named Device, followed by the given nodes.
    std::string description(std::string_view nodes);

    class NodeMapTest : public testing::Test
    {
    protected:
        // Fails with the parse error, for ASSERT_TRUE in the test body.
        testing::AssertionResult parse(std::string_view nodes);

        MemoryPort port;
        std::optional<NodeMap> map;
    };

    // Empty when the result holds a value.
    template<typename T>
    std::error_code error_of(std::expected<T, std::error_code> const& result)
    {
        if (result)
        {
            return {};
        }
        return result.error();
    }
}

#endif
