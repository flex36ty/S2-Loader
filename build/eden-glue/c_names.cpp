// The plain C functions Eden's graphics core calls that the console's libraries haven't: POSIX's, the loader's, and FFmpeg's
// (build/eden-shim declares them). Each does the least that keeps the caller right: memory asked of the heap, a thread's name and
// priority taken and dropped, "the Vulkan library" found in the program itself, and FFmpeg's own library for films.
#include <cstdlib>
#include <cstring>
#include <pwd.h>
#include <sys/mman.h>
#include <vulkan/vulkan.h>
extern "C" {
#include <libavcodec/avcodec.h>
}
#include "posix_more.h"

extern "C" {
// (Eden is compiled with Vulkan's own prototypes left out, since it asks for every function by name; this one is the way in)
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name);

// ---- memory by pages: of the heap, zeroed (nothing here is shared or mapped twice)
void *mmap(void *, size_t length, int, int, int, off_t) {
    void *room = aligned_alloc(0x1000, (length + 0xFFF) & ~size_t{0xFFF});
    if (!room) return MAP_FAILED;
    std::memset(room, 0, length);
    return room;
}
int munmap(void *address, size_t) {
    std::free(address);
    return 0;
}
int mprotect(void *, size_t, int) { return 0; }
int madvise(void *, size_t, int) { return 0; }

// ---- threads: named and ranked by the console's own means, later; taken as done
int sched_get_priority_max(int) { return 0; }
int sched_get_priority_min(int) { return 0; }
int pthread_setschedparam(pthread_t, int, const struct sched_param *) { return 0; }
int pthread_setname_np(pthread_t, const char *) { return 0; }

// ---- "a library opened by name": Eden opens the system's Vulkan so and asks it for one function. The console's Vulkan is
// linked into the program, so any library asked for is this program, and that function is the one linked in.
static int the_program;
void *dlopen(const char *, int) { return &the_program; }
int dlclose(void *) { return 0; }
void *dlsym(void *, const char *name) {
    if (name && !std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<void *>(&vkGetInstanceProcAddr);
    return nullptr;
}

// ---- the user's folder, which Eden keeps its files under: a folder of the port's on the card
// (which folder: the port says, a folder in the game's own, so that one game's log and caches aren't another's)
static char home[256] = "sdmc:/switch/nuplauncher/data/eden";
void nx2_eden_home(const char *folder) {
    std::strncpy(home, folder, sizeof home - 1);
    home[sizeof home - 1] = 0;
}
struct passwd *getpwuid(uid_t) {
    static char name[] = "nx2";
    static struct passwd user;
    user.pw_name = name, user.pw_dir = home;
    return &user;
}

// ---- FFmpeg: the real one is linked in now (devkitPro's switch-ffmpeg; build/add_movie.py), so nothing stands in for it here.
// (but for this one, which the real library has only in its headers, where Eden's stand-in header declares a function)
char *av_make_error_string(char *buffer, size_t size, int) {
    if (buffer && size) std::strncpy(buffer, "a decoder's error", size - 1), buffer[size - 1] = 0;
    return buffer;
}

}  // extern "C"
