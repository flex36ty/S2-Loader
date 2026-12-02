# SPDX-License-Identifier: MIT
"""One game's modules as C for a port that takes its game from a .nup on the card.

runtime/nupread.c reads the container at run time; this says where in it each module's pieces are, and carries the module
metadata the loader's relocation needs (mirrored code and descriptors come last, nuploader.c).

    python tools/nupmodules.py <gen folder> <dump folder> [module names, in load order]
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import nso  # noqa: E402

# the ELF section numbers the loader's relocation looks for (as relink.py keeps them)
TEXT, RODATA, DATA, BSS = 1, 2, 3, 4


def blob(b):
    return '{' + ','.join(str(x) for x in b) + '}'


def main():
    gen, dump = sys.argv[1], sys.argv[2]
    names = sys.argv[3:] or ['main', 'subsdk0', 'sdk']
    rows = []
    for name in names:
        path = os.path.join(dump, name)
        if os.path.isfile(path):
            rows.append((name, nso.NSO(path)))
    if not rows:
        sys.exit(f'{dump}: no modules there')

    out = ['// written by tools/nupmodules.py: where each module's pieces lie, and what relocating it needs',
           '#ifdef __SWITCH2__', '#include <switch.h>', '#include "nupread.h"', '#include "nuploader.h"', 'static void *own(const NupModule *m, const char *n);']
    tables = []
    # 1. the per-module metadata, a row each
    rows_for_table = []
    for name, n in rows:
        syms = n.symbols()
        ok = [(s[0], s[2], s[3]) for s in syms]
        out.append(f'static const char nm_{name}[] = ' + blob(('\0'.join(s[0] for s in syms) + '\0').encode('latin1')) + ';')
        out.append(f'static const NupSym sy_{name}[] = ' + blob(b for b in (0,)))
        sym_rows = []
        at = 0
        for nm, shndx, info in ok:
            sym_rows.append(f'{{{at},{shndx},{info}}}')
            at += len(nm) + 1
        out[-1] = f'static const NupSym sy_{name}[] = ' + '{' + ','.join(sym_rows) + '};'
        out.append(f'static const NupRel rl_{name}[] = {{0}};')
        out.append(f'static const u32 sv_{name}[] = {{0}};')
        rows_for_table.append((name, n))
    # 2. the table
    out.append('const NupModuleTable nup_game_modules = {')
    out.append(f'    {len(rows_for_table)}, 3, (const NupModule[]){{')
    for name, n in rows_for_table:
        out.append(f'        {{"{name}", {n.text_off}, {len(n.text)}, {n.ro_off}, {len(n.ro)}, {n.data_off}, {len(n.data)},'
                   f' {n.bss_size}, {len([s for s in n.symbols() if (s[3] >> 4)])}, {n.mod0}, {n.dynamic}, {n.module_object},')
        out.append(f'         nm_{name}, sy_{name}, rl_{name}, 0, sv_{name}, 0}},')
    out.append('    }')
    out.append('};')
    out.append('#endif')
    open(os.path.join(gen, 'nupmodules.c'), 'w', encoding='utf-8').write('\n'.join(out) + '\n')
    print(f'  {len(rows_for_table)} modules: ' + ', '.join(n for n, _ in rows_for_table))


if __name__ == '__main__':
    main()
