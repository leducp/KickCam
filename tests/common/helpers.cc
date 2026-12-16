#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <print>
#include <tuple>
#include <utility>

#include "common/helpers.h"

namespace kickcam
{
    namespace
    {
        void exercise_node(genapi::NodeMap const& map, std::string_view name)
        {
            using namespace genapi;
            if (auto* node = map.get(name); node != nullptr)
            {
                std::ignore = node->access();
            }
            if (auto* integer = map.get<Integer>(name); integer != nullptr)
            {
                std::ignore = integer->min();
                std::ignore = integer->max();
                std::ignore = integer->inc();
                std::ignore = integer->get().and_then([integer](int64_t value) { return integer->set(value); });
            }
            if (auto* real = map.get<Float>(name); real != nullptr)
            {
                std::ignore = real->min();
                std::ignore = real->max();
                std::ignore = real->inc();
                std::ignore = real->get().and_then([real](double value) { return real->set(value); });
            }
            if (auto* boolean = map.get<Boolean>(name); boolean != nullptr)
            {
                std::ignore = boolean->get().and_then([boolean](bool value) { return boolean->set(value); });
            }
            if (auto* enumeration = map.get<Enumeration>(name); enumeration != nullptr)
            {
                for (EnumEntry const* entry : enumeration->entries())
                {
                    std::ignore = entry->access();
                }
                std::ignore = enumeration->get();
                std::ignore = enumeration->get_int().and_then([enumeration](int64_t value) { return enumeration->set_int(value); });
            }
            if (auto* text = map.get<String>(name); text != nullptr)
            {
                std::ignore = text->get().and_then([text](std::string const& value) { return text->set(value); });
            }
            if (auto* reg = map.get<Register>(name); reg != nullptr)
            {
                std::ignore = reg->get().and_then([reg](std::vector<uint8_t> const& value) { return reg->set(value); });
            }
            if (auto* command = map.get<Command>(name); command != nullptr)
            {
                std::ignore = command->execute();
                std::ignore = command->is_done();
            }
        }

        void read_under(genapi::NodeMap const& map, genapi::Category const& category, Reads& reads)
        {
            for (genapi::Node* feature : category.features())
            {
                auto const* sub = map.get<genapi::Category>(feature->name());
                if (sub != nullptr)
                {
                    read_under(map, *sub, reads);
                    continue;
                }
                auto access = feature->access();
                if (not access)
                {
                    reads.failed.push_back(std::format("{}: {}", feature->name(), access.error().message()));
                    continue;
                }
                if (not genapi::readable(*access))
                {
                    continue;
                }
                Error error;
                if (auto const* integer = map.get<genapi::Integer>(feature->name()); integer != nullptr)
                {
                    error = integer->get().error_or({});
                }
                else if (auto const* real = map.get<genapi::Float>(feature->name()); real != nullptr)
                {
                    error = real->get().error_or({});
                }
                else if (auto const* boolean = map.get<genapi::Boolean>(feature->name()); boolean != nullptr)
                {
                    error = boolean->get().error_or({});
                }
                else if (auto const* enumeration = map.get<genapi::Enumeration>(feature->name()); enumeration != nullptr)
                {
                    error = enumeration->get().error_or({});
                }
                else if (auto const* text = map.get<genapi::String>(feature->name()); text != nullptr)
                {
                    error = text->get().error_or({});
                }
                ++reads.count;
                if (error.code)
                {
                    reads.failed.push_back(std::format("{}: {}", feature->name(), error.message()));
                }
            }
        }
    }

    std::vector<uint8_t> pattern(std::size_t size)
    {
        std::vector<uint8_t> bytes(size);
        for (std::size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        return bytes;
    }

    std::vector<uint8_t> jpeg_stream(uint16_t width, uint16_t height, uint8_t components, std::size_t entropy)
    {
        std::vector<uint8_t> data{
            0xFF, 0xD8,
            0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
            0xFF, 0xC0, 0x00, static_cast<uint8_t>(8 + 3 * components), 0x08, static_cast<uint8_t>(height >> 8),
            static_cast<uint8_t>(height), static_cast<uint8_t>(width >> 8), static_cast<uint8_t>(width), components};
        for (uint8_t id = 1; id <= components; ++id)
        {
            data.insert(data.end(), {id, 0x11, 0x00}); // sampling factors, quantization table
        }
        data.insert(data.end(), {0xFF, 0xDA, 0x00, static_cast<uint8_t>(6 + 2 * components), components});
        for (uint8_t id = 1; id <= components; ++id)
        {
            data.insert(data.end(), {id, 0x00}); // Huffman tables
        }
        data.insert(data.end(), {0x00, 0x3F, 0x00}); // spectral selection, approximation
        for (std::size_t i = 0; i < entropy; ++i)
        {
            data.push_back(static_cast<uint8_t>(i % 251));
        }
        data.insert(data.end(), {0xFF, 0xD9});
        return data;
    }

    void require(bool condition, std::string_view message)
    {
        if (not condition)
        {
            std::println(stderr, "{}", message);
            std::abort();
        }
    }

    gev::Socket open_socket()
    {
        auto socket = gev::Socket::open(0);
        require(socket.has_value(), "open_socket: no UDP socket");
        return std::move(*socket);
    }

    result<Frame> wait_ready(Stream& stream, nanoseconds timeout)
    {
        std::array<bool, 1> ready{};
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            std::array const set{readiness(stream)};
            auto waited = wait_any(set, ready, deadline);
            if (not waited)
            {
                return std::unexpected(waited.error());
            }
            auto frame = stream.wait(0ns);
            if (frame or frame.error() != Errc::timeout or steady_clock::now() >= deadline)
            {
                return frame;
            }
        }
    }

    Reads read_all(genapi::NodeMap const& map)
    {
        Reads reads;
        auto const* root = map.get<genapi::Category>("Root");
        if (root == nullptr)
        {
            reads.failed.push_back("no Root category");
            return reads;
        }
        read_under(map, *root, reads);
        return reads;
    }

    void exercise(genapi::NodeMap const& map, std::string_view xml, std::size_t limit)
    {
        constexpr std::string_view NAME = "Name=\"";
        std::size_t at = xml.find(NAME);
        for (std::size_t n = 0; n < limit and at != std::string_view::npos; ++n)
        {
            at += NAME.size();
            std::size_t const end = xml.find('"', at);
            if (end == std::string_view::npos)
            {
                return;
            }
            exercise_node(map, xml.substr(at, end - at));
            at = xml.find(NAME, end);
        }
    }

    Frame frame_of(std::vector<uint8_t>& payload, uint32_t pixel_format, uint32_t width, uint32_t height, uint16_t padding_x)
    {
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.status = FrameStatus::complete;
        frame.pixel_format = pixel_format;
        frame.width = width;
        frame.height = height;
        frame.padding_x = padding_x;
        return frame;
    }

    std::vector<uint16_t> mosaic(processing::Format format, uint32_t width, uint32_t height, std::array<uint16_t, 3> rgb)
    {
        std::vector<uint16_t> samples;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                int const channel = (static_cast<int>(x & 1) ^ format.red_x) + (static_cast<int>(y & 1) ^ format.red_y);
                samples.push_back(rgb[static_cast<std::size_t>(channel)]);
            }
        }
        return samples;
    }

    std::vector<uint8_t> encode(std::vector<uint16_t> const& samples, std::size_t width, processing::Depth depth)
    {
        std::vector<uint8_t> payload;
        std::size_t line = 0;
        for (std::size_t i = 0; i < samples.size(); ++i)
        {
            uint16_t const sample = samples[i];
            if (depth == processing::Depth::bits8)
            {
                payload.push_back(static_cast<uint8_t>(sample));
            }
            else if (processing::alignment(depth) > 1)
            {
                std::size_t const bits = static_cast<std::size_t>(std::bit_width(processing::full_scale(depth)));
                std::size_t const at = i % width * bits;
                if (at == 0)
                {
                    line = payload.size();
                }
                payload.resize(line + (at + bits + 7) / 8);
                for (std::size_t b = 0; b < bits; ++b)
                {
                    payload[line + (at + b) / 8] |= static_cast<uint8_t>((sample >> b & 1) << (at + b) % 8);
                }
            }
            else if (depth != processing::Depth::packed12)
            {
                payload.push_back(static_cast<uint8_t>(sample));
                payload.push_back(static_cast<uint8_t>(sample >> 8));
            }
            else if (i % width % 2 == 0)
            {
                payload.push_back(static_cast<uint8_t>(sample >> 4));
                payload.push_back(static_cast<uint8_t>(sample & 0xF));
                payload.push_back(0);
            }
            else
            {
                payload[payload.size() - 2] = static_cast<uint8_t>(payload[payload.size() - 2] | (sample & 0xF) << 4);
                payload.back() = static_cast<uint8_t>(sample >> 4);
            }
        }
        return payload;
    }

    namespace
    {
        constexpr std::array<int, 3> THIN_WHITE{235, 235, 235};
        constexpr std::array<int, 3> THIN_YELLOW{230, 220, 10};
        constexpr std::array<int, 3> THIN_DARK{40, 40, 40};
        // Mirrored at the image's edges, the diagonals of a site on the dark line are equal: it turns green there.
        constexpr int THIN_LINES_BORDER = 2;

        std::array<int, 3> thin_colour(int x, int y)
        {
            int const steep = 2 * x - y - 60;
            if (x == y + 2 or (steep >= 0 and steep < 4))
            {
                return THIN_YELLOW;
            }
            if (x + y == 66)
            {
                return THIN_DARK;
            }
            return THIN_WHITE;
        }
    }

    std::vector<uint8_t> thin_lines()
    {
        std::vector<uint8_t> payload;
        for (int y = 0; y < static_cast<int>(THIN_LINES_HEIGHT); ++y)
        {
            for (int x = 0; x < static_cast<int>(THIN_LINES_WIDTH); ++x)
            {
                payload.push_back(static_cast<uint8_t>(thin_colour(x, y)[static_cast<std::size_t>((x & 1) + (y & 1))]));
            }
        }
        return payload;
    }

    double darkest_on_thin_lines(std::vector<uint8_t> const& rgb)
    {
        constexpr std::array<double, 3> LUMA{0.299, 0.587, 0.114};
        double darkest = 0.0;
        for (int y = THIN_LINES_BORDER; y < static_cast<int>(THIN_LINES_HEIGHT) - THIN_LINES_BORDER; ++y)
        {
            for (int x = THIN_LINES_BORDER; x < static_cast<int>(THIN_LINES_WIDTH) - THIN_LINES_BORDER; ++x)
            {
                std::array<int, 3> const truth = thin_colour(x, y);
                std::size_t const at = static_cast<std::size_t>(y * static_cast<int>(THIN_LINES_WIDTH) + x) * 3;
                double deficit = 0.0;
                for (std::size_t c = 0; c < 3; ++c)
                {
                    deficit += LUMA[c] * (truth[c] - rgb[at + c]);
                }
                darkest = std::max(darkest, deficit);
            }
        }
        return darkest;
    }

    int greenest_on_thin_lines(std::vector<uint8_t> const& rgb)
    {
        int greenest = 0;
        for (int y = THIN_LINES_BORDER; y < static_cast<int>(THIN_LINES_HEIGHT) - THIN_LINES_BORDER; ++y)
        {
            for (int x = THIN_LINES_BORDER; x < static_cast<int>(THIN_LINES_WIDTH) - THIN_LINES_BORDER; ++x)
            {
                if (thin_colour(x, y) == THIN_YELLOW)
                {
                    continue;
                }
                std::size_t const at = static_cast<std::size_t>(y * static_cast<int>(THIN_LINES_WIDTH) + x) * 3;
                greenest = std::max(greenest, rgb[at + 1] - std::max(rgb[at], rgb[at + 2]));
            }
        }
        return greenest;
    }

    TemporaryFile::TemporaryFile()
        : path_{(std::filesystem::temp_directory_path() / "kickcam-XXXXXX").string()}
        , fd_{::mkostemp(path_.data(), O_CLOEXEC)}
    {
        require(fd_ >= 0, "TemporaryFile: mkostemp failed");
    }

    TemporaryFile::~TemporaryFile()
    {
        ::close(fd_);
        ::unlink(path_.c_str());
    }

    std::string const& TemporaryFile::path() const
    {
        return path_;
    }

    int TemporaryFile::fd() const
    {
        return fd_;
    }

    std::string node_of(Discovered const& found)
    {
        return found.spec.substr(found.spec.find(':') + 1);
    }
}
