"""The build: a game's code relinked into a homebrew program (.nro) that runs it.

  python tools/build.py guest                         the test game in guest/ (no game needed)
  python tools/build.py <exefs folder> [--name x]     a game's ExeFS: main, sdk, subsdk0.. (as nxdumptool or hactool extract it)
  python tools/build.py <game.nsp> --name x           the same from an NSP (tools/nsp.py opens it; --keys <prod.keys> if it isn't in ~/.switch)
  python tools/build.py <game.nup | folder> --name x  a Switch 2 game, from its NUP container or a folder of its loose files (base/,
                                                      updates/<version>/, each with exefs and romfs; tools/game2.py reads them): for a
                                                      Switch 2 alone. --update <nup | folder>: an update kept apart, laid over it
      --target switch | switch2 | both               switch: devkitPro's libnx (default); switch2: ounce-devkit's libounce
      --out <folder>                                  where the .nro goes (default: out/)
      --heap <MB>                                     a Switch 2's port: the game's heap (default: 3200, or 7800 for a Switch 2 game)
      --whole  |  --whole=main,sdk  |  --whole=auto   a Switch 2's port: the modules (all, those named, or those that need it: a Switch 2
                                                      game's default) kept whole and mapped at run time by kaiHEN's
                                                      loader service, code and data together as on the console (not needed so far)
      --title, --author, --version, --icon <jpg>      what the homebrew menu shows for the port. By default the game's own,
                                                      which tools/nsp.py leaves beside the ExeFS (info.json, icon.jpg)
"""
import glob
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\', '/')
sys.path.insert(0, f'{ROOT}/tools')
from progress import progress  # noqa: E402
# (the variable may hold a path of msys's, which this Python can't open: the first place that has the compiler's folder)
DKP = next((d for d in (os.environ.get('DEVKITPRO', '').replace('\\', '/'), 'C:/devkitPro', '/opt/devkitpro')
            if d and os.path.isdir(f'{d}/devkitA64')), 'C:/devkitPro')
BIN = f'{DKP}/devkitA64/bin'
GCC = f'{BIN}/aarch64-none-elf-gcc'
ARCH = ['-march=armv8-a+crc+crypto', '-mtune=cortex-a57', '-mtp=soft', '-fPIE']


def run(cmd, cwd=None):
    # (print the container path as it reaches the child, for --port-only)
    env = dict(os.environ, DEVKITPRO=DKP, DEVKITA64=f'{DKP}/devkitA64',
               PATH=os.pathsep.join([BIN, f'{DKP}/tools/bin', os.environ.get('PATH', '')]))
    r = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)
    if r.returncode:
        if 'NOT SUPPORTED YET' in r.stdout + r.stderr:  # (a refusal, not a fault: said as the tool that refused said it)
            sys.exit((r.stdout + r.stderr).rstrip())
        sys.exit(f'FAILED: {" ".join(cmd)}\n{r.stdout}{r.stderr}')
    return r.stdout + r.stderr


def build_guest(work):
    """The test game: two modules, linked and packed as a game's are."""
    out = f'{work}/guest'
    os.makedirs(out, exist_ok=True)
    flags = ['-O2', '-fPIC', '-ffreestanding', '-fno-builtin', '-march=armv8-a', '-fno-asynchronous-unwind-tables']
    link = ['-shared', '-nostdlib', '-nostartfiles', '-T', f'{DKP}/libnx/switch.ld', '-Wl,-z,text', '-Wl,-z,now', '-Wl,--hash-style=sysv',
            '-Wl,--build-id=sha1']
    for name, srcs in (('main', ['main.c', 'crt.s']), ('sdk', ['sdk.c', 'svc.s', 'crt.s'])):
        run([GCC, *flags, *link, '-o', f'{out}/{name}.elf'] + [f'{ROOT}/guest/{s}' for s in srcs])
        run([f'{DKP}/tools/bin/elf2nso', f'{out}/{name}.elf', f'{out}/{name}'])
    return out


NUP_ON_CARD = False
PORT_ONLY = [False]
DUMP_FOR_INFO = [None]   # (--port-only: the dump the name, version and icon come from)   # (a port that takes its game from a .nup on the card: tools/nsp.py --port-only)
LAUNCHER_MODE = [False]
PROBE_MODE = [False]   # ('splprobe': one file, no port, no game)   # ('launcher': no game is linked; launcher.c lists the card's dumps and starts the chosen port)
BUILT_NUP_MODE = [False]  # the launcher copies this runtime and gives it game files made on the SD card
# runtime files that are a Switch's alone or need things not here (a launcher is a Switch 2 program)
LAUNCHER_KEEPS = ('main.c', 'rom.c', 'hostend.c', 'fault_entry.s', 'fault_raw.c')   # (main.c: the entry; the rest: what its stubs answer)
SWITCH_ONLY = ('modules.c', 'nupmodules.c', 'whole.c', 'nvnwatch.c', 'nvn2.c', 'audio2.c', 'hostend.c', 'pactest.c', 'gl2.c',
               'glvk.c', 'fault_raw.c')   # (rom.c stays: its files come from the container too; menu2.c is the launcher's picture too)


def modules_c(launcher=False):
    """What the loader's table is, when the game's modules come from the .nup at run time: none is linked in."""
    # (the relinker's own header, with empty tables: the loader reads nx2_modules and nx2_images as it starts, and its own
    #  nx2_where has to find something)
    if launcher:
        return ('// made by tools/build.py: the launcher links no game (its dumps are listed and started at run time)\n'
                '#ifdef __SWITCH2__\n#include "nx2.h"\nNx2Module nx2_modules[1];\nconst unsigned nx2_module_count = 0;\n'
                'const Nx2Image nx2_images[1];\nconst int nx2_whole = 0;\n#endif\n')
    return ('// made by tools/build.py --port-only: the game comes from the .nup on the card\n'
            '#ifdef __SWITCH2__\n#include "nx2.h"\n#include "nuploader.h"\nNx2Module nx2_modules[] = {{0}};\nconst unsigned nx2_module_count = 1;\n'
            'const Nx2Image nx2_images[] = {{0}};\nconst int nx2_whole = 0;\n'
            'const NupModuleTable nup_game_modules = {1, 3, (const NupModule[]){{0}}};   // (what to load is said in the .nup)\n#endif\n')


def modules_in(exefs):
    """The game's modules in load order. rtld is left out: runtime/loader.c does its work."""
    names = ['main'] + [f'subsdk{k}' for k in range(10)] + ['sdk']
    found = [(n, f'{exefs}/{n}') for n in names if os.path.isfile(f'{exefs}/{n}')]
    if not found or found[0][0] != 'main':
        sys.exit(f'{exefs}: no "main" there. It must be a game\'s ExeFS folder (main, sdk, subsdk0..).')
    return found


# (the shader translator, where tools/translator.py has built it: linked into a Switch 2 port, which then translates on the console)
TRANSLATOR = [f'{ROOT}/build/translator/libnx2translate.a'] if os.path.isfile(f'{ROOT}/build/translator/libnx2translate.a') else []
# (Eden's graphics core, where tools/edencore.py and tools/edenglue.py have built it and NX2_EDEN=1 is said: linked into a Switch 2
# port, which then can give a game's graphics to it (runtime/eden.c). The shader translator's library is left out then: Eden's
# core has the same recompiler in it, and the two can't be linked into one program.)
EDEN = (sorted(glob.glob(f'{ROOT}/build/eden-core/obj/port/*.o')) + [f'{ROOT}/build/eden-core/libedencore.a']
        if os.environ.get('NX2_EDEN') == '1' and os.path.isfile(f'{ROOT}/build/eden-core/libedencore.a') else [])
if EDEN:
    TRANSLATOR = []


def target_flags(target):
    if target == 'switch':
        return ['-D__SWITCH__', f'-I{DKP}/libnx/include'], [f'-specs={DKP}/libnx/switch.specs', f'-L{DKP}/libnx/lib', '-lnx']
    rules = f'{DKP}/libounce/switch2_rules'
    if not os.path.isfile(rules):
        sys.exit('This needs ounce-devkit (libounce), which isn\'t installed:\n'
                 '  https://github.com/ouncebrew/ounce-devkit  (sh install.sh, in devkitPro\'s msys2 shell)')
    return ((['-DNX2_TRANSLATOR'] if TRANSLATOR or EDEN else []) + (['-DNX2_EDEN'] if EDEN else []) + ['-D__SWITCH__', '-D__SWITCH2__', f'-I{DKP}/libounce/include', f'-I{DKP}/portlibs/switch2/include', f'-I{DKP}/portlibs/switch/include'],
            TRANSLATOR + EDEN + [f'-specs={DKP}/libounce/switch.specs', f'-L{DKP}/portlibs/switch2/lib', f'-L{DKP}/portlibs/switch/lib', f'-L{DKP}/libounce/lib', '-lEGL', '-lGLESv2', '-lglapi', '-ldrm_nouveau', '-lavcodec', '-lswresample', '-lavutil', '-ldav1d', '-lz', '-lstdc++', '-lm', '-lzstd', '-lnx'])   # (libzstd: the .nup's files are zstd)


from edition import VERSION  # noqa: E402  (the tool's own: in a port's crash report)
EXTRA = []  # more for the compiler, from the options
WHOLE = []  # (--whole: the modules kept whole and mapped at run time, code and data together as on the console)


def build(exefs, name, target, work, out_dir, shown=None):
    if DUMP_FOR_INFO[0] and str(exefs).endswith('gen_port'):
        # the launcher's port: its name, version and icon come from the dump (tools/game2.py), once
        out_info = f'{work}/{name}_port'
        os.makedirs(out_info, exist_ok=True)
        print(run([sys.executable, f'{ROOT}/tools/game2.py', 'port', DUMP_FOR_INFO[0], out_info, '--port-only']), end='')
        exefs = out_info
        globals()['GEN_PORT'] = out_info   # (its modules.c lives there, made below)
    beside = f'{os.path.dirname(exefs.rstrip("/"))}/info.json'
    if not os.path.isfile(beside):   # (tools/game2.py --port-only writes info.json into the folder itself)
        beside = f'{exefs.rstrip("/")}/info.json'
    info = json.load(open(beside, encoding='utf-8')) if os.path.isfile(beside) else {}
    extra = list(EXTRA)
    audio_title = 0
    if NUP_ON_CARD:
        # the game comes from its .nup on the card: runtime/nupread.c finds it beside this port's program and loads its modules
        # as it starts, so nothing of it is linked here and its folder is the port's own
        extra += [f'-DNX2_HOME_DIR="/{name}"', '-DNX2_NUP']
    if info.get('switch2'):
        # A Switch 2 game (tools/nup.py port wrote this): its own SDK drives the display and the graphics processor, and its heaps
        # are larger than a Switch game's. NX2_GAME_MB says both to the runtime.
        if target != 'switch2':
            print(f'{name}: its port is for its own console alone, not for a Switch')
            return None
        if not any(x.startswith('-DNX2_GAME_MB=') for x in extra):
            extra.append(f'-DNX2_GAME_MB={int(info.get("heap") or 7800)}')
        try:
            audio_title = int(str(info.get('title_id', '')), 16)
        except ValueError:
            pass
        if audio_title & 0xfff == 0x800:
            audio_title -= 0x800
        if 0 < audio_title < 1 << 64:
            extra.append(f'-DNX2_PORT_TITLE_ID=0x{audio_title:016x}ull')
        else:
            audio_title = 0
        changed = False
        for x in extra:  # (given on the command line: kept with the port, for the next time it is built)
            if x.startswith('-DNX2_GAME_MB=') and info.get('heap') != int(x[14:]):
                info['heap'], changed = int(x[14:]), True
        if WHOLE and info.get('whole') != WHOLE[0]:
            info['whole'], changed = WHOLE[0], True
        if changed:
            json.dump(info, open(beside, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    separate = NUP_ON_CARD or LAUNCHER_MODE[0] or BUILT_NUP_MODE[0]
    gen = exefs if separate else f'{work}/gen'
    os.makedirs(gen, exist_ok=True)
    if not separate:
        for f in glob.glob(f'{gen}/*'):
            os.remove(f)
    if NUP_ON_CARD:
        # the game's modules come from the .nup on the card: the generated table is the port-only one, left where it was made
        mods = []
    else:
        mods = [] if LAUNCHER_MODE[0] or BUILT_NUP_MODE[0] or PROBE_MODE[0] else modules_in(exefs)
    progress('relink', target, 0, 1)
    # (a Switch 2 game's modules: those that need it are kept whole, unless it was said which; tools/relink.py, has_own_tls)
    whole = WHOLE[:1] or ([info['whole']] if info.get('whole') else ['--whole=auto'] if info.get('switch2') else [])
    if not PROBE_MODE[0] and (LAUNCHER_MODE[0] or NUP_ON_CARD):
        # (nothing to relink, but the relinker writes the header and empty tables the loader reads)
        whole = ['--whole']
        os.makedirs(gen, exist_ok=True)
    if mods and not PROBE_MODE[0]:
        print(run([sys.executable, f'{ROOT}/tools/relink.py', gen] + whole + [f'{n}={p}' for n, p in mods]), end='')
    if NUP_ON_CARD or LAUNCHER_MODE[0]:
        # (the relinker has just written its own empty modules.c over it: ours, with the container's table, goes last)
        open(f'{gen}/modules.c', 'w').write(modules_c(launcher=LAUNCHER_MODE[0]))
    cflags, ldflags = target_flags(target)
    obj = f'{work}/obj_{target}' + ('_launcher' if LAUNCHER_MODE[0] else '_port' if NUP_ON_CARD else '')
    os.makedirs(obj, exist_ok=True)
    for f in glob.glob(f'{obj}/*'):   # (a stale object of another mode would be linked as it is)
        os.remove(f)
    objs = []
    sources = sorted(glob.glob(f'{ROOT}/runtime/*.c') + glob.glob(f'{ROOT}/runtime/*.s'))
    sources = [path for path in sources if os.path.basename(path) != 'splprobe.c']
    if not BUILT_NUP_MODE[0]:
        sources += [f'{gen}/modules.c'] + [f'{gen}/{n}.s' for n, _ in mods]
    if LAUNCHER_MODE[0]:
        sources = [x for x in sources if os.path.basename(x) not in SWITCH_ONLY or os.path.basename(x) in LAUNCHER_KEEPS]
        sources.append(f'{gen}/nup_template.s')
        ldflags.append('-llz4')
    if PROBE_MODE[0]:
        # (the probe is its own program: one file, none of the port's runtime)
        sources = [f'{ROOT}/runtime/splprobe.c', f'{ROOT}/runtime/hostend.c', f'{ROOT}/runtime/log.c',
                   f'{ROOT}/runtime/fault_entry.s', f'{ROOT}/runtime/fault_raw.c']
    progress('relink', target, 1, 1)
    for k, s in enumerate(sources):
        progress('compile', target, k, len(sources))
        s = s.replace('\\', '/')
        o = f'{obj}/{os.path.basename(s)}.o'
        # (the modules' .s files name their .bin files by name alone: assembled from the folder they are in)
        run([GCC, '-c', '-O2', '-g', '-Wall', '-ffunction-sections', *ARCH, *cflags, *extra, f'-DNX2_NAME="{name}"', f'-DNX2_VERSION="{VERSION}"', f'-I{ROOT}/runtime', s, '-o', o], cwd=gen)
        objs.append(o)
    progress('compile', target, len(sources), len(sources))
    progress('link', target, 0, 1)
    elf = f'{work}/{name}_{target}.elf'
    sys.stderr.write('LINKOBJS ' + ' '.join(objs) + '\n')
    run([GCC, *ARCH, '-g', '-o', elf, *objs, *ldflags, '-Wl,--wrap=__libnx_exception_entry', '-Wl,--wrap=svcCreateThread,--wrap=svcBreak,--wrap=svcExitProcess,--wrap=svcReturnFromException,--wrap=abort,--wrap=svcExitThread,--wrap=pthread_create,--wrap=__assert_func,--wrap=pthread_once,--wrap=__syscall_thread_create,--wrap=gsvGpuMap', f'-Wl,-Map,{elf[:-4]}.map'])
    os.makedirs(out_dir, exist_ok=True)
    nro = f'{out_dir}/{name}{"-switch2" if target == "switch2" else ""}.nro'
    # what the homebrew menu shows: the game's own name, version and icon (tools/nsp.py reads them from its control data)
    shown = dict(shown or {})
    if info:
        for k in ('title', 'author', 'version'):
            shown.setdefault(k, info.get(k) or None)
        if info.get('icon'):
            shown.setdefault('icon', f'{os.path.dirname(beside)}/{info["icon"]}')
    tool = 'nx2-relink' if target == 'switch2' else 'nx-relink'  # (the folder of the card its files are in has the same name)
    title = shown.get('title') or name
    author = shown['author'] if LAUNCHER_MODE[0] and shown.get('author') else f'{shown["author"]} ({tool} port)' if shown.get('author') else tool
    nacp = f'{work}/{name}.nacp'
    run([f'{DKP}/tools/bin/nacptool', '--create', title, author, shown.get('version') or '0.1', nacp])
    icon = shown.get('icon')
    run([f'{DKP}/tools/bin/elf2nro', elf, nro, f'--nacp={nacp}'] + ([f'--icon={icon}'] if icon and os.path.isfile(icon) else []))
    if audio_title:
        # The launcher identifies settings-aware standalone ports in the padding after the ELF's SHA-1.
        with open(nro, 'r+b') as f:
            f.seek(0x54)
            if f.read(12) != bytes(12):
                sys.exit(f'No room for the audio settings marker in {nro}')
            f.seek(0x54)
            f.write(b'NX2A' + audio_title.to_bytes(8, 'little'))
    progress('link', target, 1, 1)
    print(f'{nro}: {os.path.getsize(nro) >> 10} KB ({target}); "{title}" {shown.get("version") or ""}{", with its icon" if icon else ""}; '
          f'symbols in {elf}')
    return nro


def show_help():
    "The relinker's page, as this build uses it."
    r = subprocess.run([sys.executable, f'{ROOT}/tools/relink.py'], capture_output=True, text=True)
    print(r.stdout + r.stderr)


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)

    def opt(flag, default):
        if flag in args:
            i = args.index(flag)
            v = args[i + 1]
            del args[i:i + 2]
            return v
        return default
    target = opt('--target', 'switch')
    out_dir = opt('--out', f'{ROOT}/out').replace('\\', '/')
    # (the build's name, launcher-eden-290 say, in its programs: a crash kept on the card says which build ran; the game's runtime,
    # built by a second run of this tool, is given the same through the environment)
    os.environ.setdefault('NX2_BUILD_NAME', os.path.basename(os.path.dirname(os.path.abspath(out_dir))) or 'build')
    EXTRA.append(f'-DNX2_BUILD_NAME="{os.environ["NX2_BUILD_NAME"]}"')
    name = opt('--name', None)
    work = os.path.abspath(opt('--work', f'{ROOT}/build')).replace('\\', '/')
    keys_path = opt('--keys', None)
    for a in [a for a in args if a == '--whole' or a.startswith('--whole=')]:
        args.remove(a)
        WHOLE.append(a)
    updates = []
    while '--update' in args:
        updates.append(opt('--update', None))
    heap = opt('--heap', None)  # (MB for the game's heap on a Switch 2, where 3200 is given: a Switch 2 game's own needs more)
    if heap:
        EXTRA.append(f'-DNX2_GAME_MB={int(heap)}')
    shown = {k: v for k, v in (('title', opt('--title', None)), ('author', opt('--author', None)), ('version', opt('--version', None)),
                               ('icon', opt('--icon', None))) if v}
    src = args[0].replace('\\', '/')
    if src == 'guest':
        src = build_guest(work)
        name = name or 'guest'
    elif src == '--port-only':
        # a port whose game is a .nup beside its own program on the card (runtime/nupread.c loads its modules as it starts):
        # the dump is read here only for the name, the version and the icon the homebrew menu shows.
        name = name or os.path.basename(os.path.dirname(os.path.abspath(args[1] if len(args) > 1 else '.')))
        src = f'{work}/gen_port'
        os.makedirs(src, exist_ok=True)
        PORT_ONLY[0] = True
        EXTRA.append('-DNX2_NUP')
        EXTRA.append(f'-DNX2_HOME_DIR="/{name}"')
        # (the dump here is read only for the menu's name, version and icon: no modules are linked in, so none is written)
        globals()['NUP_ON_CARD'] = True
        # (its title, version, icon and heap still come from the dump: pass the dump on as the source)
        globals()['DUMP_FOR_INFO'][:] = [os.path.abspath(args[1]) if len(args) > 1 else None]
    elif src == 'splprobe':
        # A probe of the console (runtime/splprobe.c): no game, no port, just spl and a file of what it answers.
        name = 'splprobe'
        EXTRA.append('-DNX2_SPLPROBE')
        PROBE_MODE[0] = True
        src = f'{work}/gen_splprobe'
        os.makedirs(src, exist_ok=True)
        open(f'{src}/modules.c', 'w').write('')
    elif src in ('launcher', '--launcher', 'launcher-test'):
        # the launcher: an NRO that lists the dumps on the card and starts the port of the chosen one. Nothing of a game is
        # linked in (its modules come from the dump at run time, runtime/nuploader.c), so any of them can be chosen.
        # ('launcher-test': the same program under a name of its own, "NUP Launcher Test", that makes no .nro for a game: one
        # copy of the runtime on the card, given the chosen game's settings as it is started; runtime/launcher.c, NX2_LAUNCHER_SHARED)
        shared = src == 'launcher-test'
        name = 's2loader' if shared else 'nx2-launcher'
        shown.setdefault('title', 'S2 Loader')
        shown.setdefault('author', 'gp')
        shown.setdefault('version', '0.1')
        if shared:
            EXTRA.append('-DNX2_LAUNCHER_SHARED')
        shown.setdefault('icon', f'{ROOT}/runtime/s2loader.jpg')
        LAUNCHER_MODE[0] = True
        EXTRA.append('-DNX2_LAUNCHER')
        EXTRA.append('-DNX2_HOME_DIR="/switch/s2loader/data/launcher"')
        EXTRA.append('-DNX2_LOGS_HOME="/switch/s2loader/logs/s2loader"')
        src = f'{work}/gen_launcher'
        os.makedirs(src, exist_ok=True)
        runtime = f'{work}/launcher-runtime'
        print(run([sys.executable, f'{ROOT}/tools/build.py', 'nup-runtime', '--target', 'switch2',
                   '--work', runtime, '--out', runtime]), end='')
        template = f'{runtime}/nx2-nup-runtime-switch2.nro'
        with open(f'{src}/nup_template.s', 'w') as assembly:
            assembly.write(f'    .section .rodata.nup_template, "a", %progbits\n'
                           f'    .global nx2_template_start, nx2_template_end\n'
                           f'nx2_template_start:\n    .incbin "{template}"\nnx2_template_end:\n')
            # The font a Switch game is given in place of the system's (runtime/gl2.c: <folder>/font.ttf; a Switch 2 refuses a
            # homebrew program the system's, and the game's SDK ends the game). The launcher puts it in a game's folder that has
            # none. The same free one tools/install.py uses, from devkitPro's examples; without it here, none is put.
            fonts = [f'{d}/examples/3ds/graphics/printing/custom-font/gfx/liberationitalic.ttf'.replace('\\', '/')
                     for d in (os.environ.get('DEVKITPRO'), 'C:/devkitPro', '/opt/devkitpro') if d]
            font = next((f for f in fonts if os.path.isfile(f)), None)
            print(f'the font put in a Switch game\'s folder: {font or "NONE FOUND (devkitPro examples): none is put"}')
            assembly.write('    .global nx2_font_start, nx2_font_end\nnx2_font_start:\n' +
                           (f'    .incbin "{font}"\n' if font else '') + 'nx2_font_end:\n')
    elif src == 'nup-runtime':
        name = 'nx2-nup-runtime'
        BUILT_NUP_MODE[0] = True
        EXTRA.extend(['-DNX2_BUILT_NUP', '-DNX2_GAME_MB=7800', '-DNX2_HOME_DIR="/switch/s2loader/data/nx2-title-id-000"'])
        src = f'{work}/gen_nup_runtime'
    elif src.lower().endswith('.nsp'):
        name = name or 'game'
        dump = f'{work}/{name}_nsp'
        print(run([sys.executable, f'{ROOT}/tools/nsp.py', src, dump] + (['--keys', keys_path] if keys_path else [])), end='')
        src = f'{dump}/exefs'
    elif src.lower().endswith('.nup') or (os.path.isdir(src) and not os.path.isfile(f'{src}/main')):
        # a Switch 2 game's dump: a container, or a folder that isn't an ExeFS itself
        name = name or 'game'
        dump = f'{work}/{name}_nsp'  # (the same folder a Switch game's dump has: tools/install.py and nxrelink.py look there)
        print(run([sys.executable, f'{ROOT}/tools/game2.py', 'port', src, dump] + [x for u in updates for x in ('--update', u)]), end='')
        src = f'{dump}/exefs'
    name = name or os.path.basename(src.rstrip('/')) or 'game'
    for t in (['switch', 'switch2'] if target == 'both' else [target]):
        build(src, name, t, work, out_dir, shown)


if __name__ == '__main__':
    main()
