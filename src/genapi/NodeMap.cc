#include "kickcam/Error.h"
#include "kickcam/genapi/NodeMap.h"
#include "genapi/Parser.h"

namespace kickcam::genapi
{
    result<NodeMap, std::string> NodeMap::parse(std::string_view xml, Port& port)
    {
        return Parser{port}.parse(xml);
    }

    SchemaVersion NodeMap::schema_version() const
    {
        return schema_version_;
    }

    void NodeMap::set_schema_version(SchemaVersion version)
    {
        schema_version_ = version;
    }

    Evaluation& NodeMap::evaluation()
    {
        return *evaluation_;
    }
}
