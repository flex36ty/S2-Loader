// SPDX-License-Identifier: MIT
// A probe of the console key services on a Switch 2, second try. The first asked splGetConfig without opening spl at all,
// and every call came back e401 (InitFail_SM) - which says nothing about spl, only that it was never opened. So this one
// opens each service by name, says the result, and only then asks. Everything goes to sdmc:/splprobe.txt, a line a step.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <switch.h>

#define WHERE "sdmc:/splprobe.txt"

// (hostend.c asks the loader where an address is; there is no game here, so none is anywhere)
int nx2_where(u64 host, const char **module, u64 *offset) { (void)host; *module = "splprobe"; *offset = host; return 0; }

static FILE *out;
static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    if (out) { vfprintf(out, fmt, ap); fflush(out); }
    va_end(ap);
}

int main(int argc, char **argv) {
    (void)argc, (void)argv;
    out = fopen(WHERE, "w");
    const u32 hos = hosversionGet();
    say("spl probe 2: the services, named\n");
    say("horizon %u.%u.%u, applet %u\n", (u64)HOSVER_MAJOR(hos), (u64)HOSVER_MINOR(hos), (u64)HOSVER_MICRO(hos), (u64)appletGetAppletType());

    say("\n-- opening services by name --\n");
    static const char *names[] = {"spl:", "spl:mig", "spl:ssl", "spl:es", "spl:fs", "spl:manu", "sm:", "fsp-srv", "set:sys", "nvdrv", "nvdrv:a"};
    for (unsigned k = 0; k < sizeof names / sizeof names[0]; k++) {
        Service s = {0};
        const Result rc = smGetService(&s, names[k]);
        say("  %-12s %08x%s\n", names[k], (u32)rc, R_SUCCEEDED(rc) ? "  ok" : "  FAILED");
        if (R_SUCCEEDED(rc)) serviceClose(&s);
    }

    say("\n-- libnx own spl entry points --\n");
    u64 v = 0;
    say("  splInitialize          %08x\n", (u32)splInitialize());
    say("  splGetConfig(Version)  %08x\n", (u32)splGetConfig(SplConfigItem_Version, &v));
    say("  splCryptoInitialize    %08x\n", (u32)splCryptoInitialize());
    u8 kek[16] = {0}, sealed[16] = {0}, key[16] = {0};
    say("  GenerateAesKek gen0    %08x\n", (u32)splCryptoGenerateAesKek(kek, 0, 0, sealed));
    say("  DecryptAesKey gen0     %08x\n", (u32)splCryptoDecryptAesKey(kek, 0, 0, key));
    say("  splSslInitialize       %08x\n", (u32)splSslInitialize());
    say("  splEsInitialize        %08x\n", (u32)splEsInitialize());
    say("  splFsInitialize        %08x\n", (u32)splFsInitialize());
    say("  splManuInitialize      %08x\n", (u32)splManuInitialize());

    say("\n-- splGetConfig, every item --\n");
    static const struct { const char *name; u32 item; } items[] = {
        {"DisableProgramVerification", 1}, {"DramId", 2}, {"SecurityEngineIrqNumber", 3}, {"Version", 4},
        {"HardwareType", 5}, {"IsRetail", 6}, {"IsRecoveryBoot", 7}, {"DeviceId", 8}, {"BootReason", 9},
        {"MemoryArrange", 10}, {"IsDebugMode", 11}, {"KernelMemoryConfiguration", 12},
        {"IsChargerHiZModeEnabled", 13}, {"IsKiosk", 14}, {"NewHardwareType", 15},
        {"NewKeyGeneration", 16}, {"Package2Hash", 17},
    };
    for (unsigned k = 0; k < sizeof items / sizeof items[0]; k++) {
        u64 got = 0;
        const Result rc = splGetConfig((SplConfigItem)items[k].item, &got);
        say("  item %-28s %2u: %08x", items[k].name, items[k].item, (u32)rc);
        if (R_SUCCEEDED(rc)) say("  value %llx", (unsigned long long)got);
        say("\n");
    }

    say("\n-- the crypto, generation by generation --\n");
    for (u32 gen = 0; gen <= 0x20; gen++) {
        const Result rc = splCryptoGenerateAesKek(kek, gen, 0, sealed);
        const Result rc2 = R_SUCCEEDED(rc) ? splCryptoDecryptAesKey(kek, gen, 0, key) : (Result)0xdead;
        say("  generation %2u: kek %08x, decrypt %08x\n", gen, (u32)rc, (u32)rc2);
    }

    say("\n-- a previous lockpick file --\n");
    static const char *paths[] = {"sdmc:/switch/prod.keys", "sdmc:/prod.keys"};
    for (unsigned k = 0; k < 2; k++) {
        FILE *f = fopen(paths[k], "rb");
        if (!f) { say("  %s: not there\n", paths[k]); continue; }
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        char line[512];
        int keys = 0, looks2 = 0;
        while (fgets(line, sizeof line, f)) {
            if (strchr(line, '=')) keys++;
            if (strstr(line, "master_key_1") || strstr(line, "package2_key_source") || strstr(line, "sd_card")) looks2++;
        }
        say("  %s: there, %ld bytes, %d keys, %d that look newer\n", paths[k], size, keys, looks2);
        fclose(f);
    }

    say("\ndone\n");
    if (out) fclose(out);
    return 0;
}
