#include "dma/heap.hpp"

#include "dma/buffer.hpp"

#include <cstddef>
#include <system_error>
#include <utility>

namespace dma {

DmaHeap::DmaHeap(vfio::VfioContainer& container, std::uint32_t pooled_pages)
    : container_{&container}, pooled_pages_{pooled_pages} {
}

DmaBuffer DmaHeap::alloc(std::size_t bytes, std::size_t alignment) {
    const auto page_size = geometry().mapping_alignment();
    if (pooled_pages_ && bytes > 0 && bytes <= page_size && geometry().allocation_alignment(alignment) == page_size) {
        if (!pool_) {
            try {
                pool_.emplace(*container_, page_size, pooled_pages_);
            } catch (const std::system_error&) {
                // A locked-memory limit may allow a single mapping but not the whole pool.
                pooled_pages_ = 0;
                return DmaBuffer{*container_, bytes, alignment};
            }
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
