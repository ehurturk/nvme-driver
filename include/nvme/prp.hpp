#pragma once

#include "nvme/command.hpp"
#include "nvme/controller_state.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace nvme {

// The DMA view is contiguous in IOVA space. PRP2 can name one more page directly.
inline Result<wire::DataPointer> make_prps(dma::DmaView data, std::size_t bytes, std::size_t page_size) {
    if (!std::has_single_bit(page_size) || data.iova % 4 != 0 || bytes == 0 || bytes > data.size ||
        bytes - 1 > std::numeric_limits<dma::IOVA>::max() - data.iova) {
        return std::unexpected{Error{"Invalid DMA range for PRP transfer", Error::Severity::ERROR}};
    }
    const auto first = page_size - data.iova % page_size;
    if (bytes <= first) {
        return wire::DataPointer::prp(data.iova);
    }
    if (bytes - first > page_size) {
        return std::unexpected{Error{"Transfer requires a PRP list", Error::Severity::ERROR}};
    }
    return wire::DataPointer::prp(data.iova, data.iova + first);
}

inline Result<std::size_t> transfer_bytes(
    const ControllerState& state,
    std::uint32_t nsid,
    std::uint64_t slba,
    std::uint32_t blocks,
    std::size_t page_size
) {
    const auto& namespaces = state.namespaces();
    const auto ns = std::ranges::find(namespaces, nsid, &NamespaceInfo::nsid);
    if (ns == namespaces.end() || ns->metadata_size != 0 || ns->lba_size_bytes < 512) {
        return std::unexpected{Error{"Unsupported namespace or LBA format for I/O", Error::Severity::ERROR}};
    }
    if (blocks == 0 || slba >= ns->size || blocks > ns->size - slba) {
        return std::unexpected{Error{"LBA range outside namespace", Error::Severity::ERROR}};
    }
    if (ns->lba_size_bytes > (2 * page_size) / blocks) {
        return std::unexpected{Error{"Transfer requires a PRP list", Error::Severity::ERROR}};
    }
    return std::size_t{blocks} * ns->lba_size_bytes;
}

}  // namespace nvme
