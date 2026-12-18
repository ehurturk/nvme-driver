#pragma once

#include "dma/page_allocation.hpp"
#include "dma/view.hpp"
#include "os/mmap.hpp"
#include "vfio/container.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace dma {

// DmaBuffer: A buffer that is DMA'able across VFIO using IOMMU.
// Owns a memory buffer that is memory mapped using MAP_SHARED and MAP_ANONYMOUS flags.
// Owned memory buffer will have a mapping of memory process virtual address to the allocated
// IO virtual address via the provided VfioContainer
class DmaBuffer {
public:
    // Create a DmaBuffer through a page from a page pool.
    // The buffer will have a size of a standard page
    explicit DmaBuffer(PageAllocation page);

    // Create and map an anon+shared host memory, and then map the UVA to an IOVA via VfioContainer
    DmaBuffer(vfio::VfioContainer& vfio, std::size_t size, std::size_t alignment = 1);

    ~DmaBuffer();

    DmaBuffer(const DmaBuffer&) = delete;
    DmaBuffer& operator=(const DmaBuffer&) = delete;

    DmaBuffer(DmaBuffer&& other) noexcept;
    DmaBuffer& operator=(DmaBuffer&& other) noexcept;

    IOVA iova() const;

    std::byte* uva() const;

    std::size_t size() const;

    DmaView subview(std::size_t offset, std::size_t len) const;

private:
    std::optional<PageAllocation> page_;
    vfio::VfioContainer* vfio_ = nullptr;
    os::MappedMemory memory_;
    IOVA iova_ = 0;
};

}  // namespace dma
