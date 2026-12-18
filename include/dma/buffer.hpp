#pragma once

#include "dma/page_pool.hpp"
#include "os/mmap.hpp"
#include "vfio/container.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace dma {

using IOVA = std::uint64_t;

struct DmaView;

// Owns a dedicated VFIO mapping or leases a page of a shared mapping.
// In either case the VFIO container must outlive the buffer.
class DmaBuffer {
public:
    // create and map a anon+shared host memory, and then map the UVA to an IOVA via VfioContainer
    DmaBuffer(vfio::VfioContainer& vfio, std::size_t size, std::size_t alignment = 1);

    explicit DmaBuffer(PageAllocation page);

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

// non owning view to a DmaBuffer
struct DmaView {
    DmaView() = default;

    explicit DmaView(const DmaBuffer& buffer);

    DmaView(std::byte* u, IOVA i, std::size_t s);

    DmaView subview(std::size_t offset, std::size_t len) const;

    std::byte* uva = nullptr;
    IOVA iova = 0;
    std::size_t size = 0;
};

}  // namespace dma
