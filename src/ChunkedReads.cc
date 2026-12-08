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

    result<void> ChunkedReads::read(uint64_t address, std::span<uint8_t> data)
    {
        std::size_t done = 0;
        while (done < data.size())
        {
            uint64_t const at = address + done;
            auto block = std::ranges::find_if(blocks_, [at](Block const& known) { return known.address <= at and at < known.address + known.size; });
            if (block != blocks_.end())
            {
                if (block->error.code)
                {
                    return std::unexpected(block->error);
                }
                std::size_t const count = std::min<std::size_t>(data.size() - done, block->address + block->size - at);
                std::copy_n(block->bytes.begin() + static_cast<std::ptrdiff_t>(at - block->address), count, data.begin() + static_cast<std::ptrdiff_t>(done));
                done += count;
                continue;
            }
            if (fetched_)
            {
                return make_unexpected(Errc::again);
            }
            fetched_ = true;
            std::size_t const count = std::min(chunk_, data.size() - done);
            std::vector<uint8_t> bytes(count);
            auto fetched = device_.read(at, bytes);
            if (not fetched)
            {
                blocks_.push_back({at, {}, fetched.error(), count});
                return std::unexpected(fetched.error());
            }
            // Contiguous chunks grow one block: replays copy from few blocks.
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

    result<void> ChunkedReads::write(uint64_t, std::span<uint8_t const>)
    {
        return make_unexpected(Errc::not_writable);
    }
}
