#include "dma/heap.hpp"
#include "nvme/admin/get_log_page.hpp"
#include "nvme/completion_queue.hpp"
#include "nvme/io/read.hpp"
#include "nvme/io/write.hpp"
#include "nvme/prp.hpp"
#include "nvme/request_table.hpp"
#include "nvme/submission_queue.hpp"

#include <array>
#include <cstring>
#include <source_location>
#include <span>
#include <stdexcept>
#include <system_error>

namespace {
constexpr std::size_t page = 4096;
int maps = 0;
int unmaps = 0;
bool limit_mapping = false;

void check(bool ok, std::source_location where = std::source_location::current()) {
    if (!ok) {
        throw std::runtime_error(std::format("Check failed at {}:{}", where.file_name(), where.line()));
    }
}
}  // namespace

// Substitute only the VFIO boundary when linking the static library. mmap and the DMA owners are real.
namespace vfio {
VfioContainer::VfioContainer() : dma_geometry_{DmaGeometry::from_page_sizes(page, page)} {
}

const DmaGeometry& VfioContainer::dma_geometry() const {
    return dma_geometry_;
}

std::uint64_t VfioContainer::map_dma(void*, std::size_t size, std::size_t alignment) {
    if (limit_mapping && size > page) {
        throw std::system_error(std::make_error_code(std::errc::not_enough_memory));
    }
    ++maps;
    const auto base = utils::align_up(iova_cursor_, dma_geometry_.allocation_alignment(alignment));
    iova_cursor_ = base + size;
    return base;
}

void VfioContainer::unmap_dma(std::uint64_t, std::size_t) {
    ++unmaps;
}
}  // namespace vfio

namespace {
nvme::wire::CompletionEntry completion(nvme::Cid id) {
    nvme::wire::CompletionEntry entry{};
    entry.cid = id.value;
    return entry;
}

void request_table() {
    nvme::RequestTable table{2};
    const auto first = table.acquire().value();
    const auto second = table.acquire().value();
    check(first != second && !table.acquire());
    check(table.complete(completion({0xffff})).has_value());
    check(!table.pending({2}) && !table.take({2}));

    check(!table.complete(completion(second)));
    table.cancel(second);  // A completed result still belongs to the waiter.
    check(table.complete(completion(second)).has_value());
    check(!table.take(first) && !table.acquire());
    check(table.take(second).value().cid == second.value);
    check(!table.take(second) && table.complete(completion(second)).has_value());
    check(table.acquire() == second);
    table.cancel(second);
    table.cancel(second);
    table.cancel({0xffff});
    check(table.acquire() == second && !table.acquire());
    check(!table.complete(completion(first)));
    table.abandon(first, std::nullopt);
    check(!table.pending(first) && table.acquire() == first);
}

void pooled_requests() {
    vfio::VfioContainer container;
    nvme::RequestTable table{1};
    const auto id = table.acquire().value();
    {
        dma::DmaHeap heap{container, 1};
        auto buffer = heap.alloc(512, page);
        const auto address = buffer.iova();
        check(buffer.size() == page && address % page == 0);
        buffer.uva()[0] = std::byte{42};
        table.abandon(id, std::move(buffer));
        table.cancel(id);  // A late completion still needs the buffer.
        check(!table.acquire() && !table.take(id));
        auto fallback = heap.alloc(page);
        check(fallback.iova() != address && maps == 2 && unmaps == 0);
        check(!table.complete(completion(id)));
        check(!table.pending(id) && table.acquire() == id);
        fallback = heap.alloc(1);
        check(fallback.iova() == address && fallback.uva()[0] == std::byte{});
        check(maps == 2 && unmaps == 1);

        auto large = heap.alloc(page + 1);
        auto aligned = heap.alloc(page, 2 * page);
        check(large.size() == 2 * page && aligned.iova() % (2 * page) == 0);
        table.abandon(id, std::move(fallback));
    }
    check(maps == 4 && unmaps == 3);
    check(!table.complete(completion(id)));
    check(maps == unmaps);
}

void pool_reuse() {
    vfio::VfioContainer container;
    const auto initial = maps;
    {
        dma::DmaHeap heap{container, 2};
        auto first = heap.alloc(page);
        auto second = heap.alloc(page);
        const auto address = first.iova();
        check(address != second.iova() && maps == initial + 1);
        first = std::move(second);
        auto third = heap.alloc(page);
        check(third.iova() == address && maps == initial + 1);
    }
    {
        dma::DmaHeap heap{container, 0};
        auto first = heap.alloc(1);
        auto second = heap.alloc(1);
        check(maps == initial + 3);
    }
    {
        limit_mapping = true;
        dma::DmaHeap heap{container};
        auto buffer = heap.alloc(page);
        check(buffer.size() == page && maps == initial + 4);
        limit_mapping = false;
    }
    check(maps == unmaps);
}

template<typename Queue>
void queue_depths() {
    using Entry = typename Queue::Entry;
    alignas(Entry) std::array<std::byte, 4 * sizeof(Entry)> storage{};
    dma::DmaView view{storage.data(), 0, storage.size()};
    std::uint32_t doorbell = 0;
    for (auto depth : {0u, 1u, 3u, 8u}) {
        try {
            Queue invalid{view, &doorbell, depth};
            check(false);
        } catch (const std::invalid_argument&) {
        }
    }
    Queue minimum{view, &doorbell, 2};
    check(minimum.depth() == 2 && doorbell == 0);
    check(!nvme::valid_queue_depth(2 * nvme::constants::MAX_IO_QUEUE_DEPTH));
}

void submission_queue() {
    using Entry = nvme::SubmissionQueue::Entry;
    std::array<Entry, 4> entries{};
    auto storage = std::as_writable_bytes(std::span{entries});
    std::uint32_t doorbell = 0;
    nvme::SubmissionQueue sq{{storage.data(), 0, storage.size()}, &doorbell, entries.size()};
    Entry entry{};
    entry.nsid = 1;
    check(sq.write(entry));
    entry.nsid = 2;
    check(sq.write(entry));
    check(sq.tail() == 2 && doorbell == 0 && entries[0].nsid == 1 && entries[1].nsid == 2);
    sq.commit();
    check(doorbell == 2);
    check(sq.push(entry) && sq.full() && doorbell == 3);
    check(!sq.push(entry) && sq.tail() == 3 && doorbell == 3 && entries[3].nsid == 0);
    sq.advance_head(2);
    check(!sq.full() && sq.push(entry) && sq.tail() == 0 && doorbell == 0);
    entry.nsid = 3;
    check(sq.push(entry) && entries[0].nsid == 3 && doorbell == 1 && sq.full());
}

void completion_queue() {
    using Entry = nvme::CompletionQueue::Entry;
    alignas(Entry) std::array<std::byte, 2 * sizeof(Entry)> storage{};
    std::uint32_t doorbell = 42;
    nvme::CompletionQueue cq{{storage.data(), 0, storage.size()}, &doorbell, 2};
    for (std::uint16_t cid = 0; cid < 6; ++cid) {
        const auto slot = cid % 2;
        const auto before = doorbell;
        check(!cq.poll() && cq.head() == static_cast<std::size_t>(slot) && doorbell == before);
        auto entry = completion({cid});
        entry.status.status = (cid / 2) % 2 == 0 ? 1 : 0;
        std::memcpy(storage.data() + slot * sizeof(Entry), &entry, sizeof(entry));
        check(cq.poll().value().cid == cid);
        check(cq.head() == (cid + 1u) % 2 && doorbell == cq.head());
    }
    check(!cq.poll());
}

void lba_ranges() {
    using namespace nvme;
    ControllerState state;
    state.add_namespace({1, 100, 100, 0, 512, 0});
    state.add_namespace({2, UINT64_MAX, UINT64_MAX, 0, 512, 0});
    auto validate = [&](const BlockCommand auto& command) {
        return transfer_bytes(state, command.nsid(), command.starting_lba(), command.block_count(), page);
    };
    check(validate(io::commands::Read{1, 84, 15}).value() == 2 * page);
    check(validate(io::commands::Write{1, 99, 0}).value() == 512);
    check(!validate(io::commands::Write{1, 99, 1}));
    check(!validate(io::commands::Read{1, 100, 0}));
    check(!validate(io::commands::Read{2, UINT64_MAX - 1, 1}));
    check(!validate(io::commands::Write{2, UINT64_MAX, 0}));
    check(!transfer_bytes(state, 1, 0, 0, page));
}

void direct_prps() {
    using namespace nvme;
    dma::DmaView data{nullptr, 0x10000, 3 * page};
    check(make_prps(data, page, page).value().prp2 == 0);
    check(make_prps(data, page + 1, page).value().prp2 == 0x11000);
    const auto pair = make_prps(data, 2 * page, page).value();
    check(pair.prp1 == data.iova && pair.prp2 == 0x11000);
    check(!make_prps(data, 2 * page + 1, page));
    check(!make_prps(data, 0, page) && !make_prps(data, 1, 0));
    data.iova += 4;
    check(make_prps(data, page - 4, page).value().prp2 == 0);
    check(make_prps(data, page, page).value().prp2 == 0x11000);
    check(!make_prps(data, 2 * page, page));
    data.size = page;
    check(!make_prps(data, page + 1, page));
    data.iova = UINT64_MAX - 3;
    check(!make_prps(data, 8, page));

    ControllerState state;
    state.add_namespace({1, 100, 100, 0, 512, 0});
    io::commands::Read read{1, 0, 15};
    io::commands::Write write{1, 0, 15};
    check(transfer_bytes(state, read.nsid(), read.starting_lba(), read.block_count(), page).value() == 2 * page);
    check(!transfer_bytes(state, 1, 0, 17, page) && !transfer_bytes(state, 2, 0, 1, page));
    check(read.build(1, pair).dptr.prp2 == pair.prp2 && write.build(2, pair).dptr.prp2 == pair.prp2);
    admin::commands::GetLogPage log{admin::LogPageId::Error, 2048};
    check(log.build(3, pair).dptr.prp2 == pair.prp2);
}
}  // namespace

int main() {
    request_table();
    pooled_requests();
    pool_reuse();
    queue_depths<nvme::SubmissionQueue>();
    queue_depths<nvme::CompletionQueue>();
    submission_queue();
    completion_queue();
    lba_ranges();
    direct_prps();
}
