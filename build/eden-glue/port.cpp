// Eden's graphics core, as a port uses it: started once, and then given each request a game's own graphics driver makes of the
// Switch's graphics service (nvdrv), which a Switch 2 refuses a homebrew program and which this answers in its place.
//
// The game's driver speaks to nvdrv in the system's request format (HIPC, with CMIF inside): a request is taken apart here and
// Eden's service is called for what it asks (open a device, an ioctl of one of three kinds, close, ask for an event), with the
// game's own memory as the buffers; the answer is written back in the same format. Eden's emulated kernel, which does this for
// it elsewhere, isn't used: a port has the real one.
//
// What the port gives (runtime/eden.c): its log, the console's window, real events for Eden's, and handles to be sessions.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common/logging.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/frontend/emu_window.h"
#include "core/frontend/graphics_context.h"
#include "core/hle/service/nvdrv/core/container.h"
#include "core/hle/service/nvdrv/nvdata.h"
#include "core/hle/kernel/k_readable_event.h"
#include "core/hle/service/nvdrv/nvdrv.h"
#include "core/hle/service/nvnflinger/binder.h"
#include "core/hle/service/nvnflinger/hos_binder_driver_server.h"
#include "core/hle/service/nvnflinger/parcel.h"
#include "core/hle/service/nvnflinger/surface_flinger.h"
#include "core/hle/service/vi/vi_types.h"
#include "video_core/gpu.h"
#include "video_core/renderer_base.h"

unsigned long long nx2_eden_epoch_now();  // (trail.cpp)
unsigned long long nx2_eden_list_for();
extern "C" __attribute__((weak)) void nx2_svc_stall(void);
extern "C" __attribute__((weak)) void nx2_svc_where_tick(void);  // (the port's: runtime/svc.c)
extern "C" __attribute__((weak)) void nx2_movie_counts(unsigned* counts);  // (the port's: runtime/gl2.c)
static int nx2_accurate;
extern "C" unsigned long long nx2_eden_title;  // (runtime/eden.c)
unsigned long long nx2_eden_clock();           // (trail.cpp)
extern "C" void nx2_eden_accurate_set(int on) { nx2_accurate = on; }
void nx2_eden_fps_tick();  // (overlay.cpp: a finished picture of the game's is counted for the number shown)

bool nx2_eden_start(Core::System& system, Core::Frontend::EmuWindow& window);
unsigned nx2_eden_event_handle(const Kernel::KEvent* event);
unsigned nx2_eden_readable_handle(const Kernel::KReadableEvent* event);
extern "C" {
void nx2_eden_memory_base(unsigned long long base);
void nx2_port_log(const char* text);
void* nx2_port_window(unsigned width, unsigned height);
unsigned nx2_port_session(const char* name);
int nx2_port_event(unsigned* written, unsigned* waited);
void nx2_port_signal(unsigned written);
unsigned long long nx2_port_now(void);
}

namespace {
void say(const char* format, ...) {
    char line[400];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    nx2_port_log(line);
}

class NoContext final : public Core::Frontend::GraphicsContext {};
class Screen final : public Core::Frontend::EmuWindow {
public:
    Screen(u32 width, u32 height) {
        window_info.type = Core::Frontend::WindowSystemType::Android;  // (a native window's handle: tools/edenover.py)
        window_info.render_surface = nx2_port_window(width, height);
        UpdateCurrentFramebufferLayout(width, height);
    }
    std::unique_ptr<Core::Frontend::GraphicsContext> CreateSharedContext() const override { return std::make_unique<NoContext>(); }
    bool IsShown() const override { return true; }
};

Core::System* the_system;
std::shared_ptr<Service::Nvidia::Module> services;
Service::Nvidia::NvCore::SessionId session{};

u32 rd32(const u8* p) {
    u32 v;
    std::memcpy(&v, p, 4);
    return v;
}
void wr32(u8* p, u32 v) { std::memcpy(p, &v, 4); }

// A request, taken apart: its kind, its handles, its four kinds of buffer, and where its data begins.
struct Buffer {
    u64 address = 0, size = 0;
};
struct Request {
    u32 type = 0, pid_sent = 0;
    std::vector<u32> copied, moved;
    std::vector<Buffer> x, a, b, c;
    const u8* data = nullptr;  // (after "SFCI" and its command: the request's own numbers)
    u32 command = ~0u;
    bool domain = false;
    u32 object = 0;
};
bool take_apart(const u8* m, Request& r) {
    const u32 w0 = rd32(m), w1 = rd32(m + 4);
    r.type = w0 & 0xFFFF;
    const u32 nx = w0 >> 16 & 15, na = w0 >> 20 & 15, nb = w0 >> 24 & 15, nw = w0 >> 28 & 15, words = w1 & 0x3FF, cflag = w1 >> 10 & 15;
    u32 at = 8;
    if (w1 >> 31) {
        const u32 h = rd32(m + at);
        at += 4;
        if (h & 1) r.pid_sent = 1, at += 8;
        for (u32 k = 0; k < (h >> 1 & 15); k++, at += 4) r.copied.push_back(rd32(m + at));
        for (u32 k = 0; k < (h >> 5 & 15); k++, at += 4) r.moved.push_back(rd32(m + at));
    }
    for (u32 k = 0; k < nx; k++, at += 8) {
        const u32 a0 = rd32(m + at), a1 = rd32(m + at + 4);
        r.x.push_back({a1 | u64{a0 >> 12 & 15} << 32 | u64{a0 >> 6 & 7} << 36, a0 >> 16});
    }
    for (u32 k = 0; k < na + nb; k++, at += 12) {
        const u32 size_lo = rd32(m + at), addr_lo = rd32(m + at + 4), hi = rd32(m + at + 8);
        const Buffer one{addr_lo | u64{hi >> 28 & 15} << 32 | u64{hi >> 2 & 7} << 36, size_lo | u64{hi >> 24 & 15} << 32};
        (k < na ? r.a : r.b).push_back(one);
    }
    at += nw * 12;
    const u32 raw = (at + 15) & ~15u;
    if (raw + 16 > 0x100) return false;
    // (the buffers the answer may be written into by address: listed after the data)
    if (cflag >= 2) {
        const u32 list = at + words * 4, count = cflag == 2 ? 1 : cflag - 2;
        for (u32 k = 0; k < count && list + k * 8 + 8 <= 0x100; k++) {
            const u32 c0 = rd32(m + list + k * 8), c1 = rd32(m + list + k * 8 + 4);
            r.c.push_back({c0 | u64{c1 & 0xFFFF} << 32, c1 >> 16});
        }
    }
    const u8* d = m + raw;
    if (rd32(d) != 0x49434653 /* SFCI */ && rd32(d + 16) == 0x49434653 && raw + 32 <= 0x100) {  // (a request to an object of a domain)
        r.domain = true, r.object = rd32(d + 4);
        d += 16;
    }
    if (rd32(d) != 0x49434653 && d[0] == 2 && (r.type == 4 || r.type == 6)) {  // (an object of a domain is closed: no command)
        r.domain = true, r.object = rd32(d + 4);
        return true;
    }
    if (rd32(d) != 0x49434653) return r.type == 2;  // (a session being closed has no command)
    r.command = rd32(d + 8);
    r.data = d + 16;
    return true;
}

// The answer, written over the request: a result, the answer's own words, at most one handle (copied, or moved to the game),
// and how much was written into a buffer given by address (so the game is told where and how long).
struct Answer {
    u32 result = 0;
    std::vector<u32> words;
    u32 copied = 0, moved = 0;
    u32 object = 0;  // (an object of the domain the request came in, handed out)
    Buffer written{};
    bool has_written = false;
};
void put_together(u8* m, const Request& r, const Answer& a) {
    std::memset(m, 0, 0x100);
    u32 at = 8;
    const bool handles = a.copied || a.moved;
    if (handles) {
        wr32(m + at, (a.copied ? 1u << 1 : 0) | (a.moved ? 1u << 5 : 0));
        at += 4;
        if (a.copied) wr32(m + at, a.copied), at += 4;
        if (a.moved) wr32(m + at, a.moved), at += 4;
    }
    if (a.has_written) {
        wr32(m + at, static_cast<u32>(a.written.address >> 32 & 15) << 12 | static_cast<u32>(a.written.address >> 36 & 7) << 6 | static_cast<u32>(a.written.size) << 16);
        wr32(m + at + 4, static_cast<u32>(a.written.address));
        at += 8;
    }
    const u32 raw = (at + 15) & ~15u;
    u8* d = m + raw;
    if (r.domain) wr32(d, a.object ? 1 : 0), d += 16;  // (a domain's answer has a header of its own first: how many objects it hands out)
    wr32(d, 0x4F434653 /* SFCO */), wr32(d + 8, a.result);
    d += 16;
    for (const u32 word : a.words) wr32(d, word), d += 4;
    if (r.domain && a.object) wr32(d, a.object), d += 4;
    const u32 words = static_cast<u32>((d - (m + at) + 3) / 4);
    wr32(m, (a.has_written ? 1u << 16 : 0));
    wr32(m + 4, words | (handles ? 1u << 31 : 0));
}

// (a request's input: its first buffer sent, of either kind; and where its output is to go)
std::vector<u8> input_of(const Request& r, size_t which) {
    Buffer from{};
    if (which < r.a.size() && r.a[which].size) from = r.a[which];
    else if (which < r.x.size()) from = r.x[which];
    std::vector<u8> bytes(from.size);
    if (from.size && from.address) std::memcpy(bytes.data(), reinterpret_cast<const void*>(from.address), from.size);
    return bytes;
}
Buffer output_of(const Request& r, size_t which, bool* by_address) {
    *by_address = false;
    if (which < r.b.size() && r.b[which].size) return r.b[which];
    if (which < r.c.size()) {
        *by_address = true;
        return r.c[which];
    }
    return {};
}

u32 said_requests;
// (a buffer's first words, for the log: what a request was given, and what it was answered with)
void say_words(const char* what, const std::vector<u8>& bytes) {
    char line[160];
    int at = 0;
    for (size_t k = 0; k + 4 <= bytes.size() && k < 48; k += 4) at += std::snprintf(line + at, sizeof line - at, " %x", rd32(bytes.data() + k));
    line[at] = 0;
    say("    %s:%s", what, line);
}

// ---------------------------------------------------------------- the display
// What a game's window is behind: a queue of pictures (Eden's, the one an Android window has), which the game's driver fills
// through the display service's "relay" (a binder: requests in parcels), and from which Eden's compositor takes the newest
// sixty times a second and has the GPU show it. One display, one layer: a game has one window.
//
// Three services are answered here, as the SDK's nn::vi asks them (their commands' numbers are the system's):
//   vi:u, vi:s, vi:m   the way in: each hands out the display service
//   the display service: the display and its size, the layer and the window's own data, the refresh event, and the relay
//   the relay: a parcel to a binder (the queue's producer end), and that binder's event
// A service an object of which is handed out is a session of the port's own, named for what it is ("vi:disp", "vi:relay",
// "vi:other"), or an object of a domain where the game made its session one.
std::optional<Service::Nvnflinger::HosBinderDriverServer> binders;
std::optional<Service::Nvnflinger::SurfaceFlinger> flinger;
std::mutex display_lock;
s32 queue_consumer = -1, queue_producer = -1;
unsigned refresh_written, refresh_waited;
std::atomic<u32> pictures_queued, parcels_seen;  // (what the game handed over since the count was last said)
constexpr u64 THE_DISPLAY = 1, THE_LAYER = 1;

void refresh_loop() {
    // (How fast: said every five seconds, as the screen's refreshes and the game's pictures in that time. A game ran at
    // several times its speed, and nothing in the log said how many pictures it made; 2026-11-27.)
    unsigned long long counted_from = nx2_port_now();
    u32 refreshes = 0, said = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::microseconds(16667));
        refreshes++;
        const unsigned long long now = nx2_port_now();
        if (now - counted_from >= 5000000000ull) {
            const u32 queued = pictures_queued.exchange(0), parcels = parcels_seen.exchange(0);
            if (nx2_svc_where_tick) nx2_svc_where_tick();
            if (said++ < 40)
                say("the display, in %u ms: %u refreshes, %u pictures queued by the game (%u parcels in all)", static_cast<u32>((now - counted_from) / 1000000), refreshes,
                    queued, parcels);
            {  // (no picture in five seconds, after there were some: what stands still; build/add_stall.py)
                static unsigned long long lists_before;
                static u32 stalls;
                static bool had;
                const unsigned long long lists = nx2_eden_epoch_now();
                if (queued) had = true;
                if (!queued && had && stalls++ < 12) {
                    unsigned counts[8] = {};
                    if (nx2_movie_counts) nx2_movie_counts(counts);
                    say("[stall] no picture in five seconds: Eden was handed %llu command lists in that time and is %s (for %llu ms); the video decoder was asked: data sent %u, "
                        "no room for data %u, pictures given %u, none ready %u, the game holds all four %u, pictures copied %u, let go %u; %u wait there now",
                        lists - lists_before, nx2_eden_list_for() ? "inside one now" : "in none", nx2_eden_list_for(), counts[0], counts[1], counts[2], counts[3], counts[4],
                        counts[5], counts[6], counts[7]);
                    if (nx2_svc_stall) nx2_svc_stall();
                }
                lists_before = lists;
            }
            refreshes = 0, counted_from = now;
        }
        {
            std::scoped_lock lock{display_lock};
            s32 interval = 1;
            f32 scale = 1.0f;
            if (flinger) flinger->ComposeDisplay(&interval, &scale, THE_DISPLAY);
        }
        if (refresh_written) nx2_port_signal(refresh_written);
    }
}
void display_start(Core::System& system) {
    binders.emplace();
    flinger.emplace(system, *binders);
    flinger->AddDisplay(THE_DISPLAY);
    nx2_port_event(&refresh_written, &refresh_waited);
    // (Kept, never joined and never let go of: the console's thread library has no way to detach a thread. Detached, the call
    // failed, and the thread's object, still holding a running thread as it was thrown away, ended the program: C++'s rule.
    // Eden's start stopped so, right after the GPU's thread; log, 2026-11-27.)
    static std::thread* refresh = new std::thread(refresh_loop);
    (void)refresh;
}
// (the layer, made when the game first opens or makes one: its queue, and the queue's two ends as binders)
s32 layer_producer() {
    std::scoped_lock lock{display_lock};
    if (queue_producer < 0) {
        flinger->CreateBufferQueue(&queue_consumer, &queue_producer);
        flinger->CreateLayer(queue_consumer);
        flinger->AddLayerToDisplayStack(THE_DISPLAY, queue_consumer);
        say("the display: a layer is made (the queue's ends are binders %d and %d)", queue_consumer, queue_producer);
    }
    return queue_producer;
}
// (the window's own data, as the display service hands it to a game: which binder its queue is, in a parcel)
u32 window_data(const Buffer& to) {
    Service::android::OutputParcel parcel;
    parcel.WriteInterface(Service::VI::NativeWindow{layer_producer()});
    const std::span<u8> bytes = parcel.Serialize();
    const size_t n = bytes.size() < to.size ? bytes.size() : static_cast<size_t>(to.size);
    if (to.address && n) std::memcpy(reinterpret_cast<void*>(to.address), bytes.data(), n);
    return static_cast<u32>(bytes.size());
}

// The kind of thing a request is made of: the session's name, or, in a domain, what that object of it was handed out as.
struct Thing {
    u32 handle, object;
    char kind[12];
};
std::vector<Thing> things;
const char* kind_of(const char* name, u32 handle, const Request& r) {
    if (!r.domain) return name;
    for (const Thing& thing : things)
        if (thing.handle == handle && thing.object == r.object) return thing.kind;
    return r.object == 1 ? name : "?";
}
// (an object of a service handed to the game: a session of its own, or an object of the domain the request came in)
void hand_out(const char* kind, u32 handle, const Request& r, Answer& a) {
    if (!r.domain) {
        a.moved = nx2_port_session(kind);
        return;
    }
    u32 next = 2;
    for (const Thing& thing : things)
        if (thing.handle == handle && thing.object >= next) next = thing.object + 1;
    Thing thing{handle, next, {}};
    std::snprintf(thing.kind, sizeof thing.kind, "%s", kind);
    things.push_back(thing);
    a.object = next;
}

// A request to one of the display's services. True: it was one of them.
bool display_request(const char* kind, u32 handle, const Request& r, Answer& a, bool telling) {
    const u32 w0 = r.data ? rd32(r.data) : 0, w1 = r.data ? rd32(r.data + 4) : 0, w2 = r.data ? rd32(r.data + 8) : 0;
    if (!std::strcmp(kind, "vi:u") || !std::strcmp(kind, "vi:s") || !std::strcmp(kind, "vi:m")) {
        if (telling) said_requests++, say("%s: the display service is asked for (command %u)", kind, r.command);
        hand_out("vi:disp", handle, r, a);
        return true;
    }
    if (!std::strcmp(kind, "vi:disp")) {
        bool by_address = false;
        switch (r.command) {
        case 100:  // GetRelayService
        case 103:  // GetIndirectDisplayTransactionService
            hand_out("vi:relay", handle, r, a);
            break;
        case 101:  // GetSystemDisplayService
        case 102:  // GetManagerDisplayService
            hand_out("vi:other", handle, r, a);
            break;
        case 1000: {  // ListDisplays: one, "Default", of the picture's size
            const Buffer to = output_of(r, 0, &by_address);
            u8 info[0x60] = {};
            std::memcpy(info, "Default", 7);
            info[0x40] = 1;
            const u64 layers = 1, width = 1280, height = 720;
            std::memcpy(info + 0x48, &layers, 8), std::memcpy(info + 0x50, &width, 8), std::memcpy(info + 0x58, &height, 8);
            if (to.address && to.size >= sizeof info) std::memcpy(reinterpret_cast<void*>(to.address), info, sizeof info);
            if (by_address) a.written = {to.address, sizeof info}, a.has_written = true;
            a.words = {1, 0};
            break;
        }
        case 1010:  // OpenDisplay
        case 1011:  // OpenDefaultDisplay
            a.words = {static_cast<u32>(THE_DISPLAY), 0};
            break;
        case 1102:  // GetDisplayResolution
            a.words = {1280, 0, 720, 0};
            break;
        case 2020: {  // OpenLayer: the window's data, for a layer the applet side made
            const Buffer to = output_of(r, 0, &by_address);
            const u32 size = window_data(to);
            if (by_address) a.written = {to.address, size}, a.has_written = true;
            a.words = {size, 0};
            break;
        }
        case 2030: {  // CreateStrayLayer: a layer of the service's own making, and its window's data
            const Buffer to = output_of(r, 0, &by_address);
            const u32 size = window_data(to);
            if (by_address) a.written = {to.address, size}, a.has_written = true;
            a.words = {static_cast<u32>(THE_LAYER), 0, size, 0};
            break;
        }
        case 2102: {  // ConvertScalingMode: the SDK's name for a way of scaling, as the system's
            static const u32 as[5] = {3, 0, 1, 2, 4};
            a.words = {w0 < 5 ? as[w0] : 1, 0};
            break;
        }
        case 5202:  // GetDisplayVsyncEvent
            a.copied = refresh_waited;
            break;
        default:  // (closing a display or a layer, how a layer is scaled, and the like: taken as done)
            break;
        }
        if (telling)
            said_requests++, say("vi:disp: command %u (%x, %x, %x): answered with %u words%s", r.command, w0, w1, w2, static_cast<u32>(a.words.size()),
                                 a.moved || a.object ? ", and an object" : a.copied ? ", and a handle" : "");
        return true;
    }
    if (!std::strcmp(kind, "vi:relay")) {
        switch (r.command) {
        case 0:    // TransactParcel(binder, code, flags)
        case 3: {  // TransactParcelAuto
            const std::vector<u8> in = input_of(r, 0);
            bool by_address = false;
            const Buffer to = output_of(r, 0, &by_address);
            std::vector<u8> out(to.size);
            const auto binder = binders->TryGetBinder(static_cast<s32>(w0));
            if (binder) binder->Transact(w1, in, out, w2);
            parcels_seen++;
            if (w1 == 7) pictures_queued++, nx2_eden_fps_tick();  // (QueueBuffer: a finished picture)
            if (to.address && !out.empty()) std::memcpy(reinterpret_cast<void*>(to.address), out.data(), out.size());
            if (by_address) a.written = to, a.has_written = true;
            if (telling)
                said_requests++, say("vi:relay: a parcel to binder %d, code %u (%u bytes in, %u out)%s", static_cast<s32>(w0), w1, static_cast<u32>(in.size()),
                                     static_cast<u32>(out.size()), binder ? "" : ": NO such binder");
            break;
        }
        case 1:  // AdjustRefcount
            break;
        case 2: {  // GetNativeHandle(binder, which): the binder's event
            const auto binder = binders->TryGetBinder(static_cast<s32>(w0));
            const Kernel::KReadableEvent* event = binder ? binder->GetNativeHandle(w1) : nullptr;
            a.copied = event ? nx2_eden_readable_handle(event) : 0;
            if (telling) said_requests++, say("vi:relay: the event of binder %d (kind %u): handle %x", static_cast<s32>(w0), w1, a.copied);
            break;
        }
        default:
            if (telling) said_requests++, say("vi:relay: command %u isn't one this answers: told it went well", r.command);
            break;
        }
        return true;
    }
    if (!std::strcmp(kind, "vi:other")) {
        if (telling) said_requests++, say("vi:other: command %u (%x, %x): told it went well", r.command, w0, w1);
        return true;
    }
    return false;
}

}  // namespace

// (the graphics service, for Eden's compositor: tools/edenover.py puts this where it asked Eden's own list of services)
std::shared_ptr<Service::Nvidia::Module> nx2_eden_module() { return services; }

// Started once. 0: Eden's renderer is up and its graphics service is made. heap: where the game's heap begins, which Eden is
// told is where the console's memory begins (it counts a place in memory from there, in 33 bits: a game's heap is within that).
extern "C" int nx2_eden_boot(unsigned long long heap) {
    try {
        Common::Log::Initialize();
        Common::Log::SetColorConsoleBackendEnabled(true);
        Common::Log::Start();
        Settings::values.renderer_backend.SetValue(Settings::RendererBackend::Vulkan);
        Settings::values.use_asynchronous_gpu_emulation.SetValue(true);
        Settings::values.memory_layout_mode.SetValue(Settings::MemoryLayout::Memory_8Gb);
        // (What Eden says on Android, whose GPUs and drivers are the nearest to a Switch 2's (Mesa's, on a phone's GPU), in
        // place of a PC's: no extended dynamic state and no vertex input said at each draw, which a young driver is the
        // likeliest to get wrong; and no flushing on the GPU's reads of memory written, which rests on hearing of the CPU's
        // writes by faults, which a port doesn't. A game's first screen with text faulted the GPU three times over with a
        // PC's; eden-stderr.txt, 2026-11-27.)
        Settings::values.dyna_state.SetValue(Settings::ExtendedDynamicState::Disabled);
        Settings::values.vertex_input_dynamic_state.SetValue(false);
        Settings::values.use_reactive_flushing.SetValue(false);
        // (Eden's own setting for speed: at High every fence a game asks for waits for the GPU's work; build/fix_speed2.py)
        Settings::values.gpu_accuracy.SetValue(nx2_accurate ? Settings::GpuAccuracy::High : Settings::GpuAccuracy::Low);  // (<folder>/accurate: High)
        Settings::UpdateGPUAccuracy();
        Settings::values.dump_guest_shaders = false;  // (was true, for the trail: each shader built was written to the card as a game played; build/fix_speed3.py)
        //  // (each shader Eden builds, to <folder>/eden-data/.local/share/eden/dump: trail.cpp)
        // (A draw that reads the depth it is drawn against ended the pass it was in, each of them, 257 times a picture. The console's GPU does no such
        // thing: a game that needs it asks for it, which Eden does as well, and this game does 88 times a picture; build/patch_264.py)
        // (put back: 260 ran without the GPU being lost, and 261 to 265, with this and the barrier after a draw's uploads left out, didn't)
        Settings::values.barrier_feedback_loops.SetValue(true);
        nx2_eden_memory_base(heap);
        static Core::System system;
        the_system = &system;
        static Screen screen(1280, 720);
        say("the system and the window are made; the game's heap begins at %llx", heap);
        if (!nx2_eden_start(system, screen)) {
            say("Eden could NOT make its renderer");
            return 1;
        }
        say("the renderer is up: %s", system.GPU().Renderer().GetDeviceVendor().c_str());
        // (What Eden has built of the game's shaders in the runs before: built again, or taken from the driver's own file, before the game
        // is let go on. Each run built all of them as they were first drawn with, 2700 of them, and stood still for it; build/patch_259.py)
        if (nx2_eden_title == 0x0100f2c0115b6000ull) {
            const unsigned long long since = nx2_eden_clock();
            static std::atomic<size_t> total;
            say("the shaders kept from the runs before are made ready");
            system.GPU().Renderer().ReadRasterizer()->LoadDiskResources(nx2_eden_title, std::stop_token{}, [](VideoCore::LoadCallbackStage, size_t done, size_t of) {
                total = of;
                if (of && (done % 500 == 0 || done == of)) say("  %u of %u pipelines", static_cast<unsigned>(done), static_cast<unsigned>(of));
            });
            say("%u pipelines kept from the runs before, ready after %llu ms", static_cast<unsigned>(total.load()), (nx2_eden_clock() - since) / 1000000);
        }
        system.GPU().Start();
        say("the GPU's thread is started");
        services = std::make_shared<Service::Nvidia::Module>(system);
        session = services->GetContainer().OpenSession(nullptr);
        display_start(system);
        say("the graphics service is made, and a session for the game opened");
        return 0;
    } catch (const std::exception& error) {
        say("Eden's start was STOPPED by an exception: %s", error.what());
    } catch (...) {
        say("Eden's start was STOPPED by an exception of no known kind");
    }
    return 2;
}

// A request to a session of nvdrv's, in the message buffer m: answered there. 1: answered; 0: not one this knows (left as it was).
extern "C" int nx2_eden_request(const char* name, unsigned handle, unsigned char* m) {
    if (!services) return 0;
    Request r;
    if (!take_apart(m, r)) {
        say("a request to %s couldn't be taken apart (its first words %x %x)", name, rd32(m), rd32(m + 4));
        return 0;
    }
    Answer a;
    const bool telling = said_requests < 1500;
    // (said before it is done as well: a request Eden doesn't come back from is then the last one named. A run ended after a
    // request that went well, with no word of the one after; log, 2026-11-27.)
    if (telling && r.type != 2 && r.data)
        say("%s: asked: command %u (%x, %x), buffers %u sent, %u to fill, %u by address, %u for answers", name, r.command, rd32(r.data), rd32(r.data + 4),
            static_cast<u32>(r.a.size()), static_cast<u32>(r.b.size()), static_cast<u32>(r.x.size()), static_cast<u32>(r.c.size()));
    try {
        if (r.type == 2) {  // (the session is closed: nothing to answer with)
            put_together(m, r, a);
            return 1;
        }
        if (r.type == 5 || r.type == 7) {  // to the session itself, not the service
            if (r.command == 0) {  // made a domain: the service is its object 1
                a.words = {1};
            } else if (r.command == 2 || r.command == 4) {  // another session of the same
                a.moved = nx2_port_session(name);
            } else if (r.command == 3) {  // how large a buffer may be sent by address
                a.words = {0x8000};
            }
            if (telling) said_requests++, say("%s: a request to the session itself, %u", name, r.command);
            put_together(m, r, a);
            return 1;
        }
        if (r.domain && !r.data) {  // (an object of a domain is closed)
            put_together(m, r, a);
            return 1;
        }
        const char* kind = kind_of(name, handle, r);
        if (!std::strncmp(kind, "vi:", 3)) {
            display_request(kind, handle, r, a, telling);
            put_together(m, r, a);
            return 1;
        }
        using Service::Nvidia::NvResult;
        NvResult result = NvResult::Success;
        const u32 fd = rd32(r.data), second = rd32(r.data + 4);
        switch (r.command) {
        case 0: {  // Open: a device, by its path
            const std::vector<u8> path = input_of(r, 0);
            const std::string device(reinterpret_cast<const char*>(path.data()), strnlen(reinterpret_cast<const char*>(path.data()), path.size()));
            const Service::Nvidia::DeviceFD opened = services->Open(device, session);
            if (telling) said_requests++, say("%s: open %s: %d", name, device.c_str(), static_cast<int>(opened));
            a.words = {static_cast<u32>(opened), static_cast<u32>(opened >= 0 ? NvResult::Success : NvResult::NotImplemented)};
            break;
        }
        case 1:     // Ioctl
        case 11:    // Ioctl2: with a second buffer sent
        case 12: {  // Ioctl3: with a second buffer to be filled
            const Service::Nvidia::Ioctl ioctl{.raw = second};
            const std::vector<u8> in = input_of(r, 0);
            bool by_address = false, by_address2 = false;
            const Buffer to = output_of(r, 0, &by_address);
            std::vector<u8> out(to.size);
            if (r.command == 1) {
                result = services->Ioctl1(fd, ioctl, in, out);
            } else if (r.command == 11) {
                const std::vector<u8> in2 = input_of(r, 1);
                result = services->Ioctl2(fd, ioctl, in, in2, out);
            } else {
                const Buffer to2 = output_of(r, 1, &by_address2);
                std::vector<u8> out2(to2.size);
                result = services->Ioctl3(fd, ioctl, in, out, out2);
                if (to2.address && !out2.empty()) std::memcpy(reinterpret_cast<void*>(to2.address), out2.data(), out2.size());
            }
            if (to.address && !out.empty()) std::memcpy(reinterpret_cast<void*>(to.address), out.data(), out.size());
            if (by_address) a.written = to, a.has_written = true;
            if (telling) say_words("given", in), say_words("answered", out);
            if (telling)
                said_requests++, say("%s: ioctl %x of device %u (kind %u; %u bytes in, %u out): %x", name, second, fd, r.command, static_cast<u32>(in.size()),
                                     static_cast<u32>(out.size()), static_cast<u32>(result));
            a.words = {static_cast<u32>(result)};
            break;
        }
        case 2:  // Close
            result = services->Close(fd);
            if (telling) said_requests++, say("%s: close device %u: %x", name, fd, static_cast<u32>(result));
            a.words = {static_cast<u32>(result)};
            break;
        case 3:  // Initialize (with memory of the game's for the service's own use, which this has no need of)
        case 8:  // SetAruid: which program the session is
            if (telling) said_requests++, say("%s: %s", name, r.command == 3 ? "initialize" : "the program names itself");
            a.words = {0};
            break;
        case 4: {  // QueryEvent: an event of a device's, to wait on
            Kernel::KEvent* event = nullptr;
            result = services->QueryEvent(fd, second, event);
            const u32 handle = result == NvResult::Success && event ? nx2_eden_event_handle(event) : 0;
            if (telling) said_requests++, say("%s: event %x of device %u: %x (handle %x)", name, second, fd, static_cast<u32>(result), handle);
            if (handle) a.copied = handle;
            else if (result == NvResult::Success) result = NvResult::BadParameter;
            a.words = {static_cast<u32>(result)};
            break;
        }
        case 6:  // GetStatus
            a.words = {0};
            break;
        case 9:   // DumpGraphicsMemoryInfo
        case 13:  // SetGraphicsFirmwareMemoryMarginEnabled
            break;
        default:
            if (telling) said_requests++, say("%s: command %u isn't one this answers: told it went well", name, r.command);
            a.words = {0};
            break;
        }
    } catch (const std::exception& error) {
        say("%s: command %u was STOPPED by an exception: %s", name, r.command, error.what());
        a.words = {static_cast<u32>(Service::Nvidia::NvResult::NotImplemented)};
    }
    put_together(m, r, a);
    return 1;
}
