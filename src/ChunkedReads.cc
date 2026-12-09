#include <algorithm>
#include <cassert>

#include "ChunkedReads.h"

namespace kickcam
{
    ChunkedReads::ChunkedReads(genapi::Port& device, std::size_t chunk)
        : device_{device}
        , chunk_{chunk}
    {
        assert(chunk > 0);
    }

    void ChunkedReads::rerun()
    {
        fetched_ = false;
    }

    void ChunkedReads::clear()
    {
        blocks_.clear();
        fetched_ = false;
    }

    std::vector<ChunkedReads::Block>::iterator ChunkedReads::holding(uint64_t at)
    {
        return std::ranges::find_if(blocks_, [at](Block const& known) { return known.address <= at and at < known.address + known.size; });
    }

    result<void> ChunkedReads::prefetch(uint64_t address, std::size_t size)
    {
        uint64_t const end = address + size;
        for (uint64_t at = address; at < end;)
        {
            auto block = holding(at);
            if (block != blocks_.end())
            {
                if (block->error.code)
                {
                    return std::unexpected(block->error);
                }
                at = block->address + block->size;
                continue;
            }
            if (fetched_)
            {
                return make_unexpected(Errc::again);
            }
            fetched_ = true;
            std::size_t const count = std::min<std::size_t>(chunk_, end - at);
            std::vector<uint8_t> bytes(count);
            auto fetched = device_.read(at, bytes);
            if (not fetched)
            {
                blocks_.push_back({at, {}, fetched.error(), count});
                return std::unexpected(fetched.error());
            }
            auto before = std::ranges::find_if(blocks_, [at](Block const& known) { return not known.error.code and known.address + known.size == at; });
            if (before != blocks_.end())
            {
                before->bytes.insert(before->bytes.end(), bytes.begin(), bytes.end());
                before->size += count;
            }
            else
            {
                blocks_.push_back({at, std::move(bytes), {}, count});
            }
        }
        return {};
    }

    result<void> ChunkedReads::read(uint64_t address, std::span<uint8_t> data)
    {
        auto fetched = prefetch(address, data.size());
        if (not fetched)
        {
            return fetched;
        }
        uint64_t const end = address + data.size();
        for (uint64_t at = address; at < end;)
        {
            auto block = holding(at);
            std::size_t const count = std::min<std::size_t>(end - at, block->address + block->size - at);
            std::copy_n(block->bytes.begin() + static_cast<std::ptrdiff_t>(at - block->address), count, data.begin() + static_cast<std::ptrdiff_t>(at - address));
            at += count;
        }
        return {};
    }

    result<void> ChunkedReads::write(uint64_t, std::span<uint8_t const>)
    {
        return make_unexpected(Errc::not_writable);
    }
}
