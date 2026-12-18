#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace vfio {
class VfioContainer;
}

namespace dma {

struct PagePoolState;

// A lease keeps the mapping alive even if the heap is destroyed first.
class PageAllocation {
public:
    ~PageAllocation();
    PageAllocation(PageAllocation&& other) noexcept = default;
    PageAllocation& operator=(PageAllocation&& other) noexcept;

    std::byte* uva() const;
    std::uint64_t iova() const;
    std::size_t size() const;

private:
    friend class PagePool;
    PageAllocation(std::shared_ptr<PagePoolState> state, std::uint32_t index);

    std::shared_ptr<PagePoolState> state_;
    std::uint32_t index_;
};

class PagePool {
public:
    PagePool(vfio::VfioContainer& container, std::size_t page_size, std::uint32_t page_count);
    std::optional<PageAllocation> allocate();

private:
    std::shared_ptr<PagePoolState> state_;
};

}  // namespace dma
