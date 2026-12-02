// The trial link's root: what a port starts of Eden's graphics core, named so the linker keeps it and everything it reaches.
// Nothing here is run; it only says which functions are wanted. (tools/edenlink.py)
#include <optional>
#include "core/core.h"
#include "core/frontend/emu_window.h"
#include "core/hle/service/nvdrv/nvdrv.h"
#include "video_core/gpu.h"
#include "video_core/host1x/host1x.h"
#include "video_core/video_core.h"

extern "C" void nx2_eden_root(Core::System *system, Core::Frontend::EmuWindow *window) {
    static std::optional<Tegra::GPU> gpu;
    static std::optional<Tegra::Host1x::Host1x> host1x;
    static std::optional<Service::Nvidia::Module> services;
    host1x.emplace(*system);
    VideoCore::CreateGPU(gpu, *window, *system);
    services.emplace(*system);
}

// (a program must have one; a port has its own)
int main() { return 0; }
