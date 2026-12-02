// The Vulkan memory allocator's own code: one file of a program says VMA_IMPLEMENTATION before its header, and Eden leaves that to
// whatever program it is built into (its Qt and Android front ends each do it). Here, this file.
#define VMA_IMPLEMENTATION
#include "video_core/vulkan_common/vma.h"
