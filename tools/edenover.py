"""The few files of Eden's that a console port needs changed, made as copies with the change in: build/eden-over/<the file's path
under src>. Eden's own tree (../eden-nx2) is left as it is; tools/edencore.py compiles a copy here in place of the original.

What is changed, and why:
  video_core/vulkan_common/vulkan_surface.cpp, vulkan_instance.cpp
      Eden makes its Vulkan surface for Windows, macOS, Android, Haiku, X11 and Wayland. A Switch's is VK_NN_vi_surface, from
      the window the system gives a program (an NWindow). Said as Eden's "Android" kind of window, whose meaning is the same (a
      native window's handle, nothing else), so that no header every file includes has to change.

    python tools/edenover.py
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT.parent / "eden-nx2" / "src"
OVER = ROOT / "build" / "eden-over"

SURFACE = """#elif defined(__SWITCH__)
    // (nx2: a Switch's surface, of the window the system gave the program; said as the "Android" kind: tools/edenover.py)
    if (window_info.type == Core::Frontend::WindowSystemType::Android) {
        const VkViSurfaceCreateInfoNN vi_ci{VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, nullptr, 0, window_info.render_surface};
        const auto vkCreateViSurfaceNN = reinterpret_cast<PFN_vkCreateViSurfaceNN>(
            dld.vkGetInstanceProcAddr(*instance, "vkCreateViSurfaceNN"));
        if (!vkCreateViSurfaceNN || vkCreateViSurfaceNN(*instance, &vi_ci, nullptr, &unsafe_surface) != VK_SUCCESS) {
            LOG_ERROR(Render_Vulkan, "Failed to initialize the Switch's surface");
            throw vk::Exception(VK_ERROR_INITIALIZATION_FAILED);
        }
    }
#elif defined(__HAIKU__)"""

INSTANCE = """#elif defined(__SWITCH__)
    // (nx2: a Switch's surface extension; said as the "Android" kind of window: tools/edenover.py)
    case Core::Frontend::WindowSystemType::Android:
        extensions.push_back("VK_NN_vi_surface");
        break;
#elif defined(__HAIKU__)"""

# (the file, then each change: what is there once, and what is put in its place)
CHANGES = {
    # (the console's C++ threads all have the lowest priority there is and no core of their own, and pthread_setschedparam does nothing:
    # those that draw are given theirs when they name themselves: build/eden-glue/places.cpp)
    "common/thread.cpp": [
        ("void SetCurrentThreadName(const char* name) {\n", "} // namespace Common\nvoid nx2_thread_place(const char* name);\nnamespace Common {\nvoid SetCurrentThreadName(const char* name) {\n    nx2_thread_place(name);\n"),
    ],
    "video_core/vulkan_common/vulkan_surface.cpp": [
        ("#elif defined(__HAIKU__)", SURFACE),
        ("namespace Vulkan {", "#ifdef __SWITCH__\n#include <vulkan/vulkan_vi.h>  // (nx2)\n#endif\n\nnamespace Vulkan {"),
    ],
    "video_core/vulkan_common/vulkan_instance.cpp": [
        ("#elif defined(__HAIKU__)", INSTANCE),
    ],
    # (A session of the graphics service is opened for an emulated process, whose memory Eden asks it for and whose heap it
    # maps ahead. A port has no emulated process: the game's memory is the one the port's stand-in gives (build/eden-glue), and
    # nothing is mapped ahead.)
    # (Eden counts a place in the console's memory from the beginning of one block of its own, by subtracting; and has room
    # for 8 GB of such places. A game's memory here is the process's own, in pieces hundreds of GB apart (its heap, and what
    # it maps elsewhere: a game's driver registered memory 370 GB below its heap, and the run ended; log, 2026-11-27). So a
    # place is looked up instead (build/eden-glue/system.cpp keeps which piece of the game's memory is which of Eden's), and
    # there is room for 64 GB of them.)
    "core/device_memory_manager.h": [
        ("        return reinterpret_cast<T*>(physical_base + addr);", "        return reinterpret_cast<T*>(nx2_eden_host_of(addr));  // (nx2)", 2),
        ("        return static_cast<PAddr>(reinterpret_cast<uintptr_t>(ptr) - physical_base);",
         "        return static_cast<PAddr>(nx2_eden_phys_of(reinterpret_cast<uintptr_t>(ptr)));  // (nx2)"),
        ("    static constexpr size_t physical_min_bits = 32;", "    static constexpr size_t physical_min_bits = 36;  // (nx2: 64 GB of places)"),
        ("    static constexpr size_t physical_max_bits = 33;", "    static constexpr size_t physical_max_bits = 36;  // (nx2)"),
        ("namespace Core {", "// (nx2: a place in the game's memory and Eden's number for it, each from the other: build/eden-glue/system.cpp)\nunsigned long long nx2_eden_host_of(unsigned long long place);\nunsigned long long nx2_eden_phys_of(unsigned long long address);\n\nnamespace Core {"),
    ],
    # (Eden's compositor finds the graphics service in the emulator's list of services, which a port hasn't: the port's own
    # one is given, build/eden-glue/port.cpp.)
    "core/hle/service/nvnflinger/surface_flinger.cpp": [
        ("    nvdrv = m_system.ServiceManager().GetService<Nvidia::NVDRV>(" + chr(34) + "nvdrv:s" + chr(34) + ", true)->GetModule();",
         "    nvdrv = nx2_eden_module();  // (nx2)"),
        ("namespace Service::Nvnflinger {", "std::shared_ptr<Service::Nvidia::Module> nx2_eden_module();  // (nx2)" + chr(10) + chr(10) + "namespace Service::Nvnflinger {"),
    ],
    # (The GPU channel asks the emulated process which program it is, for per-game workarounds. There is no emulated process:
    # asked, the driver's request for its channel's queue ended the run in a fault; log, 2026-11-27. No program is named.)
    # (A shader may read a buffer the game has bound nothing to. Vulkan lets "nothing" be bound where the driver says it can
    # (reads then give zeros), and Eden does so where it is said; where it isn't, Eden binds a small buffer of zeros of its
    # own. The console's driver says it can, and the GPU then reads nowhere and gives up its work: "completion join failed",
    # channel error 0xd, at a game's first screen with text; eden-stderr.txt, 2026-11-27. The port's own renderer met the
    # same thing with the same game's text and bound an empty buffer. So Eden is told the driver can't.)
    "video_core/vulkan_common/vulkan_device.h": [
        ("        return features.robustness2.nullDescriptor;", "        return false;  // (nx2: the console's GPU faults on a read of nothing)"),
    ],
    # (The buffer of zeros Eden binds where a game has bound none is 4 bytes, and not said to be for a shader's blocks. A shader
    # reads such a block wherever its own numbers take it; the port's own renderer found this GPU gives up on a read past so
    # small a buffer whatever the driver promises, and bound 64 KB of zeros. With "nothing" no longer bound and the 4 bytes
    # in its place, the same game's first screen with text still ended in the same fault; eden-stderr.txt, 2026-11-27.)
    "video_core/renderer_vulkan/vk_buffer_cache.cpp": [
        # (what is done between the passes is noted by the GPU as well, before and after: build/eden-glue/gputime.cpp)
        ("        cmdbuf.CopyBuffer(src_buffer, dst_buffer, vk_copies);\n        if (barrier) {", "        nx2_gpu_mark(*cmdbuf, 1);\n        cmdbuf.CopyBuffer(src_buffer, dst_buffer, vk_copies);\n        nx2_gpu_mark(*cmdbuf, 2);\n        if (barrier) {"),
        ("        cmdbuf.FillBuffer(dest_buffer, offset, size, value);\n", "        nx2_gpu_mark(*cmdbuf, 3);\n        cmdbuf.FillBuffer(dest_buffer, offset, size, value);\n        nx2_gpu_mark(*cmdbuf, 4);\n"),
        ("namespace Vulkan {", "void nx2_gpu_mark(VkCommandBuffer commands, unsigned long long what);\n\nnamespace Vulkan {"),
        # (what is copied from any buffer written by the CPU can be put before, not only from the one it mostly is)
        ("        .size = 4,", "        .size = 0x10000,  // (nx2: 64 KB of zeros)"),
        ("VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,",
         "VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,  // (nx2)"),
    ],
    # (The order of a picture's colors on the screen. Eden says the Switch's order, red first, where it is built for Android,
    # "ordered the same as Switch", and blue first everywhere else. A port is on the Switch itself: with blue first, a game's
    # blue screen came out orange, every color with its red and blue changed about; a Switch 2, 2026-11-27.)
    # (A block a game has bound nothing to has a size of nothing, and Eden binds its buffer of zeros there with that size: a
    # range of 0 bytes, which Vulkan doesn't allow, and which leaves a shader that reads the block reading outside it. Where
    # Eden binds "nothing" it says "the whole of it"; the same is said here for its buffer of zeros. The third thing tried for
    # the fault at a game's first screen with text; eden-stderr.txt, 2026-11-27.)
    "video_core/renderer_vulkan/vk_buffer_cache.h": [
        ("            guest_descriptor_queue.AddBuffer(handle, buffer.DeviceAddress(), offset, size);",
         "            if (size == 0) guest_descriptor_queue.AddBuffer(handle, buffer.DeviceAddress(), 0, VK_WHOLE_SIZE);  // (nx2)\n            else guest_descriptor_queue.AddBuffer(handle, buffer.DeviceAddress(), offset, size);"),
    ],
    # (Which work made the GPU give up. Every draw's and dispatch's shaders are noted as the work is recorded (in the order it
    # runs), each piece of work handed to the GPU is waited for before the next, and when one fails what it held is said:
    # build/eden-glue/trail.cpp. Slow; for finding a fault. A game's first screen with text faulted the GPU with no word of
    # which draw, four times; 2026-11-27.)
    "video_core/renderer_vulkan/vk_query_cache.cpp": [
        ("                cmdbuf.CopyQueryPoolResults(\n                    query_pool, static_cast<u32>(start), static_cast<u32>(amount), buffer,\n                    static_cast<u32>(base_offset), SamplesQueryBank::QUERY_SIZE,\n                    VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_64_BIT);\n",
         "                nx2_gpu_mark(*cmdbuf, 8);\n                cmdbuf.CopyQueryPoolResults(\n                    query_pool, static_cast<u32>(start), static_cast<u32>(amount), buffer,\n                    static_cast<u32>(base_offset), SamplesQueryBank::QUERY_SIZE,\n                    VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_64_BIT);\n                nx2_gpu_mark(*cmdbuf, 9);\n"),
        ("namespace Vulkan {", "void nx2_gpu_mark(VkCommandBuffer commands, unsigned long long what);\n\nnamespace Vulkan {"),
    ],
    "video_core/renderer_vulkan/vk_graphics_pipeline.h": [
        ("    bool HasDynamicVertexInput() const noexcept { return key.state.dynamic_vertex_input; }",
         "    bool HasDynamicVertexInput() const noexcept { return key.state.dynamic_vertex_input; }\n    const std::array<u64, 6>& Nx2Hashes() const noexcept { return key.unique_hashes; }  // (nx2)"),
    ],
    "video_core/renderer_vulkan/vk_compute_pipeline.h": [
        ("    ComputePipeline(ComputePipeline&&) noexcept = delete;",
         "    ComputePipeline(ComputePipeline&&) noexcept = delete;\n    u64 Nx2Hash() const noexcept { return shader_hash; }  // (nx2)"),
    ],
    # (how many views of textures the driver has been asked for: its table of them starts with room for 1024 and grows, and a
    # game's draws failed when they sampled textures made late; build/eden-glue/trail.cpp, 2026-11-27)
    "video_core/vulkan_common/vulkan_wrapper.cpp": [
        ("namespace Vulkan::vk {", "void nx2_eden_made(const char* text);  // (nx2: build/eden-glue/trail.cpp)\n\nnamespace Vulkan::vk {"),
        ("    Check(dld->vkCreateSampler(handle, &ci, nullptr, &object));\n",
         "    Check(dld->vkCreateSampler(handle, &ci, nullptr, &object));\n"
         "    {  // (nx2)\n        char text[400];\n        int n = std::snprintf(text, sizeof text, \"sampler %p: mag %d min %d mip %d, address %d %d %d, bias %g, anisotropy %d %g, compare %d %d, lod %g to %g, border %d, unnormalized %d\",\n"
         "                              (void*)object, int(ci.magFilter), int(ci.minFilter), int(ci.mipmapMode), int(ci.addressModeU), int(ci.addressModeV), int(ci.addressModeW), double(ci.mipLodBias),\n"
         "                              int(ci.anisotropyEnable), double(ci.maxAnisotropy), int(ci.compareEnable), int(ci.compareOp), double(ci.minLod), double(ci.maxLod), int(ci.borderColor),\n"
         "                              int(ci.unnormalizedCoordinates));\n"
         "        for (const VkBaseInStructure* next = static_cast<const VkBaseInStructure*>(ci.pNext); next && n < 380; next = next->pNext)\n"
         "            n += std::snprintf(text + n, sizeof text - n, \", with %d\", int(next->sType));\n"
         "        nx2_eden_made(text);\n    }\n"),
        ("    Check(dld->vkCreateImageView(handle, &ci, nullptr, &object));\n",
         "    Check(dld->vkCreateImageView(handle, &ci, nullptr, &object));\n"
         "    {  // (nx2)\n        char text[400];\n        int n = std::snprintf(text, sizeof text, \"view %p of image %p: kind %d, format %d, components %d %d %d %d, aspect %x, levels %u+%u, layers %u+%u, flags %x\",\n"
         "                              (void*)object, (void*)ci.image, int(ci.viewType), int(ci.format), int(ci.components.r), int(ci.components.g), int(ci.components.b), int(ci.components.a),\n"
         "                              unsigned(ci.subresourceRange.aspectMask), ci.subresourceRange.baseMipLevel, ci.subresourceRange.levelCount, ci.subresourceRange.baseArrayLayer,\n"
         "                              ci.subresourceRange.layerCount, unsigned(ci.flags));\n"
         "        for (const VkBaseInStructure* next = static_cast<const VkBaseInStructure*>(ci.pNext); next && n < 380; next = next->pNext) {\n"
         "            n += std::snprintf(text + n, sizeof text - n, \", with %d\", int(next->sType));\n"
         "            if (next->sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO)\n"
         "                n += std::snprintf(text + n, sizeof text - n, \" (usage %x)\", unsigned(reinterpret_cast<const VkImageViewUsageCreateInfo*>(next)->usage));\n        }\n"
         "        nx2_eden_made(text);\n    }\n"),
    ],
    # (<folder>/trial: a pipeline built with the GPU idle and on the thread that draws; build/eden-glue/trail.cpp, 2026-11-27)
    "video_core/renderer_vulkan/vk_pipeline_cache.cpp": [
        # (as many builders as there is room for beside the game; the console's library says it has one core: build/eden-glue/places.cpp)
        ("size_t GetTotalPipelineWorkers() {\n", "size_t GetTotalPipelineWorkers() {\n    return 5;  // (nx2)\n"),
        # (written to a file of its own and put in the other's place when it is whole: the game may be closed at any time)
        ("    std::ofstream file(filename, std::ios::binary);\n", "    std::filesystem::path nx2_new = filename;\n    nx2_new += \".new\";\n    std::ofstream file(nx2_new, std::ios::binary);\n"),
        ("    file.write(cache_data.data(), cache_size);\n", "    file.write(cache_data.data(), cache_size);\n    file.close();\n    {\n        const std::string nx2_to = Common::FS::PathToUTF8String(filename), nx2_from = Common::FS::PathToUTF8String(nx2_new);\n        ::remove(nx2_to.c_str());\n        ::rename(nx2_from.c_str(), nx2_to.c_str());\n    }\n"),
        ("constexpr size_t VULKAN_CACHE_FLUSH_MIN_SECONDS = 30;", "constexpr size_t VULKAN_CACHE_FLUSH_MIN_SECONDS = 90;"),
        ("namespace Vulkan {", "int nx2_eden_alone(int graphics);  // (nx2: build/eden-glue/trail.cpp)\n\nnamespace Vulkan {"),
        ("    Common::ThreadWorker* const thread_worker{build_in_parallel ? &workers : nullptr};\n    return std::make_unique<GraphicsPipeline>(",
         "    const bool nx2_alone = build_in_parallel && nx2_eden_alone(1);  // (nx2)\n    if (nx2_alone) scheduler.Finish();\n"
         "    Common::ThreadWorker* const thread_worker{build_in_parallel && !nx2_alone ? &workers : nullptr};\n    return std::make_unique<GraphicsPipeline>("),
        ("    Common::ThreadWorker* const thread_worker{build_in_parallel ? &workers : nullptr};\n    return std::make_unique<ComputePipeline>(",
         "    const bool nx2_alone = build_in_parallel && nx2_eden_alone(0);  // (nx2)\n    if (nx2_alone) scheduler.Finish();\n"
         "    Common::ThreadWorker* const thread_worker{build_in_parallel && !nx2_alone ? &workers : nullptr};\n    return std::make_unique<ComputePipeline>("),
        # (timed: build/add_movie2.py)
        ("namespace Vulkan {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("GraphicsPipeline* PipelineCache::CurrentGraphicsPipelineSlowPath() {\n", "GraphicsPipeline* PipelineCache::CurrentGraphicsPipelineSlowPath() {\n"
         "    struct Nx2Time7 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time7() {\n            nx2_eden_cost(7, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    # (No write of a game's is heard of on this console (build/add_fresh.py has the story), so what Eden keeps by address is
    # checked against the memory as it is used. A buffer: the range about to be used is summed, and taken for written when the
    # sum isn't the last one's.)
    "video_core/buffer_cache/buffer_cache.h": [
        # (more is kept where there is room for it: the driver says it has 3.29 GB, of which Eden began to throw out, and to read back what it threw
        # out, waiting for the GPU each time, at 1.3; a world of 1.6 to 1.7 GB stuttered for it. Only so far as is known to be there; build/patch_262.py)
        ("    critical_memory = static_cast<u64>(\n        (std::max)((std::min)(device_local_memory - min_vacancy_critical, min_spacing_critical),\n                 DEFAULT_CRITICAL_MEMORY));\n}\n",
         "    critical_memory = static_cast<u64>(\n        (std::max)((std::min)(device_local_memory - min_vacancy_critical, min_spacing_critical),\n                 DEFAULT_CRITICAL_MEMORY));\n"
         "    if (device_local_memory >= 3_GiB && minimum_memory < u64(device_local_memory - 512_MiB)) minimum_memory = u64(device_local_memory - 512_MiB);  // (nx2)\n    if (critical_memory < minimum_memory + 256_MiB) critical_memory = minimum_memory + 256_MiB;\n}\n"),
        ("namespace VideoCommon {", "int nx2_eden_fresh();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_fresh_note(int what, unsigned long long bytes);\nunsigned long long nx2_eden_epoch_now();\nvoid nx2_eden_budget(int which, unsigned long long used, int reported);\nunsigned long long nx2_eden_clock();\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\nunsigned long long nx2_eden_sum(const void* data, unsigned long long size);\nunsigned long long nx2_eden_sum_some(const void* data, unsigned long long size);\nvoid nx2_eden_gpu_memory(void* manager);\nunsigned nx2_eden_frame();\nunsigned nx2_ahead_note(u64 page, const u8* p);\nint nx2_ahead_sum(unsigned slot, u64 page, u64* sum);\nvoid nx2_eden_layout(unsigned long long at, int linear, unsigned pitch, unsigned block_height, unsigned block_depth, unsigned width, unsigned height, unsigned long long bytes);\n\nnamespace VideoCommon {"),
        # (the limits Eden keeps its buffers under: build/add_budget.py)
        ("    if (total_used_memory >= minimum_memory) {\n        RunGarbageCollector();\n",
         "    nx2_eden_budget(1, total_used_memory, runtime.CanReportMemoryUsage());\n"
         "    if (total_used_memory >= minimum_memory) {\n        RunGarbageCollector();\n"),
        ("bool BufferCache<P>::SynchronizeBuffer(Buffer& buffer, DAddr device_addr, u32 size) {\n",
         "bool BufferCache<P>::SynchronizeBuffer(Buffer& buffer, DAddr device_addr, u32 size) {\n"
         "    if (size && nx2_eden_fresh()) {  // (nx2)\n"
         "        struct Page {\n            u64 sum;\n            u64 epoch;\n            u32 changed_frame;\n            u32 checked_frame;\n            u32 slot;\n        };\n"
         "        static std::vector<Page> pages;\n        static u8 now[4096];\n"
         "        const u64 epoch = nx2_eden_epoch_now();\n        const unsigned long long nx2_t = nx2_eden_clock();\n        u64 nx2_n = 0;\n        const u32 nx2_frame = nx2_eden_frame();\n"
         "        for (u64 page = device_addr >> 12, last = (device_addr + size - 1) >> 12; page <= last; page++) {\n"
         "            if (page >= (1ULL << 24)) continue;\n            if (page >= pages.size()) pages.resize(page + 4096, Page{0, ~0ULL, 0, ~0u, 0});\n"
         "            Page* const it = &pages[page];\n            const bool first = it->epoch == ~0ULL;\n"
         "            if (it->epoch == epoch) continue;\n"
         "            // (unchanged for 120 frames: summed at its first use in a frame, and taken for the same for the rest of that frame)\n"
         "            if (!first && nx2_eden_fresh() == 1 && nx2_frame - it->changed_frame >= 120 && it->checked_frame == nx2_frame) continue;\n"
         "            // (one that has stayed as it is may have been summed already, on another core: build/eden-glue/ahead.cpp)\n"
         "            const bool nx2_calm = !first && nx2_eden_fresh() == 1 && nx2_frame - it->changed_frame >= 120;\n"
         "            u64 nx2_got = 0;\n"
         "            const bool nx2_had = nx2_calm && it->slot && nx2_ahead_sum(it->slot, page, &nx2_got);\n"
         "            const u8* nx2_p = device_memory.GetPointer<u8>(page << 12);\n"
         "            const u32 nx2_slot = nx2_calm && nx2_p ? nx2_ahead_note(page, nx2_p) : 0;\n"
         "            if (!nx2_p) {\n                device_memory.ReadBlockUnsafe(page << 12, now, sizeof now);\n                nx2_p = now;\n            }\n"
         "            if (!nx2_had) nx2_n += sizeof now;\n            const u64 sum = nx2_had ? nx2_got : nx2_eden_sum(nx2_p, sizeof now);\n"
         "            if (first || it->sum != sum) {\n                memory_tracker.MarkRegionAsCpuModified(page << 12, sizeof now);\n"
         "                nx2_eden_fresh_note(first ? 0 : 1, sizeof now);\n            }\n"
         "            *it = Page{sum, epoch, first || it->sum != sum ? nx2_frame : it->changed_frame, nx2_frame, nx2_slot};\n        }\n        if (nx2_n) nx2_eden_cost(0, nx2_t, nx2_n);\n    }\n"),
        # (timed: build/add_movie2.py)
        ("void BufferCache<P>::UpdateGraphicsBuffers(bool is_indexed) {\n", "void BufferCache<P>::UpdateGraphicsBuffers(bool is_indexed) {\n"
         "    struct Nx2Time4 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time4() {\n            nx2_eden_cost(4, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    # (A shader: kept by where its code is. The code there is summed when the shader is looked for, and a shader whose code
    # isn't what it was is forgotten, and made again from what is there now.)
    "video_core/shader_cache.cpp": [
        ("namespace VideoCommon {",
         "int nx2_eden_fresh();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_fresh_note(int what, unsigned long long bytes);\nunsigned long long nx2_eden_sum(const void* data, unsigned long long size);\nunsigned long long nx2_eden_epoch_now();\nunsigned nx2_eden_frame();\n\nnamespace VideoCommon {\n"
         "namespace {\n// (1: the code at an address isn't what it was when last looked at)\n"
         "bool Nx2Changed(Tegra::MemoryManager& memory, GPUVAddr gpu_addr, VAddr cpu_addr, size_t size) {\n"
         "    // (12 hundredths of the thread's time in Tears of the Kingdom: once for a list of commands at most, and one that has stayed as it is\n    // for two seconds only each fourth to seventh frame; build/patch_257.py)\n    struct Seen {\n        u64 sum, epoch;\n        u32 changed, checked;\n    };\n    static std::unordered_map<VAddr, Seen> sums;\n    static std::vector<u8> now;\n    const u64 epoch = nx2_eden_epoch_now();\n    const u32 frame = nx2_eden_frame();\n    const auto it = sums.find(cpu_addr);\n    if (it != sums.end()) {\n        if (it->second.epoch == epoch) return false;\n        if (nx2_eden_fresh() == 1 && frame - it->second.changed >= 120 && frame - it->second.checked < 4 + u32(cpu_addr >> 8 & 3)) return false;\n    }\n    const u8* code = memory.IsContinuousRange(gpu_addr, size) ? memory.GetPointer<u8>(gpu_addr) : nullptr;\n    if (!code) {\n        now.resize(size);\n        memory.ReadBlockUnsafe(gpu_addr, now.data(), size);\n        code = now.data();\n    }\n    const u64 sum = nx2_eden_sum(code, size);\n    if (it == sums.end()) {\n        sums.emplace(cpu_addr, Seen{sum, epoch, frame, frame});\n        return false;\n    }\n    it->second.epoch = epoch, it->second.checked = frame;\n    if (it->second.sum == sum) return false;\n    sums.erase(it);\n    nx2_eden_fresh_note(2, size);\n    return true;\n}\n}  // namespace\n"),
        ("        const ShaderInfo* shader_info{TryGet(*cpu_shader_addr)};\n",
         "        const ShaderInfo* shader_info{TryGet(*cpu_shader_addr)};\n"
         "        if (shader_info && shader_info->size_bytes && nx2_eden_fresh() &&\n"
         "            Nx2Changed(*gpu_memory, shader_addr, *cpu_shader_addr, shader_info->size_bytes)) {  // (nx2)\n"
         "            InvalidateRegion(*cpu_shader_addr, shader_info->size_bytes);\n            shader_info = nullptr;\n        }\n"),
        ("    if (const ShaderInfo* const shader = TryGet(*cpu_shader_addr)) {\n        return shader;\n    }\n",
         "    if (const ShaderInfo* const shader = TryGet(*cpu_shader_addr)) {\n"
         "        if (!shader->size_bytes || !nx2_eden_fresh() || !Nx2Changed(*gpu_memory, shader_addr, *cpu_shader_addr, shader->size_bytes))  // (nx2)\n"
         "            return shader;\n        InvalidateRegion(*cpu_shader_addr, shader->size_bytes);\n    }\n"),
    ],
    # (each list of commands a game hands over is a new time for the buffers' check: build/fix_fresh.py)
    # (registers written one after the other, with nothing to be done for each: taken at once)
    # (a picture is shown by a thread of its own where 60 a second are asked for: what goes through the commands waited for it)
    "video_core/renderer_vulkan/vk_present_manager.cpp": [
        ("namespace Vulkan {", "extern \"C\" int nx2_sixty;\n\nnamespace Vulkan {"),
        ("use_present_thread{Settings::values.async_presentation.GetValue()}", "use_present_thread{nx2_sixty != 0 || Settings::values.async_presentation.GetValue()}"),
        ("            frame_cv.notify_one();\n        });\n    } else {\n", "            frame_cv.notify_one();\n        });\n        scheduler.DispatchWork();\n    } else {\n"),
    ],
    "video_core/dma_pusher.cpp": [
        ("        } else if (dma_state.method_count) {\n            auto const command_header = commands[index]; //can copy\n",
         "        } else if (dma_state.method_count) {\n"
         "            if (!dma_increment_once && dma_state.method >= non_puller_methods) {  // (nx2: build/patch_257.py)\n"
         "                auto* const to = subchannels[dma_state.subchannel];\n"
         "                u32 method = dma_state.method, left = dma_state.method_count;\n"
         "                const size_t from = index;\n"
         "                while (left && index < commands.size() && !to->execution_mask[method]) {\n"
         "                    if (!(index & 15)) __builtin_prefetch(&commands[index] + 64);\n"
         "                    to->method_sink.emplace_back(method, commands[index].argument);\n"
         "                    method++, left--, index++;\n                }\n"
         "                if (index != from) {\n"
         "                    dma_state.method = method, dma_state.method_count = left;\n"
         "                    dma_state.dma_word_offset = u32((index - 1) * sizeof(u32));\n"
         "                    dma_state.is_last_call = left == 0;\n"
         "                    continue;\n                }\n            }\n"
         "            auto const command_header = commands[index]; //can copy\n"),
        ("namespace Tegra {", "void nx2_eden_epoch();  // (nx2: build/eden-glue/trail.cpp)\nunsigned long long nx2_eden_clock();\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Tegra {"),
        ("void DmaPusher::DispatchCalls() {\n", "void DmaPusher::DispatchCalls() {\n    nx2_eden_epoch();  // (nx2)\n"
         "    struct Nx2Time {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time() {\n            nx2_eden_cost(2, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    "video_core/renderer_vulkan/vk_rasterizer.cpp": [
        ("        cmdbuf.WaitEvents(event, flags, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, {}, {}, {});\n", "        nx2_gpu_mark(*cmdbuf, 5);\n        cmdbuf.WaitEvents(event, flags, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, {}, {}, {});\n        nx2_gpu_mark(*cmdbuf, 6);\n"),
        # (the GPU's time for each compute shader: build/eden-glue/gputime.cpp)
        ("        scheduler.Record([pipeline, indirect_buffer = buffer->Handle(),\n                          indirect_offset = offset](vk::CommandBuffer cmdbuf) {\n            if (!pipeline->IsBound()) {\n                return;\n            }\n            cmdbuf.DispatchIndirect(indirect_buffer, indirect_offset);\n",
         "        scheduler.Record([this, pipeline, indirect_buffer = buffer->Handle(),\n                          indirect_offset = offset](vk::CommandBuffer cmdbuf) {\n            if (!pipeline->IsBound()) {\n                return;\n            }\n            const unsigned long long nx2_tag = pipeline->Nx2Hash();\n            NX2_GPU(device, cmdbuf, 4, nx2_tag);\n            cmdbuf.DispatchIndirect(indirect_buffer, indirect_offset);\n            NX2_GPU(device, cmdbuf, 5, 0);\n"),
        ("    scheduler.Record([pipeline, dim](vk::CommandBuffer cmdbuf) {\n        if (!pipeline->IsBound()) {\n            return;\n        }\n        cmdbuf.Dispatch(dim[0], dim[1], dim[2]);\n",
         "    scheduler.Record([this, pipeline, dim](vk::CommandBuffer cmdbuf) {\n        if (!pipeline->IsBound()) {\n            return;\n        }\n        const unsigned long long nx2_tag = pipeline->Nx2Hash();\n        NX2_GPU(device, cmdbuf, 4, nx2_tag);\n        cmdbuf.Dispatch(dim[0], dim[1], dim[2]);\n        NX2_GPU(device, cmdbuf, 5, 0);\n"),
        ("void RasterizerVulkan::DispatchCompute() {\n", "#define NX2_GPU(device, commands, kind, tag) nx2_gpu_note(*(device).GetLogical(), reinterpret_cast<void* (*)(VkDevice, const char*)>((device).GetDispatchLoader().vkGetDeviceProcAddr), *(commands), kind, tag)\nvoid RasterizerVulkan::DispatchCompute() {\n"),
        ("namespace Vulkan {", "void nx2_gpu_mark(VkCommandBuffer commands, unsigned long long what);\nint nx2_eden_trail_notes();\nvoid nx2_gpu_note(VkDevice on, void* (*find)(VkDevice, const char*), VkCommandBuffer commands, int kind, unsigned long long tag);\nvoid nx2_eden_trail(char kind, const u64* hashes, int count);  // (nx2: build/eden-glue/trail.cpp)\nint nx2_eden_trail_each();\nvoid nx2_eden_trail_detail(const char* text);\nstd::string nx2_eden_trail_take();\nvoid nx2_eden_trail_text(const std::string& text);\nvoid nx2_eden_trail_regs(const std::vector<u32>& regs);\nint nx2_eden_trial_on();\nint nx2_eden_trial_end_draw(int watched);\nvoid nx2_eden_trial_said(int what);\nint nx2_eden_trial_draw(unsigned vertices, unsigned instances, unsigned first, int base_vertex, unsigned base_instance);\nvoid nx2_eden_trial_mesh(unsigned indices, unsigned long long fragment);\nvoid nx2_eden_trial_note(const char* text);\n\nnamespace Vulkan {"),
        # (<folder>/trial: a step of the trial draws the first triangle alone)
        ("        const DrawParams draw_params{MakeDrawParams(draw_state, num_instances, is_indexed)};\n",
         "        DrawParams draw_params{MakeDrawParams(draw_state, num_instances, is_indexed)};\n"
         "        if (nx2_eden_trial_on() && nx2_eden_trial_draw(u32(draw_params.num_vertices), u32(draw_params.num_instances), u32(draw_params.first_index), int(draw_params.base_vertex), u32(draw_params.base_instance)) && draw_params.num_vertices > 3) draw_params.num_vertices = 3;  // (nx2)\n"),
        # (<folder>/trail-each: each draw handed to the GPU by itself, so the work that fails is one draw)
        ("    draw_func();\n}\n", "    draw_func();\n    if (nx2_eden_trail_each()) {  // (nx2)\n        const auto& ds = maxwell3d->draw_manager.draw_state;\n        char text[200];\n        std::snprintf(text, sizeof text, \" draw[indexed %d, index count %u first %u, vertex count %u first %u, base index %u, base instance %u, topology %u]\",\n                      int(is_indexed), ds.index_buffer.count, ds.index_buffer.first, ds.vertex_buffer.count, ds.vertex_buffer.first,\n                      u32(ds.base_index), u32(ds.base_instance), u32(ds.topology));\n        nx2_eden_trail_detail(text);\n        const auto& all = maxwell3d->regs.reg_array;\n        scheduler.Record([d = nx2_eden_trail_take(), r = std::vector<u32>(all.begin(), all.end())](vk::CommandBuffer) {\n            nx2_eden_trail_text(d);\n            nx2_eden_trail_regs(r);\n        });\n        scheduler.Flush();\n    } else if (nx2_watch) {\n        scheduler.Finish();\n        nx2_eden_trial_said(3);\n    }\n}\n"),
        ("    if (!pipeline->Configure(is_indexed))\n        return;\n",
         "    const bool nx2_watch = nx2_eden_trial_on() && pipeline->Nx2Hashes()[1] == 0xa9d88fc7135b9ef5ULL;  // (nx2: <folder>/trial)\n"
         "    if (nx2_eden_trial_on()) nx2_eden_trial_mesh(nx2_watch ? (is_indexed ? maxwell3d->draw_manager.draw_state.index_buffer.count : 1) : 0, (unsigned long long)pipeline->Nx2Hashes()[5]);\n"
         "    if (nx2_watch) {\n        scheduler.Finish();\n        nx2_eden_trial_said(0);\n"
         "        if (!pipeline->Configure(is_indexed))\n            return;\n        scheduler.Finish();\n        nx2_eden_trial_said(1);\n    }\n"
         "    if (!pipeline->Configure(is_indexed))\n        return;\n"
         "    {  // (nx2: the draw's shaders, noted as it runs)\n        const std::array<u64, 6> h = pipeline->Nx2Hashes();\n"
         "        if (nx2_eden_trail_notes()) scheduler.Record([h, is_indexed](vk::CommandBuffer) { nx2_eden_trail(is_indexed ? 'i' : 'd', h.data(), 6); });\n    }\n"
         "    const int nx2_trial = nx2_eden_trial_on() ? nx2_eden_trial_end_draw(nx2_watch) : 0;  // (nx2: <folder>/trial)\n    if (nx2_trial == 1) return;\n"
         "    if (nx2_trial == 2 && is_indexed) {  // (nx2: what the draw's indices reach into, against what its streams of vertices hold)\n"
         "        const auto& r = maxwell3d->regs;\n        const auto& ds = maxwell3d->draw_manager.draw_state;\n"
         "        const u32 each = u32(ds.index_buffer.FormatSizeInBytes()), count = ds.index_buffer.count;\n"
         "        std::vector<u8> raw(size_t(count) * each);\n"
         "        gpu_memory->ReadBlockUnsafe(ds.index_buffer.StartAddress() + u64(ds.index_buffer.first) * each, raw.data(), raw.size());\n"
         "        u32 lo = ~0u, hi = 0;\n"
         "        for (u32 k = 0; k < count; k++) {\n            u32 v = 0;\n            std::memcpy(&v, raw.data() + size_t(k) * each, each);\n"
         "            lo = v < lo ? v : lo;\n            hi = v > hi ? v : hi;\n        }\n"
         "        char text[900];\n"
         "        int n = std::snprintf(text, sizeof text, \"%u indices of %u bytes each, from %u to %u, base %d, first %u;\", count, each, lo, hi, int(ds.base_index), ds.index_buffer.first);\n"
         "        for (size_t k = 0; k < r.vertex_streams.size() && n < 800; k++) {\n"
         "            const auto& vs = r.vertex_streams[k];\n            if (!vs.IsEnabled()) continue;\n"
         "            const u64 bytes = r.vertex_stream_limits[k].Address() - vs.Address() + 1;\n"
         "            n += std::snprintf(text + n, sizeof text - n, \" stream %u: %u bytes a vertex, %llu vertices, every %u;\", u32(k), u32(vs.stride),\n"
         "                               (unsigned long long)(vs.stride ? bytes / vs.stride : 0), vs.frequency);\n        }\n"
         "        nx2_eden_trial_note(text);\n"
         "        if (count >= 3 && each == 2 && r.vertex_streams[0].IsEnabled()) {  // (the first triangle: its indices, and where its corners are)\n"
         "            u16 ix[3];\n            std::memcpy(ix, raw.data(), 6);\n            float at[3][3]{};\n"
         "            for (int k = 0; k < 3; k++)\n"
         "                gpu_memory->ReadBlockUnsafe(r.vertex_streams[0].Address() + u64(ix[k]) * r.vertex_streams[0].stride, at[k], 12);\n"
         "            std::snprintf(text, sizeof text, \"first triangle: indices %u %u %u, at (%g %g %g) (%g %g %g) (%g %g %g)\", ix[0], ix[1], ix[2], at[0][0], at[0][1], at[0][2],\n"
         "                          at[1][0], at[1][1], at[1][2], at[2][0], at[2][1], at[2][2]);\n"
         "            nx2_eden_trial_note(text);\n        }\n    }\n"
         "    if (nx2_watch && !nx2_trial) nx2_eden_trial_said(2);\n"),
        ("    if (!pipeline->Configure(*kepler_compute, *gpu_memory, scheduler, buffer_cache,\n                             texture_cache)) {\n        return;\n    }\n",
         "    if (!pipeline->Configure(*kepler_compute, *gpu_memory, scheduler, buffer_cache,\n                             texture_cache)) {\n        return;\n    }\n"
         "    {  // (nx2: the dispatch's shader, noted as it runs)\n        const u64 h = pipeline->Nx2Hash();\n"
         "        if (nx2_eden_trail_notes()) scheduler.Record([h](vk::CommandBuffer) { nx2_eden_trail('c', &h, 1); });\n    }\n"),
        # (timed: build/add_movie2.py)
        ("namespace Vulkan {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n", "void RasterizerVulkan::Draw(bool is_indexed, u32 instance_count) {\n"
         "    struct Nx2Time3 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time3() {\n            nx2_eden_cost(3, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::Clear(u32 layer_count) {\n", "void RasterizerVulkan::Clear(u32 layer_count) {\n"
         "    struct Nx2Time9 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time9() {\n            nx2_eden_cost(9, since, 0);\n        }\n    } nx2_time;\n"),
        # (timed: build/add_probe2.py)
        ("void RasterizerVulkan::FlushCommands() {\n", "void RasterizerVulkan::FlushCommands() {\n"
         "    struct Nx2Time15_0 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time15_0() {\n            nx2_eden_cost(15, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::TickFrame() {\n", "void RasterizerVulkan::TickFrame() {\n"
         "    struct Nx2Time16_1 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time16_1() {\n            nx2_eden_cost(16, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::SignalFence(std::function<void()>&& func) {\n", "void RasterizerVulkan::SignalFence(std::function<void()>&& func) {\n"
         "    struct Nx2Time17_2 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time17_2() {\n            nx2_eden_cost(17, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::SyncOperation(std::function<void()>&& func) {\n", "void RasterizerVulkan::SyncOperation(std::function<void()>&& func) {\n"
         "    struct Nx2Time18_3 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time18_3() {\n            nx2_eden_cost(18, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::SignalSyncPoint(u32 value) {\n", "void RasterizerVulkan::SignalSyncPoint(u32 value) {\n"
         "    struct Nx2Time19_4 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time19_4() {\n            nx2_eden_cost(19, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::ReleaseFences(bool force) {\n", "void RasterizerVulkan::ReleaseFences(bool force) {\n"
         "    struct Nx2Time20_5 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time20_5() {\n            nx2_eden_cost(20, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::InvalidateRegion(DAddr addr, u64 size, VideoCommon::CacheType which) {\n", "void RasterizerVulkan::InvalidateRegion(DAddr addr, u64 size, VideoCommon::CacheType which) {\n"
         "    struct Nx2Time21_6 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time21_6() {\n            nx2_eden_cost(21, since, 0);\n        }\n    } nx2_time;\n"),
        ("void RasterizerVulkan::OnCacheInvalidation(DAddr addr, u64 size) {\n", "void RasterizerVulkan::OnCacheInvalidation(DAddr addr, u64 size) {\n"
         "    struct Nx2Time22_7 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time22_7() {\n            nx2_eden_cost(22, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    # (timed: build/add_movie2.py)
    "video_core/renderer_vulkan/vk_master_semaphore.cpp": [
        # (the GPU is lost: what it was on is said, by the notes it makes of its time; build/eden-glue/gputime.cpp)
        ("    while (!semaphore.Wait(tick)) {\n    }\n", "    try {\n        while (!semaphore.Wait(tick)) {\n        }\n    } catch (...) {\n        nx2_gpu_lost(\"a wait for it\");\n        throw;\n    }\n"),
        ("namespace Vulkan {", "void nx2_gpu_lost(const char* how);\nunsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("void MasterSemaphore::Wait(u64 tick) {\n", "void MasterSemaphore::Wait(u64 tick) {\n"
         "    struct Nx2Time6 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time6() {\n            nx2_eden_cost(6, since, 0);\n        }\n    } nx2_time;\n"
         "    void nx2_eden_waited(void* from, unsigned long long since);  // (nx2: build/eden-glue/trail.cpp, in this namespace)\n"
         "    struct Nx2From {\n        void* from;\n        unsigned long long since;\n        ~Nx2From() {\n            nx2_eden_waited(from, since);\n        }\n"
         "    } nx2_from{__builtin_return_address(0), nx2_eden_clock()};\n"),
    ],
    # (the port's own layer over the game's, with the pictures a second on it: build/add_fps.py)
    "video_core/gpu.cpp": [
        ("struct GPU::Impl {", "void nx2_eden_overlay_layer(std::vector<FramebufferConfig>& layers);  // (nx2: build/eden-glue/overlay.cpp)\n\nstruct GPU::Impl {"),
        ("    void RequestComposite(std::vector<Tegra::FramebufferConfig>&& layers, std::vector<Service::Nvidia::NvFence>&& fences) {\n",
         "    void RequestComposite(std::vector<Tegra::FramebufferConfig>&& layers, std::vector<Service::Nvidia::NvFence>&& fences) {\n"
         "        nx2_eden_overlay_layer(layers);  // (nx2)\n"),
    ],
    "video_core/renderer_vulkan/renderer_vulkan.cpp": [
        ("namespace Vulkan {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("void RendererVulkan::Composite(std::span<const Tegra::FramebufferConfig> framebuffers) {\n",
         "void RendererVulkan::Composite(std::span<const Tegra::FramebufferConfig> framebuffers) {\n"
         "    struct Nx2Time10 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time10() {\n            nx2_eden_cost(10, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    "video_core/renderer_vulkan/present/layer.cpp": [
        ("namespace Vulkan {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("void Layer::UpdateRawImage(const Tegra::FramebufferConfig& framebuffer, size_t image_index) {\n",
         "void Layer::UpdateRawImage(const Tegra::FramebufferConfig& framebuffer, size_t image_index) {\n"
         "    struct Nx2Time11 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time11() {\n            nx2_eden_cost(11, since, 0);\n        }\n    } nx2_time;\n"),
        ("    const u8* const host_ptr = device_memory.GetPointer<u8>(framebuffer_addr);\n",
         "    const u8* nx2_eden_overlay_pixels(unsigned long long address);  // (nx2: build/eden-glue/overlay.cpp, in this namespace)\n"
         "    const u8* const nx2_own = nx2_eden_overlay_pixels(framebuffer.address);\n"
         "    const u8* const host_ptr = nx2_own ? nx2_own : device_memory.GetPointer<u8>(framebuffer_addr);\n"),
    ],
    "video_core/engines/maxwell_3d.cpp": [
        ("    regs.reg_array[method] = argument;\n    for (auto const& table", "    if (regs.reg_array[method] == argument) return;  // (nx2: build/patch_257.py)\n    regs.reg_array[method] = argument;\n    for (auto const& table"),
        # (timed: build/add_probe2.py)
        ("namespace Tegra::Engines {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Tegra::Engines {"),
        ("void Maxwell3D::CallMacroMethod(Core::System& system, u32 method, const std::vector<u32>& parameters) {\n", "void Maxwell3D::CallMacroMethod(Core::System& system, u32 method, const std::vector<u32>& parameters) {\n"
         "    struct Nx2Time12_0 {\n        unsigned long long since = 0;\n        ~Nx2Time12_0() {\n            \n        }\n    } nx2_time;\n"),
        ("void Maxwell3D::ProcessCBMultiData(const u32* start_base, u32 amount) {\n", "void Maxwell3D::ProcessCBMultiData(const u32* start_base, u32 amount) {\n"
         "    struct Nx2Time13_1 {\n        unsigned long long since = 0;\n        ~Nx2Time13_1() {\n            \n        }\n    } nx2_time;\n"),
        ("void Maxwell3D::ProcessCBBind(size_t stage_index) {\n", "void Maxwell3D::ProcessCBBind(size_t stage_index) {\n"
         "    struct Nx2Time14_2 {\n        unsigned long long since = 0;\n        ~Nx2Time14_2() {\n            \n        }\n    } nx2_time;\n"),
        ("void Maxwell3D::ProcessQueryGet() {\n", "void Maxwell3D::ProcessQueryGet() {\n"
         "    struct Nx2Time23_3 {\n        unsigned long long since = 0;\n        ~Nx2Time23_3() {\n            \n        }\n    } nx2_time;\n"),
    ],
    "video_core/engines/puller.cpp": [
        # (timed: build/add_probe2.py)
        ("namespace Tegra::Engines {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Tegra::Engines {"),
        ("void Puller::ProcessFenceActionMethod(DmaPusher& dma_pusher) {\n", "void Puller::ProcessFenceActionMethod(DmaPusher& dma_pusher) {\n"
         "    struct Nx2Time24_0 {\n        unsigned long long since = 0;\n        ~Nx2Time24_0() {\n            \n        }\n    } nx2_time;\n"),
        ("void Puller::ProcessSemaphoreTriggerMethod(DmaPusher& dma_pusher) {\n", "void Puller::ProcessSemaphoreTriggerMethod(DmaPusher& dma_pusher) {\n"
         "    struct Nx2Time24_1 {\n        unsigned long long since = 0;\n        ~Nx2Time24_1() {\n            \n        }\n    } nx2_time;\n"),
        ("void Puller::ProcessSemaphoreRelease(DmaPusher& dma_pusher) {\n", "void Puller::ProcessSemaphoreRelease(DmaPusher& dma_pusher) {\n"
         "    struct Nx2Time24_2 {\n        unsigned long long since = 0;\n        ~Nx2Time24_2() {\n            \n        }\n    } nx2_time;\n"),
    ],
    # (no page is watched for the CPU's writes here: what keeps count of the pages to be watched is for nothing; build/patch_258.py)
    "core/device_memory_manager.inc": [
        ("void DeviceMemoryManager<Traits>::UpdatePagesCachedCount(DAddr addr, size_t size, s32 delta) {\n", "void DeviceMemoryManager<Traits>::UpdatePagesCachedCount(DAddr addr, size_t size, s32 delta) {\n    return;  // (nx2)\n"),
        ("void DeviceMemoryManager<Traits>::UpdatePagesCachedBatch(std::span<const std::pair<DAddr, size_t>> ranges, s32 delta) {\n", "void DeviceMemoryManager<Traits>::UpdatePagesCachedBatch(std::span<const std::pair<DAddr, size_t>> ranges, s32 delta) {\n    return;  // (nx2)\n"),
    ],
    "video_core/renderer_vulkan/vk_scheduler.cpp": [
        # (who ends the passes that draw: build/eden-glue/gputime.cpp)
        ("void Scheduler::RequestOutsideRenderPassOperationContext() {\n", "void Scheduler::RequestOutsideRenderPassOperationContext() {\n    if (state.renderpass) nx2_pass_ended(__builtin_return_address(0));\n"),
        ("    // Ends any active pass and realizes a deferred clear\n    EndRenderPass();\n", "    // Ends any active pass and realizes a deferred clear\n    if (state.renderpass) nx2_pass_ended(reinterpret_cast<void*>(1));\n    EndRenderPass();\n"),
        # (the GPU's own times: build/eden-glue/gputime.cpp)
        ("void Scheduler::CommandChunk::ExecuteAll(", "#define NX2_GPU(device, commands, kind, tag) nx2_gpu_note(*(device).GetLogical(), reinterpret_cast<void* (*)(VkDevice, const char*)>((device).GetDispatchLoader().vkGetDeviceProcAddr), *(commands), kind, tag)\nvoid Scheduler::CommandChunk::ExecuteAll("),
        ("        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);\n", "        NX2_GPU(device, cmdbuf, 2, (unsigned long long)render_area.width | (unsigned long long)render_area.height << 16 | (unsigned long long)images_now << 32);\n        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);\n"),
        ("    Record([renderpass, framebuffer_handle, render_area, values, clear_value_count](\n", "    Record([this, images_now = framebuffer->NumImages(), renderpass, framebuffer_handle, render_area, values, clear_value_count](\n"),
        ("            cmdbuf.EndRenderPass();\n", "            cmdbuf.EndRenderPass();\n            NX2_GPU(device, cmdbuf, 3, 0);\n"),
        ("        Record([num_images = num_renderpass_images,\n", "        Record([this, num_images = num_renderpass_images,\n"),
        ("        upload_cmdbuf.End();\n        cmdbuf.End();\n", "        NX2_GPU(device, cmdbuf, 1, 0);\n        upload_cmdbuf.End();\n        cmdbuf.End();\n"),
        ("    current_upload_cmdbuf.Begin({\n        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,\n        .pNext = nullptr,\n        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,\n        .pInheritanceInfo = nullptr,\n    });\n",
         "    current_upload_cmdbuf.Begin({\n        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,\n        .pNext = nullptr,\n        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,\n        .pInheritanceInfo = nullptr,\n    });\n    NX2_GPU(device, current_upload_cmdbuf, 0, 0);\n"),
        ("namespace Vulkan {", "void nx2_pass_ended(void* by);\nvoid nx2_gpu_note(VkDevice on, void* (*find)(VkDevice, const char*), VkCommandBuffer commands, int kind, unsigned long long tag);\nvoid nx2_eden_trail_done(u64 tick, bool failed);  // (nx2: build/eden-glue/trail.cpp)\nint nx2_eden_trail_waits();\n\nnamespace Vulkan {"),
        ("        default:\n            vk::Check(result);\n            break;\n        }\n    });\n    chunk->MarkSubmit();",
         "        default:\n            vk::Check(result);\n            break;\n        }\n"
         "        // (nx2: waited for, so that a fault is known to be this work's, and what it held is said)\n"
         "        // (only when the trail is asked for, <folder>/trail-each or <folder>/trial: the waits were half a frame's time)\n"
         "        if (nx2_eden_trail_waits()) {\n"
         "            try {\n                master_semaphore->Wait(signal_value);\n                nx2_eden_trail_done(signal_value, false);\n"
         "            } catch (...) {\n                nx2_eden_trail_done(signal_value, true);\n                throw;\n            }\n        }\n"
         "    });\n    chunk->MarkSubmit();"),
        # (timed: build/add_movie2.py)
        ("namespace Vulkan {", "unsigned long long nx2_eden_clock();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\n\nnamespace Vulkan {"),
        ("void Scheduler::WaitWorker() {\n", "void Scheduler::WaitWorker() {\n"
         "    struct Nx2Time8 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time8() {\n            nx2_eden_cost(8, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    # (A texture's entry the game never filled in: its format is 0, which is no format. Eden says so ("assert texture
    # format=0") and goes on to make an 8-bit RGBA picture from whatever else the entry holds; the draw that used it was the one
    # draw the GPU gave up on, every run, at a game's first screen with text (each draw handed over by itself: work 16996, one
    # draw, both its shaders used well before; eden_log.txt's last lines, 2026-11-27). Such an entry is no texture: Eden's
    # picture of nothing is bound in its place.)
    "video_core/texture_cache/util.cpp": [
        ("    const GPUVAddr address = config.Address();\n    if (address == 0) {\n        return false;\n    }\n    if (address >= (1ULL << 40)) {",
         "    const GPUVAddr address = config.Address();\n    if (address == 0) {\n        return false;\n    }\n"
         "    if (static_cast<u32>(config.format.Value()) == 0) {  // (nx2: an entry never filled in)\n        return false;\n    }\n"
         "    if (address >= (1ULL << 40)) {"),
    ],
    # (What kind of texture a shader samples is read from the texture's entry as the shader is first built. An entry the game
    # hasn't filled in yet is all zeros, and kind 0 is "one-dimensional": the shader was built to sample a 1D texture, the
    # game then filled the entry in with an ordinary 2D one, Eden had no 1D view of that, and bound no view at all: the one
    # draw the GPU gave up on (the same two shaders had drawn well while the entry was empty; trail-each, 2026-11-27). An
    # unfilled entry is taken for the ordinary kind, 2D and 8-bit RGBA, with nothing said; and a view of the wrong kind is
    # bound sooner than none.)
    "video_core/shader_environment.cpp": [
        # (what was being written as the game was closed is left out; the rest is kept, where all of it was thrown away)
        ("    while (file.tellg() != end) {\n        if (stop_loading", "    while (file.tellg() != end) {\n        nx2_good = static_cast<long long>(file.tellg());\n        if (stop_loading"),
        ("        std::vector<FileEnvironment> envs(num_envs);\n", "        if (num_envs == 0 || num_envs > 6) throw std::runtime_error(\"not a pipeline\");\n        std::vector<FileEnvironment> envs(num_envs);\n"),
        ("void LoadPipelines(\n", "static long long nx2_good;\nvoid LoadPipelines(\n"),
        ("    file.exceptions(std::ifstream::failbit);\n    const auto end{file.tellg()};\n", "    nx2_good = 0;\n    file.exceptions(std::ifstream::failbit);\n    const auto end{file.tellg()};\n"),
        ("            load_graphics(file, std::move(envs));\n        }\n    }\n\n} catch (const std::ios_base::failure& e) {\n    LOG_ERROR(Common_Filesystem, \"{}\", e.what());\n",
         "            load_graphics(file, std::move(envs));\n        }\n    }\n\n} catch (const std::exception& e) {\n    LOG_ERROR(Common_Filesystem, \"{}\", e.what());\n"
         "    if (nx2_good > 12) {\n        if (std::FILE* const f = std::fopen(Common::FS::PathToUTF8String(filename).c_str(), \"r+b\")) {\n"
         "            const bool done = ftruncate(fileno(f), nx2_good) == 0;\n            std::fclose(f);\n            if (done) return;\n        }\n    }\n"),
        ("namespace VideoCommon {", "#include <cstdio>\n#include <stdexcept>\n#include <unistd.h>\n\nnamespace VideoCommon {"),
        ("static Shader::TextureType ConvertTextureType(const Tegra::Texture::TICEntry& entry) {\n",
         "static Shader::TextureType ConvertTextureType(const Tegra::Texture::TICEntry& entry) {\n"
         "    if (static_cast<u32>(entry.format.Value()) == 0) return Shader::TextureType::Color2D;  // (nx2: never filled in)\n"),
        ("static Shader::TexturePixelFormat ConvertTexturePixelFormat(const Tegra::Texture::TICEntry& entry) {\n",
         "static Shader::TexturePixelFormat ConvertTexturePixelFormat(const Tegra::Texture::TICEntry& entry) {\n"
         "    if (static_cast<u32>(entry.format.Value()) == 0)  // (nx2: never filled in)\n"
         "        return static_cast<Shader::TexturePixelFormat>(VideoCore::Surface::PixelFormat::A8B8G8R8_UNORM);\n"),
    ],
    # (A texture of one kind where a shader samples another: a game put a flat 32x32 picture where its shader samples a cube,
    # and that was the one thing the draw the GPU gave up on had that the same shaders' last good draw hadn't (a real cube
    # there; trail-each, 2026-11-27). Eden has no view of the shader's kind then and binds its picture of nothing, which was
    # a one-dimensional picture seen as one-dimensional whatever the shader samples. It is made a 1x1 picture of six layers
    # here, seen as each kind a shader can sample: a cube for a cube, an array for an array, flat for the rest.)
    "video_core/renderer_vulkan/vk_texture_cache.cpp": [
        ("    scheduler.Record([dst_image, src_image, aspect_mask, vk_copies](vk::CommandBuffer cmdbuf) {\n", "    scheduler.Record([dst_image, src_image, aspect_mask, vk_copies](vk::CommandBuffer cmdbuf) {\n        nx2_gpu_mark(*cmdbuf, 7);\n"),
        ("namespace Vulkan {", "void nx2_gpu_mark(VkCommandBuffer commands, unsigned long long what);\n\nnamespace Vulkan {"),
        ("namespace Vulkan {", "void nx2_eden_trail(char kind, const u64* hashes, int count);  // (nx2: build/eden-glue/trail.cpp)\nint nx2_eden_trail_each();\nstd::string nx2_eden_trail_peek();\nvoid nx2_eden_trail_text(const std::string& text);\n\nnamespace Vulkan {"),
        ("    null_image = MakeImage(*device, runtime.memory_allocator, info, {});\n    image_handle = *null_image;\n"
         "    for (u32 i = 0; i < Shader::NUM_TEXTURE_TYPES; i++) {\n"
         "        image_views[i] = MakeView(VK_FORMAT_A8B8G8R8_UNORM_PACK32, VK_IMAGE_ASPECT_COLOR_BIT);\n    }\n",
         "    info.type = VideoCommon::ImageType::e2D;  // (nx2)\n    info.size = {1, 1, 1};\n    info.resources.levels = 1;\n    info.resources.layers = 6;\n"
         "    null_image = MakeImage(*device, runtime.memory_allocator, info, {});\n    image_handle = *null_image;\n"
         "    for (u32 i = 0; i < Shader::NUM_TEXTURE_TYPES; i++) {\n"
         "        VkImageViewType kind = VK_IMAGE_VIEW_TYPE_2D;\n        u32 layers = 1;\n"
         "        switch (static_cast<Shader::TextureType>(i)) {\n"
         "        case Shader::TextureType::ColorCube:\n            kind = VK_IMAGE_VIEW_TYPE_CUBE, layers = 6;\n            break;\n"
         "        case Shader::TextureType::ColorArrayCube:\n            kind = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, layers = 6;\n            break;\n"
         "        case Shader::TextureType::ColorArray1D:\n        case Shader::TextureType::ColorArray2D:\n            kind = VK_IMAGE_VIEW_TYPE_2D_ARRAY;\n            break;\n"
         "        default:\n            break;\n        }\n"
         "        image_views[i] = device->GetLogical().CreateImageView({\n"
         "            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,\n            .pNext = nullptr,\n            .flags = 0,\n            .image = image_handle,\n"
         "            .viewType = kind,\n            .format = VK_FORMAT_A8B8G8R8_UNORM_PACK32,\n            .components{},\n"
         "            .subresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers},\n        });\n    }\n"),
        # (<folder>/trail-each: a texture's contents handed to the GPU by themselves too, so a fault is the sending's or the draw's)
        ("        CopyBufferToImage(cmdbuf, src_buffer, vk_image, vk_aspect_mask, was_initialized, vk_copies);\n    });\n",
         "        CopyBufferToImage(cmdbuf, src_buffer, vk_image, vk_aspect_mask, was_initialized, vk_copies);\n    });\n"
         "    if (nx2_eden_trail_each()) {  // (nx2)\n"
         "        scheduler->Record([d = nx2_eden_trail_peek()](vk::CommandBuffer) {\n            nx2_eden_trail('u', nullptr, 0);\n            nx2_eden_trail_text(d);\n        });\n"
         "        scheduler->Flush();\n    }\n"),
    ],
    # (<folder>/trail-each: what a draw has bound, said when it is the draw the GPU gives up on, beside the last draw of the
    # same shaders that went well: build/eden-glue/trail.cpp. Each texture: the kind the shader samples, the view's kind and
    # format and size, Eden's number for it, whether it is Eden's picture of nothing. Each block of constants a stage reads:
    # where, how long, whether it is the game's memory at all.)
    "video_core/renderer_vulkan/pipeline_helper.h": [
        ("namespace Vulkan {", "int nx2_eden_trail_each();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_trail_detail(const char* text);\nint nx2_eden_trial_on();\nvoid nx2_eden_trial_bound(void* view, void* sampler, unsigned sk, unsigned vk, unsigned format, unsigned w, unsigned h, int levels, int layers);\n\nnamespace Vulkan {"),
        ("            guest_descriptor_queue.AddSampledImage(vk_image_view,\n                                                   sampler.HandleFor(image_view, desc.is_depth));\n",
         "            const VkSampler nx2_sampler = sampler.HandleFor(image_view, desc.is_depth);  // (nx2)\n"
         "            if (nx2_eden_trial_on())\n"
         "                nx2_eden_trial_bound((void*)vk_image_view, (void*)nx2_sampler, u32(desc.type), u32(image_view.type), u32(image_view.format), image_view.size.width,\n"
         "                                     image_view.size.height, int(image_view.range.extent.levels), int(image_view.range.extent.layers));\n"
         "            guest_descriptor_queue.AddSampledImage(vk_image_view, nx2_sampler);\n"),
        ("            Sampler& sampler{texture_cache.GetSampler(sampler_id)};\n",
         "            if (nx2_eden_trail_each()) {  // (nx2)\n"
         "                char text[160];\n"
         "                std::snprintf(text, sizeof text, \" tex[sk%u vk%u f%u %ux%ux%u L%d+%d A%d+%d id%u%s%s]\", u32(desc.type), u32(image_view.type),\n"
         "                              u32(image_view.format), image_view.size.width, image_view.size.height, image_view.size.depth,\n"
         "                              int(image_view.range.base.level), int(image_view.range.extent.levels), int(image_view.range.base.layer),\n"
         "                              int(image_view.range.extent.layers), u32(image_view_id.index),\n"
         "                              image_view_id == VideoCommon::NULL_IMAGE_VIEW_ID ? \" (nothing)\" : \"\", image_view.Handle(desc.type) ? \"\" : \" NO VIEW OF THAT KIND\");\n"
         "                nx2_eden_trail_detail(text);\n"
         "            }\n"
         "            Sampler& sampler{texture_cache.GetSampler(sampler_id)};\n"),
    ],
    # (and each texture whose contents are sent to the GPU, said with the draw that follows: a fault may be the sending's)
    "video_core/texture_cache/texture_cache.h": [
        ("        minimum_memory = static_cast<u64>((device_local_memory - mem_threshold) / 2);\n",
         "        minimum_memory = static_cast<u64>((device_local_memory - mem_threshold) / 2);\n"
         "        if (device_local_memory >= 3_GiB && expected_memory < u64(device_local_memory - 512_MiB)) expected_memory = u64(device_local_memory - 512_MiB);  // (nx2: build/patch_262.py)\n"
         "        if (critical_memory < expected_memory + 256_MiB) critical_memory = expected_memory + 256_MiB;\n"),
        ("(!high_priority_mode && must_download)", "(!aggressive_mode && must_download)"),
        # (the limits Eden keeps its textures under: the driver's memory here is a few hundred MB, not the 3.29 GB it says;
        # build/add_budget.py)
        ("        expected_memory = DEFAULT_EXPECTED_MEMORY + 512_MiB;\n        critical_memory = DEFAULT_CRITICAL_MEMORY + 1_GiB;\n        minimum_memory = 0;\n    }\n",
         "        expected_memory = DEFAULT_EXPECTED_MEMORY + 512_MiB;\n        critical_memory = DEFAULT_CRITICAL_MEMORY + 1_GiB;\n        minimum_memory = 0;\n    }\n"
         ""),
        ("    if (total_used_memory > minimum_memory) {\n        RunGarbageCollector();\n    }\n",
         "    nx2_eden_budget(0, total_used_memory, runtime.CanReportMemoryUsage());  // (nx2)\n"
         "    if (total_used_memory > minimum_memory) {\n        RunGarbageCollector();\n    }\n"),
        # (A texture the game may have written since it was sent to the GPU: its memory is summed every eighth frame (every
        # frame in its first sixty, when a game is still loading it), and it is sent again when the sum has changed. Not one the
        # GPU itself has drawn to: the memory isn't what that one holds. build/add_fresh.py)
        ("namespace VideoCommon {", "int nx2_eden_fresh();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_fresh_note(int what, unsigned long long bytes);\nvoid nx2_eden_budget(int which, unsigned long long used, int reported);\nunsigned long long nx2_eden_clock();\nvoid nx2_eden_cost(int what, unsigned long long since, unsigned long long bytes);\nunsigned long long nx2_eden_sum(const void* data, unsigned long long size);\nunsigned long long nx2_eden_sum_some(const void* data, unsigned long long size);\nvoid nx2_eden_gpu_memory(void* manager);\nunsigned nx2_eden_frame();\nvoid nx2_eden_layout(unsigned long long at, int linear, unsigned pitch, unsigned block_height, unsigned block_depth, unsigned width, unsigned height, unsigned long long bytes);\n\nnamespace VideoCommon {"),
        ("void TextureCache<P>::RefreshContents(Image& image, ImageId image_id) {\n",
         "void TextureCache<P>::RefreshContents(Image& image, ImageId image_id) {\n"
         "    nx2_eden_gpu_memory(gpu_memory);  // (nx2: build/add_movie3.py)\n"
         "    nx2_eden_layout(image.cpu_addr, image.info.type == ImageType::Linear, image.info.pitch, image.info.block.height, image.info.block.depth,\n"
         "                    image.info.size.width, image.info.size.height, image.guest_size_bytes);\n"
         "    if (image.guest_size_bytes && False(image.flags & (ImageFlagBits::CpuModified | ImageFlagBits::GpuModified)) && nx2_eden_fresh()) {  // (nx2)\n"
         "        struct Seen {\n            GPUVAddr at;\n            u32 size;\n            u64 tick;\n            u64 sum;\n            u64 some;\n"
         "            u64 whole_tick;\n            bool whole_known;\n            u32 calm;\n            u64 hot;\n        };\n"
         "        static std::unordered_map<u32, Seen> seen;\n"
         "        Seen& s = seen[image_id.index];\n"
         "        const bool same = s.at == image.gpu_addr && s.size == image.guest_size_bytes;\n"
         "        const u64 nx2_age = frame_tick - image.allocation_tick;\n"
         "        const bool big = image.guest_size_bytes >= 256 * 1024;\n"
         "        bool due = !same;\n"
         "        if (same && s.tick != frame_tick) {\n"
         "            const u64 since = frame_tick - s.tick;\n"
         "            if (frame_tick < s.hot || nx2_eden_fresh() == 2) {\n                due = true;\n"
         "            } else if (nx2_age < 64) {\n                due = s.tick < image.allocation_tick || since >= std::max<u64>(1, s.tick - image.allocation_tick);\n"
         "            } else {\n                due = since >= (big ? (s.calm >= 16 ? 16u : 8u) : (8u << (s.calm >= 24 ? 3 : s.calm >= 8 ? 2 : s.calm / 4)));\n            }\n"
         "        }\n"
         "        if (due) {\n"
         "            const u8* const p = gpu_memory->IsContinuousRange(image.gpu_addr, image.guest_size_bytes) ? gpu_memory->GetPointer<u8>(image.gpu_addr) : nullptr;\n"
         "            if (p) {\n                const unsigned long long nx2_t = nx2_eden_clock();\n"
         "                const u64 some = big ? nx2_eden_sum_some(p, image.guest_size_bytes) : 0;\n"
         "                bool nx2_changed = same && big && some != s.some;\n"
         "                const bool whole = !nx2_changed && (!same || !big || !s.whole_known || frame_tick - s.whole_tick >= 128 || nx2_eden_fresh() == 2);\n"
         "                u64 sum = s.sum;\n"
         "                if (whole) {\n                    sum = nx2_eden_sum(p, image.guest_size_bytes);\n"
         "                    if (same && s.whole_known && sum != s.sum) nx2_changed = true;\n                }\n"
         "                if (nx2_changed) {\n"
         "                    if (True(image.flags & ImageFlagBits::Tracked)) UntrackImage(image, image_id);  // (as when a write is heard of)\n"
         "                    image.flags |= ImageFlagBits::CpuModified;\n"
         "                    nx2_eden_fresh_note(3, image.guest_size_bytes);\n                }\n"
         "                s = Seen{image.gpu_addr, image.guest_size_bytes, frame_tick, sum, some, whole ? frame_tick : s.whole_tick, whole ? true : (same && !nx2_changed && s.whole_known),\n"
         "                         same && !nx2_changed ? s.calm + 1 : 0, nx2_changed ? frame_tick + 30 : (same ? s.hot : 0)};\n"
         "                nx2_eden_cost(1, nx2_t, whole ? image.guest_size_bytes : image.guest_size_bytes / 64);\n"
         "            }\n        }\n    }\n"),
        ("namespace VideoCommon {", "int nx2_eden_trail_each();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_trail_detail(const char* text);\n\nnamespace VideoCommon {"),
        ("    const std::span<u8> mapped_span = staging.mapped_span;\n    const GPUVAddr gpu_addr = image.gpu_addr;\n",
         "    const std::span<u8> mapped_span = staging.mapped_span;\n    const GPUVAddr gpu_addr = image.gpu_addr;\n"
         "    if (nx2_eden_trail_each()) {  // (nx2)\n"
         "        char text[200];\n"
         "        std::snprintf(text, sizeof text, \" upload[%ux%ux%u f%u kind%u L%d A%d at %llx %u bytes%s%s]\", image.info.size.width, image.info.size.height,\n"
         "                      image.info.size.depth, u32(image.info.format), u32(image.info.type), int(image.info.resources.levels),\n"
         "                      int(image.info.resources.layers), static_cast<unsigned long long>(gpu_addr), u32(image.guest_size_bytes),\n"
         "                      True(image.flags & ImageFlagBits::AcceleratedUpload) ? \" accelerated\" : \"\",\n"
         "                      True(image.flags & ImageFlagBits::Converted) ? \" converted\" : \"\");\n"
         "        nx2_eden_trail_detail(text);\n"
         "    }\n"),
        # (timed: build/add_movie2.py)
        ("void TextureCache<P>::UploadImageContents(Image& image, StagingBuffer& staging) {\n", "void TextureCache<P>::UploadImageContents(Image& image, StagingBuffer& staging) {\n"
         "    struct Nx2Time5 {\n        unsigned long long since = nx2_eden_clock();\n        ~Nx2Time5() {\n            nx2_eden_cost(5, since, 0);\n        }\n    } nx2_time;\n"),
    ],
    "video_core/renderer_vulkan/vk_graphics_pipeline.cpp": [
        ("namespace Vulkan {", "int nx2_eden_trail_each();  // (nx2: build/eden-glue/trail.cpp)\nvoid nx2_eden_trail_detail(const char* text);\n\nnamespace Vulkan {"),
        ("    const auto& regs{maxwell3d->regs};\n    const bool via_header_index{regs.sampler_binding == Maxwell::SamplerBinding::ViaHeaderBinding};\n    const auto config_stage{[&](size_t stage) LAMBDA_FORCEINLINE {\n",
         "    const auto& regs{maxwell3d->regs};\n    const bool via_header_index{regs.sampler_binding == Maxwell::SamplerBinding::ViaHeaderBinding};\n"
         "    if (nx2_eden_trail_each()) {  // (nx2)\n"
         "        for (size_t stage = 0; stage < 5; stage++)\n"
         "            for (u32 k = 0; k < 18; k++) {\n"
         "                if (!((enabled_uniform_buffer_masks[stage] >> k) & 1)) continue;\n"
         "                const auto& cb = maxwell3d->state.shader_stages[stage].const_buffers[k];\n"
         "                char text[120];\n"
         "                std::snprintf(text, sizeof text, \" cb[stage %u block %u: %s at %llx, %u bytes%s]\", u32(stage), k, cb.enabled ? \"on\" : \"OFF\",\n"
         "                              static_cast<unsigned long long>(cb.address), cb.size,\n"
         "                              cb.enabled && !gpu_memory->GpuToCpuAddress(cb.address).has_value() ? \", NOT THE GAME'S MEMORY\" : \"\");\n"
         "                nx2_eden_trail_detail(text);\n"
         "            }\n"
         "    }\n"
         "    const auto config_stage{[&](size_t stage) LAMBDA_FORCEINLINE {\n"),
    ],
    "video_core/renderer_vulkan/vk_swapchain.cpp": [
        ("    image_view_format = VK_FORMAT_B8G8R8A8_UNORM;", "    image_view_format = VK_FORMAT_R8G8B8A8_UNORM;  // (nx2: the console's own order)"),
    ],
    "core/hle/service/nvdrv/devices/nvhost_gpu.cpp": [
        ("        program_id = session->process->GetProgramId();", "        program_id = 0;  // (nx2: there is no emulated process to ask)", 2),
    ],
    "core/hle/service/nvdrv/core/container.cpp": [
        ("namespace Service::Nvidia::NvCore {", "namespace Core::Memory {\nclass Memory;\n}\nCore::Memory::Memory* nx2_eden_memory();  // (nx2: build/eden-glue/system.cpp)\n\nnamespace Service::Nvidia::NvCore {"),
        ("auto* memory_interface = &process->GetMemory();", "auto* memory_interface = nx2_eden_memory();  // (nx2: the game's memory is the process's own)"),
        ("    if (process->IsApplication()) {", "    if (false && process->IsApplication()) {  // (nx2: there is no emulated process to ask)"),
    ],
}


def main():
    for name, changes in CHANGES.items():
        text = (SRC / name).read_text(encoding="utf-8")
        for change in changes:
            old, new, times = change if len(change) == 3 else (*change, 1)
            if text.count(old) != times:
                sys.exit(f"{name}: what is to be changed is there {text.count(old)} times, not {times}: {old!r}\n(Eden's file isn't as this tool knows it)")
            text = text.replace(old, new)
        out = OVER / name
        out.parent.mkdir(parents=True, exist_ok=True)
        if not out.is_file() or out.read_text(encoding="utf-8") != text:
            out.write_text(text, encoding="utf-8")
        print(f"{out.relative_to(ROOT)}: {len(changes)} change(s)")


if __name__ == "__main__":
    main()
