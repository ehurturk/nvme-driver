#pragma once

#include "dma/buffer.hpp"
#include "dma/page_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace dma {

class DmaHeap {
public:
    // Initializes DmaHeap with a number of pooled pages
    // NOTE: pages are pooled on the first call to alloc(), if you don't want a page pool backed
    // DmaHeap set pooled_pages to 0
    explicit DmaHeap(vfio::VfioContainer& container, std::uint32_t pooled_pages = 32);

    // return a dma buffer with page-rounded size
    DmaBuffer alloc(std::size_t bytes, std::size_t alignment = 1);

    const vfio::DmaGeometry& geometry() const;

private:
    vfio::VfioContainer* container_;

    std::uint32_t pooled_pages_;
    std::optional<PagePool> pool_;
};

}  // namespace dma
