#include "dma/page_pool.hpp"

#include "dma/buffer.hpp"
#include "dma/page_allocation.hpp"
#include "vfio/container.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace dma {

namespace {

std::size_t region_bytes(std::size_t page_size, std::uint32_t page_count) {
    assert(page_count != 0 && std::has_single_bit(page_size) && "PagePool page_count must be nonzero and power of 2");
    assert(
        page_count <= std::numeric_limits<std::size_t>::max() / page_size && "PagePool region size overflows std::size_t"
    );

    return static_cast<std::size_t>(page_count) * page_size;
}

}  // namespace

// page_size is also passed as the alignment so every page starts on a page_size boundary in both UVA and IOVA
PagePool::PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count)
    : region_{container, region_bytes(page_size, page_count), page_size},
      page_count_{page_count},
      page_size_{page_size} {
    free_list_.reserve(page_count_);
    for (std::uint32_t i = 0; i < page_count_; i++) {
        free_list_.push_back(i);
    }
}

PagePool::~PagePool() {
    assert(free_list_.size() == page_count_ && "Not all pages are released");
}

std::optional<PageAllocation> PagePool::allocate() {
    if (free_list_.empty()) {
        // no free page left...
        return std::nullopt;
    }

    std::uint32_t free_page_idx = free_list_.back();
    free_list_.pop_back();

    return PageAllocation{
        *this,
        region_.subview(static_cast<std::size_t>(free_page_idx) * page_size_, page_size_),
        free_page_idx
    };
}

void PagePool::release(std::uint32_t index) noexcept {
    assert(index < page_count_ && "Page index out of range");
    // TODO: a bitmask allocator is probably more efficient here
    assert(!std::ranges::contains(free_list_, index) && "Index is already free");
    free_list_.push_back(index);
}

PageAllocation::PageAllocation(PagePool& pool, DmaView view, std::uint32_t index) noexcept
    : pool_{&pool}, view_{view}, index_{index} {
}

PageAllocation::~PageAllocation() {
    release();
}

PageAllocation::PageAllocation(PageAllocation&& other) noexcept
    : pool_{std::exchange(other.pool_, nullptr)}, view_{other.view_}, index_{other.index_} {
}

PageAllocation& PageAllocation::operator=(PageAllocation&& other) noexcept {
    if (this != &other) {
        release();
        pool_ = std::exchange(other.pool_, nullptr);
        view_ = other.view_;
        index_ = other.index_;
    }
    return *this;
}

std::byte* PageAllocation::uva() const {
    return view_.uva;
}

IOVA PageAllocation::iova() const {
    return view_.iova;
}

std::size_t PageAllocation::size() const {
    return view_.size;
}

void PageAllocation::release() noexcept {
    if (pool_ != nullptr) {
        pool_->release(index_);
        pool_ = nullptr;
    }
}

}  // namespace dma
