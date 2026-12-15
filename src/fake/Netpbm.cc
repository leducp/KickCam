#include <charconv>
#include <format>
#include <limits>

#include "fake/Netpbm.h"

namespace kickcam::fake
{
    namespace
    {
        bool blank(uint8_t c)
        {
            return c == ' ' or c == '\t' or c == '\n' or c == '\r' or c == '\v' or c == '\f';
        }

        class Header
        {
        public:
            Header(std::span<uint8_t const> bytes, std::vector<std::string>& comments)
                : bytes_{bytes}
                , comments_{comments}
            {
            }

            result<uint32_t> number(char const* name)
            {
                skip();
                char const* first = reinterpret_cast<char const*>(bytes_.data()) + at_;
                char const* last = reinterpret_cast<char const*>(bytes_.data()) + bytes_.size();
                uint32_t value = 0;
                auto const [end, failure] = std::from_chars(first, last, value);
                if (failure != std::errc{} or (end != last and not blank(static_cast<uint8_t>(*end)) and *end != '#'))
                {
                    return make_unexpected(Errc::invalid_parameter, std::format("bad {}", name));
                }
                at_ += static_cast<std::size_t>(end - first);
                return value;
            }

            // The single blank that ends the header.
            result<std::size_t> raster()
            {
                if (at_ >= bytes_.size() or not blank(bytes_[at_]))
                {
                    return make_unexpected(Errc::invalid_parameter, "no blank after maxval");
                }
                return at_ + 1;
            }

        private:
            void skip()
            {
                while (at_ < bytes_.size())
                {
                    if (blank(bytes_[at_]))
                    {
                        ++at_;
                        continue;
                    }
                    if (bytes_[at_] != '#')
                    {
                        return;
                    }
                    std::size_t end = at_;
                    while (end < bytes_.size() and bytes_[end] != '\n' and bytes_[end] != '\r')
                    {
                        ++end;
                    }
                    std::string comment{bytes_.begin() + static_cast<std::ptrdiff_t>(at_ + 1), bytes_.begin() + static_cast<std::ptrdiff_t>(end)};
                    std::size_t const first = comment.find_first_not_of(" \t");
                    std::size_t const last = comment.find_last_not_of(" \t");
                    if (first == std::string::npos)
                    {
                        comment.clear();
                    }
                    else
                    {
                        comment = comment.substr(first, last + 1 - first);
                    }
                    comments_.push_back(std::move(comment));
                    at_ = end;
                }
            }

            std::span<uint8_t const> bytes_;
            std::vector<std::string>& comments_;
            std::size_t at_{2};
        };
    }

    result<Netpbm> parse_netpbm(std::span<uint8_t const> bytes)
    {
        Netpbm image{};
        if (bytes.size() < 2 or bytes[0] != 'P' or (bytes[1] != '5' and bytes[1] != '6'))
        {
            return make_unexpected(Errc::invalid_parameter, "not a binary PGM (P5) or PPM (P6)");
        }
        image.channels = 1;
        if (bytes[1] == '6')
        {
            image.channels = 3;
        }
        Header header{bytes, image.comments};
        auto width = header.number("width");
        auto height = header.number("height");
        auto maxval = header.number("maxval");
        for (auto const* field : {&width, &height, &maxval})
        {
            if (not *field)
            {
                return std::unexpected(field->error());
            }
        }
        if (*width == 0 or *height == 0)
        {
            return make_unexpected(Errc::invalid_parameter, std::format("empty image {} x {}", *width, *height));
        }
        if (*maxval == 0 or *maxval > std::numeric_limits<uint16_t>::max())
        {
            return make_unexpected(Errc::invalid_parameter, std::format("maxval {} outside 1 to 65535", *maxval));
        }
        auto raster = header.raster();
        if (not raster)
        {
            return std::unexpected(raster.error());
        }
        image.width = *width;
        image.height = *height;
        image.maxval = *maxval;

        std::size_t width_bytes = 1;
        if (image.maxval > 255)
        {
            width_bytes = 2;
        }
        uint64_t const count = uint64_t{image.width} * image.height * image.channels;
        if ((bytes.size() - *raster) / width_bytes < count)
        {
            return make_unexpected(Errc::invalid_parameter, std::format("{} bytes of raster, {} x {} needs {}", bytes.size() - *raster,
                                                                        image.width, image.height, count * width_bytes));
        }
        image.samples.resize(count);
        uint8_t const* raw = bytes.data() + *raster;
        for (std::size_t i = 0; i < count; ++i)
        {
            uint16_t sample = raw[i];
            if (width_bytes == 2)
            {
                sample = static_cast<uint16_t>(raw[2 * i] << 8 | raw[2 * i + 1]);
            }
            if (sample > image.maxval)
            {
                return make_unexpected(Errc::invalid_parameter, std::format("sample {} above maxval {}", sample, image.maxval));
            }
            image.samples[i] = sample;
        }
        return image;
    }
}
