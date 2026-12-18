#pragma once

#include "vfio/container.hpp"

#include <optional>
#include <memory>

namespace dma {

struct PageAllocation;
struct DmaView;

class PagePoolImpl;
class PageAllocationImpl;

// a page pool that preallocates a list of pages at construction time
class PagePool {
public:
    PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count);
    ~PagePool() = default;

    PagePool(const PagePool&) = delete;
    PagePool(PagePool&&) = delete;

    PagePool& operator=(const PagePool&) = delete;
    PagePool& operator=(PagePool&&) = delete;

    std::optional<PageAllocation> allocate();

private:
    void release(const PageAllocation& buffer);
    
    std::unique_ptr<PagePoolImpl> pimpl_;
    friend PageAllocationImpl;
};

struct PageAllocation {
private:
    using IOVA = std::uint64_t;
public:
    PageAllocation(PagePool* pool, DmaView view, std::uint32_t idx);
    ~PageAllocation() = default;

    PageAllocation(PageAllocation&&) noexcept = default;
    PageAllocation& operator=(PageAllocation&&) noexcept = default;

    PageAllocation(const PageAllocation&) = delete;
    PageAllocation& operator=(const PageAllocation&) = delete;

    std::byte* uva() const;
    IOVA iova() const;
private:
    std::unique_ptr<PageAllocationImpl> pimpl_;
    friend PagePoolImpl;
};

}  // namespace dma
