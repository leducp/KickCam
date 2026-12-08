#ifndef KICKCAM_TESTS_UNIT_GENAPI_HELPERS_H
#define KICKCAM_TESTS_UNIT_GENAPI_HELPERS_H

#include <gtest/gtest.h>

#include <optional>
#include <string>

#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "MemoryPort.h"
#include "common/helpers.h"

namespace kickcam::genapi
{
    std::string description(std::string_view nodes);

    class NodeMapTest : public testing::Test
    {
    protected:
        testing::AssertionResult parse(std::string_view nodes);

        MemoryPort port;
        std::optional<NodeMap> map;
    };
}

#endif
