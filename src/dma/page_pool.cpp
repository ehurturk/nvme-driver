#include "dma/page_pool.hpp"

#include "dma/buffer.hpp"
#include "vfio/container.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace dma {

namespace {

std::size_t region_bytes(std::size_t page_size, std::uint32_t page_count) {
    if (page_count == 0 || !std::has_single_bit(page_size)) {
        throw std::invalid_argument("PagePool requires a nonzero page count and a power-of-two page size");
    }
    if (page_count > std::numeric_limits<std::size_t>::max() / page_size) {
        throw std::overflow_error("PagePool region size overflows std::size_t");
    }

    return static_cast<std::size_t>(page_count) * page_size;
}

}  // namespace

struct PagePoolState {
    PagePoolState(vfio::VfioContainer& container, std::size_t size, std::uint32_t count)
        : region{container, region_bytes(size, count), size}, page_size{size} {
        free_list.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            free_list.push_back(i);
        }
    }

    DmaBuffer region;
    std::size_t page_size;
    std::vector<std::uint32_t> free_list;
};

PagePool::PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count)
    : state_{std::make_shared<PagePoolState>(container, page_size, page_count)} {
}

std::optional<PageAllocation> PagePool::allocate() {
    auto& free = state_->free_list;
    if (free.empty()) {
        return std::nullopt;
    }
    const auto index = free.back();
    free.pop_back();
    PageAllocation page{state_, index};
    // Preserve the zero-filled contents of a fresh anonymous mapping.
    std::memset(page.uva(), 0, page.size());
    return page;
}

PageAllocation::PageAllocation(std::shared_ptr<PagePoolState> state, std::uint32_t index)
    : state_{std::move(state)}, index_{index} {
}

PageAllocation::~PageAllocation() {
    if (state_) {
        assert(!std::ranges::contains(state_->free_list, index_));
        state_->free_list.push_back(index_);
    }
}

PageAllocation& PageAllocation::operator=(PageAllocation&& other) noexcept {
    PageAllocation incoming{std::move(other)};
    state_.swap(incoming.state_);
    std::swap(index_, incoming.index_);
    return *this;
}

std::byte* PageAllocation::uva() const {
    return state_->region.uva() + index_ * state_->page_size;
}

std::uint64_t PageAllocation::iova() const {
    return state_->region.iova() + index_ * state_->page_size;
}

std::size_t PageAllocation::size() const {
    return state_->page_size;
}

}  // namespace dma
