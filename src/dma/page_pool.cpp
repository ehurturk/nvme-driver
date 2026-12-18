#include "dma/page_pool.hpp"

#include "dma/buffer.hpp"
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

class PagePoolImpl {
public:
    PagePoolImpl(PagePool* pool, vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count);
    ~PagePoolImpl();

    PagePoolImpl(const PagePoolImpl&) = delete;
    PagePoolImpl(PagePoolImpl&&) = delete;

    PagePoolImpl& operator=(const PagePoolImpl&) = delete;
    PagePoolImpl& operator=(PagePoolImpl&&) = delete;

    std::optional<PageAllocation> allocate();
    void release(const PageAllocation& buffer);
    
private:
    PagePool* parent_pool_;
    
    DmaBuffer region_;
    std::uint32_t page_count_;
    std::size_t page_size_;

    std::vector<std::uint32_t> free_list_;
};

class PageAllocationImpl {
public:
    PageAllocationImpl(PageAllocation* alloc, PagePool* pool, DmaView view, std::uint32_t idx) : alloc_{alloc}, data_(view), free_page_idx_{idx}, pool_{pool} {
    }

    ~PageAllocationImpl();

    PageAllocationImpl(PageAllocationImpl&&) noexcept;
    PageAllocationImpl& operator=(PageAllocationImpl&&) noexcept;

    PageAllocationImpl(const PageAllocationImpl&) = delete;
    PageAllocationImpl& operator=(const PageAllocationImpl&) = delete;
    
private:
    PageAllocation* alloc_;
    
    DmaView data_;
    std::uint32_t free_page_idx_;
    PagePool* pool_;
    friend PagePoolImpl;

public:
    std::byte* uva() const { return data_.uva; }
    IOVA iova() const { return data_.iova; }
};

PagePoolImpl::PagePoolImpl(PagePool* pool, vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count)
    : parent_pool_{pool}, region_(container, region_bytes(page_size, page_count), page_size),
      page_count_{page_count},
      page_size_{page_size} {
    free_list_.reserve(page_count_);
    for (std::uint32_t i = 0; i < page_count_; i++) {
        free_list_.push_back(i);
    }
}

PagePoolImpl::~PagePoolImpl() {
    assert(free_list_.size() == page_count_ && "Not all pages are released");
}

std::optional<PageAllocation> PagePoolImpl::allocate() {
    if (free_list_.empty()) {
        // no free page left...
        return std::nullopt;
    }

    std::uint32_t free_page_idx = free_list_.back();
    free_list_.pop_back();
    
    return PageAllocation{
        parent_pool_,
        region_.subview(static_cast<std::size_t>(free_page_idx) * page_size_, page_size_),
        free_page_idx
    };
}

void PagePoolImpl::release(const PageAllocation& buffer) {
    assert(buffer.pimpl_->free_page_idx_ < page_count_ && "Page index out of range");
    // TODO: a bitmask allocator is probably more efficient here
    assert(!std::ranges::contains(free_list_, buffer.pimpl_->free_page_idx_) && "Index is already free");
    free_list_.push_back(buffer.pimpl_->free_page_idx_);
}

// page_size is also passed as the alignment so every page starts on a page_size boundary in both UVA and IOVA
PagePool::PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count):
    pimpl_{std::make_unique<PagePoolImpl>(this, container, page_size, page_count)} {
}

std::optional<PageAllocation> PagePool::allocate() {
    return pimpl_->allocate();
}
    
void PagePool::release(const PageAllocation& buffer) {
        pimpl_->release(buffer);
}
    
PageAllocationImpl::~PageAllocationImpl() {
    if (pool_ != nullptr) {
        pool_->release(*alloc_);
    }
}

PageAllocationImpl::PageAllocationImpl(PageAllocationImpl&& other) noexcept
: alloc_{std::exchange(other.alloc_, nullptr)}, data_{other.data_}, free_page_idx_{other.free_page_idx_}, pool_{std::exchange(other.pool_, nullptr)} {
}

PageAllocation::PageAllocation(PagePool* pool, DmaView view, std::uint32_t idx) : pimpl_{std::make_unique<PageAllocationImpl>(this, pool, view, idx)} {
}

PageAllocationImpl& PageAllocationImpl::operator=(PageAllocationImpl&& other) noexcept {
    if (this == &other) {
        return *this;
    }

    if (pool_ != nullptr) {
        pool_->release(*alloc_);
    }

    data_ = other.data_;
    free_page_idx_ = other.free_page_idx_;
    pool_ = std::exchange(other.pool_, nullptr);

    return *this;
}

}  // namespace dma
