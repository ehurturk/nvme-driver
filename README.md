# User Space NVMe Driver

Build and run:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build

ctest --test-dir build --output-on-failure
```

The tests use a simulated VFIO container and require no NVMe hardware.

**Warning** — Running `./build/src/nvme_driver` writes four blocks at LBA 0 of namespace 1. Use a disposable device.

Single-page DMA allocations reuse a lazily mapped pool of 32 pages by default. Pass zero as the second
`DmaHeap` constructor argument to disable pooling. Larger or over-aligned buffers and requests made
while the pool is full use dedicated mappings. The VFIO container must outlive all buffers.

Read and Write require identified namespace geometry in the controller state. Transfers can span two
NVMe pages using PRP1 and PRP2. Larger transfers need a PRP list and are rejected before submission.

This is a user space NVMe driver that supports NVMe base specification revision 2.3. The implemented driver is for memory-based NVMe devices. Message based NVMe controller is not implemented yet, though I'm not sure whether I will even add support for it :)

TODO:
- ~PCI device discovery~
- ~BAR mapping~
- ~controller reset/enable~
- ~admin queue setup~
- ~Identify Controller~
- ~Identify Namespace~
- ~Create I/O CQ/SQ~
- ~Basic read/write operations~
    - ~write + read "Hello world" at a LBA~
- ~Direct PRP1 and PRP2 transfers~
- PRP lists for transfers spanning more than two pages
- ~Polling completions~
- Implementing MSI-X Interrupts and benchmarking polling vs interrupts
- Asynchronous event notifications (AEN) implementation
- ~A good abstraction over commands / queues / command execution (admin vs io)~
    - not good yet, i will try to improve more
- Per-core queue pairs
    - one queue pair per pinned thread + NUMA cores?
    - one completion poller per core
    - benchmark with different queue depths (1, 8, 32, 128)
- Controller memory buffer support
- Maybe turn this into a Linux loadable kernel module?


Benchmarking:
- Benchmark against Linux pread/write without kernel caching
- Benchmark against SPDK

## Some Diagrams to Help With the System:

### Linux VFIO Setup in this project:

![vfio-architecture](docs/vfio-setup.drawio.svg)

### NVMe Setup in this project:

TODO