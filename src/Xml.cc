#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/Xml.h"
#include "Zip.h"

namespace kickcam
{
    namespace
    {
        bool same_letters(std::string_view a, std::string_view b)
        {
            auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            return std::ranges::equal(a, b, {}, lower, lower);
        }

        std::string_view trim(std::string_view text)
        {
            auto const first = text.find_first_not_of(" \t");
            if (first == std::string_view::npos)
            {
                return {};
            }
            return text.substr(first, text.find_last_not_of(" \t") - first + 1);
        }

        // Some devices prefix the hexadecimal address and length with 0x, as aravis accepts.
        std::optional<uint64_t> hexadecimal(std::string_view text)
        {
            text = trim(text);
            if (text.size() > 2 and text[0] == '0' and (text[1] == 'x' or text[1] == 'X'))
            {
                text.remove_prefix(2);
            }
            uint64_t value = 0;
            auto const [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
            if (error != std::errc{} or end != text.data() + text.size() or text.empty())
            {
                return std::nullopt;
            }
            return value;
        }

        struct File
        {
            std::string_view name;
            std::vector<uint8_t> bytes;
        };

        std::expected<File, std::error_code> read_local(genapi::Port& port, std::string_view location)
        {
            // Local:///name;address;length is the URL form of Local:name;address;length.
            location.remove_prefix(std::min(location.find_first_not_of('/'), location.size()));
            auto const first = location.find(';');
            auto const second = location.find(';', first + 1);
            if (first == std::string_view::npos or second == std::string_view::npos)
            {
                return make_unexpected(Errc::invalid_url);
            }
            auto const name = trim(location.substr(0, first));
            auto const address = hexadecimal(location.substr(first + 1, second - first - 1));
            auto const length = hexadecimal(location.substr(second + 1));
            if (name.empty() or not address or not length or *length == 0 or *length > MAX_XML_SIZE)
            {
                return make_unexpected(Errc::invalid_url);
            }

            File file{name, std::vector<uint8_t>(*length)};
            auto done = port.read(*address, file.bytes);
            if (not done)
            {
                return std::unexpected(done.error());
            }
            return file;
        }

        std::expected<File, std::error_code> read_host_file(std::string_view location)
        {
            // File://authority/path: only this host, named by an empty authority or localhost.
            if (location.starts_with("//"))
            {
                location.remove_prefix(2);
                auto const slash = location.find('/');
                auto const authority = location.substr(0, slash);
                if (slash == std::string_view::npos or (not authority.empty() and not same_letters(authority, "localhost")))
                {
                    return make_unexpected(Errc::invalid_url);
                }
                location.remove_prefix(slash);
            }
            std::filesystem::path const path{location};
            std::error_code error;
            if (not std::filesystem::is_regular_file(path, error))
            {
                if (not error)
                {
                    error = std::make_error_code(std::errc::no_such_file_or_directory);
                }
                return std::unexpected(error);
            }
            std::ifstream stream{path, std::ios::binary};
            if (not stream)
            {
                return std::unexpected(std::make_error_code(std::errc::io_error));
            }
            return File{location, {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}}};
        }
    }

    std::expected<std::string, std::error_code> read_xml(genapi::Port& port, std::string_view url)
    {
        url = trim(url.substr(0, url.find('?')));
        auto const colon = url.find(':');
        if (colon == std::string_view::npos)
        {
            return make_unexpected(Errc::invalid_url);
        }
        auto const scheme = url.substr(0, colon);
        auto const location = url.substr(colon + 1);

        std::expected<File, std::error_code> file;
        if (same_letters(scheme, "local"))
        {
            file = read_local(port, location);
        }
        else if (same_letters(scheme, "file"))
        {
            file = read_host_file(location);
        }
        else if (same_letters(scheme, "http"))
        {
            return make_unexpected(Errc::not_implemented);
        }
        else
        {
            return make_unexpected(Errc::invalid_url);
        }
        if (not file)
        {
            return std::unexpected(file.error());
        }

        if (file->name.size() >= 4 and same_letters(file->name.substr(file->name.size() - 4), ".zip"))
        {
            return unzip(file->bytes);
        }
        return std::string{file->bytes.begin(), file->bytes.end()};
    }
}
