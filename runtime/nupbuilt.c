// SPDX-License-Identifier: MIT
#ifdef NX2_BUILT_NUP
#include <stdio.h>
#include <string.h>
#include "nupbuilt.h"

Nx2Module nx2_modules[NX2_BUILT_MAX_MODULES];
Nx2Image nx2_images[NX2_BUILT_MAX_MODULES];
unsigned nx2_module_count;
const int nx2_whole = 1;
const volatile Nx2BuiltConfig nx2_built_config = {.marker = NX2_TEMPLATE_CONFIG};

static FILE *file;
static Nx2BuiltHeader header;

bool nx2_open_built_modules(void) {
    file = fopen(nx2_at("modules.bin"), "rb");
    if (!file || fread(&header, sizeof header, 1, file) != 1 ||
        header.magic != NX2_BUILT_MAGIC || !header.count || header.count > NX2_BUILT_MAX_MODULES) return false;
    for (u32 i = 0; i < header.count; i++) {
        const Nx2BuiltModule *m = &header.modules[i];
        if (m->offset < sizeof header || m->nsvcs > NX2_BUILT_MAX_SVCS || m->image_size > (256u << 20) ||
            m->ro_off > m->data_off || m->data_off > m->image_size || m->image_size > m->end ||
            !memchr(m->name, 0, sizeof m->name)) return false;
        nx2_modules[i] = (Nx2Module){
            .name = m->name, .data_off = m->data_off, .end = m->end, .mod0 = m->mod0,
            .dynamic = m->dynamic, .module_object = m->module_object, .dynsym = m->dynsym,
            .nsyms = m->nsyms, .dynstr = m->dynstr, .dynstr_size = m->dynstr_size,
        };
        nx2_images[i] = (Nx2Image){
            .image_size = m->image_size, .text_size = m->text_size, .ro_off = m->ro_off,
            .ro_size = m->ro_size, .svcs = m->svcs, .nsvcs = m->nsvcs,
        };
    }
    nx2_module_count = header.count;
    return true;
}

bool nx2_read_built_image(unsigned index, void *out, size_t size) {
    return index < header.count && size == header.modules[index].image_size &&
           fseeko(file, (off_t)header.modules[index].offset, SEEK_SET) == 0 && fread(out, 1, size, file) == size;
}

void nx2_close_built_modules(void) {
    if (file) fclose(file);
    file = NULL;
}
#endif
