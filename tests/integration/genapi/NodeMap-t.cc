#include <gtest/gtest.h>

#include <pthread.h>

#include <format>
#include <string>

#include "kickcam/genapi/NodeMap.h"
#include "unit/genapi/helpers.h"

using namespace kickcam;
using namespace kickcam::genapi;

namespace
{
    // At the depth limit, optimized builds take under 190 KB of stack and unoptimized ASan builds over 1 MB.
    constexpr std::size_t SMALL_STACK = 2 * 1024 * 1024;

    struct Read
    {
        Integer* node;
        result<int64_t> value;
    };

    void* read(void* argument)
    {
        auto* job = static_cast<Read*>(argument);
        job->value = job->node->get();
        return nullptr;
    }

    result<int64_t> read_on_a_small_stack(Integer& node)
    {
        Read job{&node, {}};
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, SMALL_STACK);
        pthread_t thread;
        EXPECT_EQ(pthread_create(&thread, &attributes, read, &job), 0);
        pthread_join(thread, nullptr);
        pthread_attr_destroy(&attributes);
        return job.value;
    }

    std::string chain(std::size_t length)
    {
        std::string nodes;
        for (std::size_t i = 0; i + 1 < length; ++i)
        {
            nodes += std::format(R"(<Integer Name="N{}"><pValue>N{}</pValue></Integer>)", i, i + 1);
        }
        nodes += std::format(R"(<Integer Name="N{}"><Value>1</Value></Integer>)", length - 1);
        return nodes;
    }

    std::string knives(std::size_t count)
    {
        std::string nodes;
        for (std::size_t i = 0; i < count; ++i)
        {
            nodes += std::format(R"(<IntSwissKnife Name="N{}"><pVariable Name="X">N{}</pVariable><Formula>X</Formula></IntSwissKnife>)",
                                 i, i + 1);
        }
        nodes += std::format(R"(<Integer Name="N{}"><Value>1</Value></Integer>)", count);
        return nodes;
    }

    std::string expressions(std::size_t count)
    {
        std::string nodes = R"(<IntSwissKnife Name="N0"><pVariable Name="X">N1</pVariable><Expression Name="E0">X</Expression>)";
        for (std::size_t i = 1; i < count; ++i)
        {
            nodes += std::format(R"(<Expression Name="E{}">E{}</Expression>)", i, i - 1);
        }
        nodes += std::format(R"(<Formula>E{}</Formula></IntSwissKnife><Integer Name="N1"><Value>1</Value></Integer>)", count - 1);
        return nodes;
    }
}

TEST(NodeMap, ReadsAtTheDepthLimitOnASmallStack)
{
    std::size_t const depth = NodeMap::MAX_DEPTH;
    for (std::string const& nodes : {chain(depth), knives((depth - 1) / 2), expressions(depth - 3)})
    {
        MemoryPort port;
        auto map = NodeMap::parse(description(nodes), port);
        ASSERT_TRUE(map) << map.error().message();
        EXPECT_EQ(read_on_a_small_stack(*map->get<Integer>("N0")), 1);
    }
}
