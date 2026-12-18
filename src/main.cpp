#include "dma/heap.hpp"
#include "nvme/admin/api.hpp"
#include "nvme/command.hpp"
#include "nvme/controller.hpp"
#include "nvme/controller_state.hpp"
#include "nvme/io/read.hpp"
#include "nvme/io/write.hpp"
#include "nvme/prp.hpp"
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
#include <vector>

namespace {

const std::string NVME_PCI_ADDR{"0000:01:00.0"};
constexpr int NVME_GROUP_ID = 6;
constexpr std::uint32_t demo_nsid = 1;
constexpr std::uint64_t demo_slba = 0;
constexpr std::uint16_t demo_blocks = 4;
constexpr std::string_view message = "hello nvme";

bool verify_read_back(std::span<const std::byte> expected, std::span<const std::byte> actual) {
    if (expected.size() != actual.size()) {
        std::println("[ERROR]: Expected {} bytes, read {}", expected.size(), actual.size());
        return false;
    }
    const auto [want, got] = std::ranges::mismatch(expected, actual);
    if (want != expected.end()) {
        std::println(
            "[ERROR]: Read-back mismatch at byte {} (expected {:#04x}, got {:#04x})",
            want - expected.begin(), std::to_integer<unsigned>(*want), std::to_integer<unsigned>(*got)
        );
        return false;
    }
    std::println("[INFO]: Verified all {} bytes", actual.size());
    return true;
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
    std::println("\tModel Number: {}", identify_result->model());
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
        const auto bytes = nvme::transfer_bytes(*state, demo_nsid, demo_slba, demo_blocks, page_size);
        if (!bytes) {
            std::println("[ERROR]: {}", bytes.error().reason);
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
        std::vector<std::byte> expected(*bytes);
        std::memcpy(expected.data(), message.data(), message.size());
        {
            auto write_buf = dma_heap.alloc(*bytes, page_size);
            std::memcpy(write_buf.uva(), expected.data(), expected.size());

            auto written = controller.execute(
                *io_qid, nvme::io::commands::Write{demo_nsid, demo_slba, nlb}, std::move(write_buf)
            );
            if (!written) {
                std::println("[ERROR]: {}", written.error().reason);
                return EXIT_FAILURE;
            }
            std::println("[INFO]: Wrote {} LBAs to namespace {}", demo_blocks, demo_nsid);
        }

        {
            auto read_buf = dma_heap.alloc(*bytes, page_size);
            // Untouched bytes must differ from the zero padding in the expected payload.
            std::memset(read_buf.uva(), 0xff, *bytes);
            auto read = controller.execute(
                *io_qid, nvme::io::commands::Read{demo_nsid, demo_slba, nlb}, std::move(read_buf)
            );
            if (!read) {
                std::println("[ERROR]: {}", read.error().reason);
                return EXIT_FAILURE;
            }
            const std::span<const std::byte> actual{read->uva(), *bytes};
            if (!verify_read_back(expected, actual)) {
                return EXIT_FAILURE;
            }
            utils::hexdump(actual);
        }
    } catch (const std::exception& e) {
        std::println("[FATAL]: {}", e.what());
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
