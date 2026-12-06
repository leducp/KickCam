#ifndef KICKCAM_XML_WRITER_H
#define KICKCAM_XML_WRITER_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Nodes of a generated GenICam XML, appended to xml. Registers are little-endian and uncached, on the port Device.
namespace kickcam
{
    std::string escape(std::string_view text);

    // The opening RegisterDescription element, schema 1.1.
    std::string register_description(std::string_view model, std::string_view vendor);

    void int_reg(std::string& xml, std::string_view name, uint64_t address, int length, std::string_view access, bool is_signed);
    void float_reg(std::string& xml, std::string_view name, uint64_t address, std::string_view access);

    // A read-only String holding value.
    void string_node(std::string& xml, std::string_view name, std::string_view value);

    void category(std::string& xml, std::string_view name, std::vector<std::string> const& features);

    struct XmlEntry
    {
        std::string name;
        std::string display_name; // none when empty
        int64_t value;
    };

    // head: the elements written before the entries, as a pIsLocked.
    void enumeration(std::string& xml, std::string_view name, std::string_view head, std::vector<XmlEntry> const& entries,
                     std::string_view value);
}

#endif
