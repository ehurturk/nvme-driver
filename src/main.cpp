#include "dma/heap.hpp"
#include "nvme/admin/api.hpp"
#include "nvme/command.hpp"
#include "nvme/controller.hpp"
#include "nvme/controller_state.hpp"
#include "nvme/io/read.hpp"
#include "nvme/io/write.hpp"
#include "nvme/spec.hpp"
#include "os/mmio.hpp"
#include "vfio/container.hpp"
#include "vfio/device.hpp"
#include "vfio/group.hpp"

#include <linux/vfio.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

const std::string NVME_PCI_ADDR{"0000:01:00.0"};
constexpr int NVME_GROUP_ID = 6;
constexpr std::uint32_t demo_nsid = 1;
constexpr std::uint16_t demo_blocks = 4;
constexpr std::string_view message = "hello nvme";

std::optional<std::size_t> demo_transfer_size(const nvme::ControllerState& state, std::size_t page_size) {
    const auto& namespaces = state.namespaces();
    const auto ns = std::ranges::find(namespaces, demo_nsid, &nvme::NamespaceInfo::nsid);
    if (ns == namespaces.end()) {
        std::println("[ERROR]: Could not identify namespace {}", demo_nsid);
        return std::nullopt;
    }
    if (ns->size < demo_blocks || ns->metadata_size != 0 || ns->lba_size_bytes < 512) {
        std::println("[ERROR]: Unsupported namespace size, metadata or LBA format for demo I/O");
        return std::nullopt;
    }
    // Read and Write currently supply only PRP1, with a page-aligned buffer.
    if (ns->lba_size_bytes > page_size / demo_blocks) {
        std::println("[ERROR]: {} LBAs of {} bytes exceed one NVMe page", demo_blocks, ns->lba_size_bytes);
        return std::nullopt;
    }
    return std::size_t{demo_blocks} * ns->lba_size_bytes;
}

std::optional<nvme::ControllerState> execute_identify_controller_command(nvme::Controller& controller) {
    auto identify_result = nvme::admin::identify_controller(controller);

    if (!identify_result) {
        std::println("[ERROR]: {}", identify_result.error().reason);
        return std::nullopt;
    }

    nvme::ControllerState state{
        identify_result->mdts(),
        identify_result->cntlid(),
        identify_result->sqes(),
        identify_result->cqes(),
        identify_result->nn()
    };

    std::println("NVMe Properties:");
    std::println("\tVersion ID: {}", identify_result->vid());
    std::println("\tSerial Number: {}", identify_result->serial());
    std::println("\tModel Number: {}", identify_result->model().data());
    std::println("\tMaximum Data Transfer Size: {}", identify_result->mdts());
    std::println("\tController ID: {}", identify_result->cntlid());
    std::println("\tSubmission Queue Entry Size: {}", identify_result->sqes());
    std::println("\tCompletion Queue Entry Size: {}", identify_result->cqes());
    std::println("\tNumber of Namespaces: {}", identify_result->nn());

    return state;
}

void execute_identify_namespace_commands(nvme::Controller& controller, nvme::ControllerState& state) {
    auto nsids = nvme::admin::list_active_namespaces(controller);
    if (!nsids) {
        std::println("[ERROR]: {}", nsids.error().reason);
        return;
    }

    std::println("Active namespaces: {}", nsids->size());

    for (const std::uint32_t nsid : *nsids) {
        nvme::Result<nvme::admin::IdentifyNamespaceData> ns =
            nvme::admin::identify_namespace(controller, nsid);

        if (!ns) {
            std::println("[ERROR]: {}", ns.error().reason);
            continue;
        }

        std::println("Namespace {}:", nsid);
        std::println("\tSize (NSZE): {} LBAs", ns->nsze());
        std::println("\tCapacity (NCAP): {} LBAs", ns->ncap());
        std::println("\tIn use (NUSE): {} LBAs", ns->nuse());
        std::println("\tLBA size: {} bytes", ns->lba_size_bytes());
        std::println("\tMetadata size: {} bytes", ns->active_lba_format().metadata_size);

        state.add_namespace(
            nvme::NamespaceInfo{
                .nsid = nsid,
                .size = ns->nsze(),
                .capacity = ns->ncap(),
                .in_use = ns->nuse(),
                .lba_size_bytes = ns->lba_size_bytes(),
                .metadata_size = ns->active_lba_format().metadata_size
            }
        );
    }
}

void execute_read_logs_command(nvme::Controller& controller) {
    auto smart = nvme::admin::read_smart_log(controller);
    if (!smart) {
        std::println("[ERROR]: {}", smart.error().reason);
        return;
    }

    std::println(
        "SMART: temperature {} K, spare {}%, used {}%, read {} units, written {} units",
        smart->composite_temperature_kelvin(),
        smart->available_spare(),
        smart->percentage_used(),
        smart->data_units_read(),
        smart->data_units_written()
    );

    auto errors = nvme::admin::read_error_log(controller);
    if (!errors) {
        std::println("[ERROR]: {}", errors.error().reason);
        return;
    }

    std::println("Error log entries: {}", errors->size());
}

}  // namespace

int main() {
    namespace na = nvme::admin;

    try {
        vfio::VfioContainer container;
        vfio::VfioGroup group{std::format("/dev/vfio/{}", NVME_GROUP_ID), container};
        vfio::VfioDevice& device = group.get_device(NVME_PCI_ADDR);

        dma::DmaHeap dma_heap{container};

        // map BAR0 into address space of this driver's process so that we can access controller registers via MMIO
        os::MappedMemory bar0 = device.map_region(VFIO_PCI_BAR0_REGION_INDEX);

        nvme::Controller controller{nvme::NvmeDeviceHandle(os::MmioRegion{bar0.data()}, dma_heap)};

        if (auto configured = controller.configure(); !configured) {
            std::println("[ERROR]: {}", configured.error().reason);
            return EXIT_FAILURE;
        }

        auto state = execute_identify_controller_command(controller);
        if (!state) {
            return EXIT_FAILURE;
        }

        execute_identify_namespace_commands(controller, *state);
        const auto page_size = controller.configuration().nvme_page_size;
        const auto bytes = demo_transfer_size(*state, page_size);
        if (!bytes) {
            return EXIT_FAILURE;
        }
        controller.set_state(std::move(*state));

        execute_read_logs_command(controller);

        {
            auto allocated = na::set_number_of_queues(controller, nvme::constants::NR_IO_SQ, nvme::constants::NR_IO_CQ);

            if (!allocated) {
                std::println("[ERROR]: {}", allocated.error().reason);
                return EXIT_FAILURE;
            }

            std::println("# of IOSQs allocated: {}", allocated->allocated_sq);
            std::println("# of IOCQs allocated: {}", allocated->allocated_cq);
        }

        nvme::Result<nvme::QueueId> io_qid = na::create_io_queue_pair(controller, nvme::constants::IO_DEPTH);

        if (!io_qid) {
            std::println("[ERROR]: {}", io_qid.error().reason);
            return EXIT_FAILURE;
        }

        std::println("Created IO queue pair (qid {}, cqid {})", io_qid->value, io_qid->value);

        // NVMe encodes the number of logical blocks as a zero-based value.
        constexpr std::uint16_t nlb = demo_blocks - 1;
        {
            auto write_buf = dma_heap.alloc(*bytes, page_size);
            std::memset(write_buf.uva(), 0, *bytes);
            std::memcpy(write_buf.uva(), message.data(), message.size());

            auto written = controller.execute(
                *io_qid, nvme::io::commands::Write{demo_nsid, 0, nlb}, std::move(write_buf)
            );
            if (!written) {
                std::println("[ERROR]: {}", written.error().reason);
                return EXIT_FAILURE;
            }
            std::println("[INFO]: Wrote {} LBAs to namespace {}", demo_blocks, demo_nsid);
        }

        {
            auto read = controller.execute(
                *io_qid, nvme::io::commands::Read{demo_nsid, 0, nlb}, dma_heap.alloc(*bytes, page_size)
            );
            if (!read) {
                std::println("[ERROR]: {}", read.error().reason);
                return EXIT_FAILURE;
            }
            utils::hexdump(std::span<const std::byte>{read->uva(), *bytes});
        }
    } catch (const std::exception& e) {
        std::println("[FATAL]: {}", e.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
