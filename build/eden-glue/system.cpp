// The parts of the emulator around its graphics core that a port doesn't take from Eden, because the console itself is them: the
// "system" the core asks for everything, the game's memory, and what of the kernel the graphics services touch. Eden's own
// headers say what each must look like; what is here is the least that is true on a console that runs the game's code as its own.
//
//   Memory. A game's address IS the place: reading a block is a copy, a pointer for an address is the address. Nothing is
//   marked as cached yet (Eden protects the pages a texture was read from, to hear of the game writing them; how a port hears of
//   that is not decided: see RasterizerMarkRegionCached).
//   The kernel. One is never made. The graphics services ask it for events and to pin a game's memory while the GPU has it
//   mapped; a game's memory doesn't move here, and the events are rows of a table the port will tie to the console's own.
//
// Not final: this is what makes the core link (tools/edenlink.py). Each "later" below is work of the hookup.
#include <cstring>
#include <mutex>
#include <new>
#include <optional>
#include <vector>

#include "common/host_memory.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/device_memory.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_page_table_base.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/result.h"
#include "core/hle/service/kernel_helpers.h"
#include "core/memory.h"
#include "core/perf_stats.h"
#include "video_core/gpu.h"
#include "video_core/host1x/host1x.h"
#include "video_core/video_core.h"

// ---------------------------------------------------------------- the memory Eden would have made for a whole console
// (None is made: the game's memory is the process's own. Its "backing" begins at address 0, so that a place in it is the
// address itself; whether Eden's device memory manager can be left believing that is the hookup's first question, since it
// counts physical addresses in 33 bits and a game's heap here lies far above that.)
// (where the port says the game's heap begins: Eden counts a place in memory from its memory's beginning, in 33 bits, and a
// game's heap, a few GB long, is within that of its own beginning. Memory of the game's elsewhere is NOT: a later question.)
static u8* the_base;
extern "C" void nx2_eden_memory_base(unsigned long long base) { the_base = reinterpret_cast<u8*>(base); }
namespace Common {
class HostMemory::Impl {};
HostMemory::HostMemory(size_t backing_size_, size_t virtual_size_) : backing_size{backing_size_}, virtual_size{virtual_size_} {
    backing_base = the_base, virtual_base = the_base;
}
HostMemory::~HostMemory() = default;
}  // namespace Common

namespace Core {
DeviceMemory::DeviceMemory() : buffer{0, 0} {}
DeviceMemory::~DeviceMemory() = default;

// ---------------------------------------------------------------- the game's memory
namespace Memory {
struct Memory::Impl {};
Memory::Memory(Core::System& system_) : system{system_} {}
Memory::~Memory() = default;
u8* Memory::GetPointerSilent(Common::ProcessAddress vaddr) { return reinterpret_cast<u8*>(GetInteger(vaddr)); }
u8* Memory::GetSpan(const VAddr src_addr, const std::size_t) { return reinterpret_cast<u8*>(src_addr); }
const u8* Memory::GetSpan(const VAddr src_addr, const std::size_t) const { return reinterpret_cast<const u8*>(src_addr); }
bool Memory::ReadBlock(Common::ProcessAddress src_addr, void* dest_buffer, std::size_t size) {
    std::memcpy(dest_buffer, reinterpret_cast<const void*>(GetInteger(src_addr)), size);
    return true;
}
bool Memory::ReadBlockUnsafe(Common::ProcessAddress src_addr, void* dest_buffer, std::size_t size) {
    std::memcpy(dest_buffer, reinterpret_cast<const void*>(GetInteger(src_addr)), size);
    return true;
}
bool Memory::WriteBlock(Common::ProcessAddress dest_addr, const void* src_buffer, std::size_t size) {
    std::memcpy(reinterpret_cast<void*>(GetInteger(dest_addr)), src_buffer, size);
    return true;
}
// (later: how the port learns that a game wrote to pages the renderer has read)
void Memory::RasterizerMarkRegionCached(Common::ProcessAddress, u64, bool) {}
}  // namespace Memory

// ---------------------------------------------------------------- the system
struct System::Impl {
    explicit Impl(System& system) : memory{system}, perf_stats{0} {}
    Memory::Memory memory;
    Timing::CoreTiming timing;
    // (named in full: the system has functions of the same names as these two kinds)
    Core::DeviceMemory device_memory;
    PerfStats perf_stats;
    Core::SpeedLimiter speed_limiter;
    std::optional<Tegra::Host1x::Host1x> host1x;
    std::optional<Tegra::GPU> gpu;
    std::mutex stall;
    // (a kernel is never made: this is room for the name, and what is asked of it is answered below without it)
    alignas(16) unsigned char kernel[sizeof(Kernel::KernelCore)]{};
};
// (where the one system keeps the two things a port makes of Eden's: for nx2_eden_start, below, which isn't the system's own)
static std::optional<Tegra::Host1x::Host1x>* the_host1x;
static std::optional<Tegra::GPU>* the_gpu;
static Memory::Memory* the_memory;
System::System() : impl{std::make_unique<Impl>(*this)} { the_host1x = &impl->host1x, the_gpu = &impl->gpu, the_memory = &impl->memory; }
System::~System() { the_host1x = nullptr, the_gpu = nullptr, the_memory = nullptr; }
Memory::Memory& System::ApplicationMemory() { return impl->memory; }
const Memory::Memory& System::ApplicationMemory() const { return impl->memory; }
Timing::CoreTiming& System::CoreTiming() { return impl->timing; }
const Timing::CoreTiming& System::CoreTiming() const { return impl->timing; }
DeviceMemory& System::DeviceMemory() { return impl->device_memory; }
const DeviceMemory& System::DeviceMemory() const { return impl->device_memory; }
Tegra::GPU& System::GPU() { return *impl->gpu; }
const Tegra::GPU& System::GPU() const { return *impl->gpu; }
Tegra::Host1x::Host1x& System::Host1x() { return *impl->host1x; }
const Tegra::Host1x::Host1x& System::Host1x() const { return *impl->host1x; }
Kernel::KernelCore& System::Kernel() { return *reinterpret_cast<Kernel::KernelCore*>(impl->kernel); }
const Kernel::KernelCore& System::Kernel() const { return *reinterpret_cast<const Kernel::KernelCore*>(impl->kernel); }
PerfStats& System::GetPerfStats() { return impl->perf_stats; }
const PerfStats& System::GetPerfStats() const { return impl->perf_stats; }
SpeedLimiter& System::SpeedLimiter() { return impl->speed_limiter; }
const SpeedLimiter& System::SpeedLimiter() const { return impl->speed_limiter; }
bool System::IsPoweredOn() const { return true; }
void System::RegisterHostThread() {}
void System::SetNVDECActive(bool) {}
// (nothing is tracked as written yet: see RasterizerMarkRegionCached)
void System::GatherGPUDirtyMemory(std::function<void(PAddr, size_t)>&) {}
// (the game runs on the console's own threads: it isn't held still for the renderer, yet)
std::unique_lock<std::mutex> System::StallApplication() { return std::unique_lock<std::mutex>(impl->stall); }
void System::UnstallApplication() {}
}  // namespace Core

Core::Memory::Memory* nx2_eden_memory() { return Core::the_memory; }

// The two things a port makes of Eden's, in the system it gave: the video host, then the GPU with its renderer drawing to the
// window given. Called once, before the first of the game's graphics. False: the renderer couldn't be made (Eden's log says why).
bool nx2_eden_start(Core::System& system, Core::Frontend::EmuWindow& window) {
    if (!Core::the_host1x || !Core::the_gpu) return false;
    Core::the_host1x->emplace(system);
    VideoCore::CreateGPU(*Core::the_gpu, window, system);
    return Core::the_gpu->has_value();
}

// ---------------------------------------------------------------- of the kernel
// Events. Each of Eden's is one of the console's own, made by the port: the game's driver is handed the console's (the end
// that is waited on) and waits on it as on any other, and Eden's signal is the console's signal. Eden's event itself is
// never made as its kernel's: its address is the name these are kept under.
extern "C" {
int nx2_port_event(unsigned* written, unsigned* waited);
void nx2_port_signal(unsigned written);
void nx2_port_clear(unsigned waited);
}
namespace {
struct Pair {
    const Kernel::KEvent* event;
    unsigned written, waited;
};
std::mutex pairs_lock;
std::vector<Pair> pairs;
Pair pair_of(const Kernel::KEvent* event) {
    std::scoped_lock lock{pairs_lock};
    for (const Pair& pair : pairs)
        if (pair.event == event) return pair;
    return {};
}
}  // namespace
unsigned nx2_eden_event_handle(const Kernel::KEvent* event) { return pair_of(event).waited; }
// (the same, by the end that is waited on, which lies within the event: what a binder gives)
unsigned nx2_eden_readable_handle(const Kernel::KReadableEvent* event) {
    std::scoped_lock lock{pairs_lock};
    const u8* at = reinterpret_cast<const u8*>(event);
    for (const Pair& pair : pairs) {
        const u8* from = reinterpret_cast<const u8*>(pair.event);
        if (at >= from && at < from + sizeof(Kernel::KEvent)) return pair.waited;
    }
    return 0;
}
namespace Kernel {
Result KEvent::Signal(KernelCore&) {
    const Pair pair = pair_of(this);
    if (pair.written) nx2_port_signal(pair.written);
    return ResultSuccess;
}
Result KEvent::Clear(KernelCore&) {
    const Pair pair = pair_of(this);
    if (pair.waited) nx2_port_clear(pair.waited);
    return ResultSuccess;
}
// (a game's memory is the process's own and stays where it is while the GPU has it mapped: nothing to lock)
Result KPageTableBase::LockForMapDeviceAddressSpace(bool* out_is_io, KProcessAddress, size_t, KMemoryPermission, bool, bool) {
    if (out_is_io) *out_is_io = false;
    return ResultSuccess;
}
Result KPageTableBase::UnlockForDeviceAddressSpace(KProcessAddress, size_t) { return ResultSuccess; }
}  // namespace Kernel

// ---------------------------------------------------------------- what a service is given to make events with
namespace Service::KernelHelpers {
ServiceContext::ServiceContext(Core::System& system_, std::string) : kernel(system_.Kernel()) {}
ServiceContext::~ServiceContext() = default;
// (room for an event, never made as the kernel's: only its address is used, as the name Signal and Clear are told)
Kernel::KEvent* ServiceContext::CreateEvent(std::string&&) {
    void* room = ::operator new(sizeof(Kernel::KEvent), std::align_val_t{alignof(Kernel::KEvent)}, std::nothrow);
    if (!room) return nullptr;
    std::memset(room, 0, sizeof(Kernel::KEvent));
    Pair pair{static_cast<const Kernel::KEvent*>(room), 0, 0};
    nx2_port_event(&pair.written, &pair.waited);
    std::scoped_lock lock{pairs_lock};
    pairs.push_back(pair);
    return static_cast<Kernel::KEvent*>(room);
}
void ServiceContext::CloseEvent(Kernel::KEvent* event) { ::operator delete(static_cast<void*>(event), std::align_val_t{alignof(Kernel::KEvent)}); }
}  // namespace Service::KernelHelpers

// ---------------------------------------------------------------- a place in the game's memory, and Eden's number for it
// Eden's GPU memory manager knows memory by "physical" numbers, which it made by subtracting the beginning of one block. A game's
// memory here is the process's own, in pieces far apart, so the numbers are handed out instead (tools/edenover.py puts these
// two in the manager's place of the subtraction): the game's memory is taken in pieces of 64 MB, and each piece a part of
// the game's memory is first asked about is given the next free 64 MB of numbers. Within a piece, a number and a place go
// up together, which is all the manager needs to read across pages. 1024 pieces: 64 GB of numbers.
#include <atomic>
namespace {
constexpr unsigned PIECE_BITS = 26, PIECES = 1024, SLOTS = 4096;
constexpr unsigned long long PIECE_MASK = (1ull << PIECE_BITS) - 1;
std::atomic<unsigned long long> piece_host[PIECES];  // where in the game's memory each piece of numbers begins
std::atomic<unsigned long long> slot_key[SLOTS];     // which 64 MB of the game's memory (its number, and one), 0: none
std::atomic<unsigned> slot_piece[SLOTS];             // and which piece of numbers it was given
std::atomic<unsigned> pieces_given{1};               // (the first piece is never given: no place has the number 0)
std::mutex pieces_lock;
}  // namespace
unsigned long long nx2_eden_host_of(unsigned long long place) {
    const unsigned long long piece = place >> PIECE_BITS;
    return piece < PIECES ? piece_host[piece].load(std::memory_order_relaxed) + (place & PIECE_MASK) : 0;
}
unsigned long long nx2_eden_phys_of(unsigned long long address) {
    const unsigned long long key = (address >> PIECE_BITS) + 1;
    unsigned at = static_cast<unsigned>((key * 0x9E3779B97F4A7C15ull) >> 52) & (SLOTS - 1);
    for (unsigned tries = 0; tries < SLOTS; tries++, at = (at + 1) & (SLOTS - 1)) {
        const unsigned long long there = slot_key[at].load(std::memory_order_acquire);
        if (there == key) return (static_cast<unsigned long long>(slot_piece[at].load(std::memory_order_relaxed)) << PIECE_BITS) | (address & PIECE_MASK);
        if (!there) break;
    }
    std::scoped_lock lock{pieces_lock};
    at = static_cast<unsigned>((key * 0x9E3779B97F4A7C15ull) >> 52) & (SLOTS - 1);
    for (unsigned tries = 0; tries < SLOTS; tries++, at = (at + 1) & (SLOTS - 1)) {
        const unsigned long long there = slot_key[at].load(std::memory_order_acquire);
        if (there == key) return (static_cast<unsigned long long>(slot_piece[at].load(std::memory_order_relaxed)) << PIECE_BITS) | (address & PIECE_MASK);
        if (there) continue;
        const unsigned piece = pieces_given.load(std::memory_order_relaxed);
        if (piece >= PIECES) return 0;  // (no numbers left: 64 GB of the game's memory has been asked about)
        pieces_given.store(piece + 1, std::memory_order_relaxed);
        piece_host[piece].store((key - 1) << PIECE_BITS, std::memory_order_relaxed);
        slot_piece[at].store(piece, std::memory_order_relaxed);
        slot_key[at].store(key, std::memory_order_release);
        return (static_cast<unsigned long long>(piece) << PIECE_BITS) | (address & PIECE_MASK);
    }
    return 0;
}
// (how many pieces have been given so far: for the port's log)
unsigned nx2_eden_pieces() { return pieces_given.load(std::memory_order_relaxed) - 1; }
