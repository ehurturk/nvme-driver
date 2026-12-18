#include "dma/heap.hpp"

#include "dma/buffer.hpp"

#include <cstddef>

namespace dma {

DmaHeap::DmaHeap(vfio::VfioContainer& container, std::uint32_t pooled_pages)
    : container_{&container}, pooled_pages_{pooled_pages} {
}

DmaBuffer DmaHeap::alloc(std::size_t bytes, std::size_t alignment) {
    const auto& geometry = container_->dma_geometry();
    const auto page_size = geometry.mapping_alignment();

    if (pooled_pages_ != 0 && bytes > 0 && bytes <= page_size && page_size == geometry.allocation_alignment(alignment)) {
        if (!pool_) {
            // initialize the pool
            pool_.emplace(*container_, page_size, pooled_pages_);
        }

        if (auto page = pool_->allocate()) {
            return DmaBuffer{std::move(*page)};
        }
    }

    return DmaBuffer{*container_, bytes, alignment};
}

const vfio::DmaGeometry& DmaHeap::geometry() const {
    return container_->dma_geometry();
}

}  // namespace dma
