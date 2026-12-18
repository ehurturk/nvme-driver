#pragma once

#include "dma/buffer.hpp"
#include "dma/page_allocation.hpp"
#include "vfio/container.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace dma {

// a page pool that preallocates a list of pages at construction time
class PagePool {
public:
    PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count);
    ~PagePool();

    PagePool(const PagePool&) = delete;
    PagePool(PagePool&&) = delete;

    PagePool& operator=(const PagePool&) = delete;
    PagePool& operator=(PagePool&&) = delete;

    std::optional<PageAllocation> allocate();

private:
    friend class PageAllocation;

    void release(std::uint32_t index) noexcept;

    DmaBuffer region_;
    std::uint32_t page_count_;
    std::size_t page_size_;

    std::vector<std::uint32_t> free_list_;
};

}  // namespace dma
