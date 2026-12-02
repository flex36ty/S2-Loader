// What a translated shader has that the host's OpenGL ES takes only in another way, put so before it is compiled (nvn2.c: compile).
// Nothing of the system's is used here: it is tested on a computer (build/shaderfix_test.c).
#pragma once
#include <stdlib.h>
#include <string.h>
// a copy with `line` put after the line that begins at or after `after`; NULL: no memory, or no such line
static char *shader_with(const char *src, const char *after, const char *line) {
    const char *end = after ? strchr(after, '\n') : NULL;
    char *out = end ? malloc(strlen(src) + strlen(line) + 1) : NULL;
    if (!out) return NULL;
    const size_t n = (size_t)(end + 1 - src);
    memcpy(out, src, n);
    strcpy(out + n, line);
    strcat(out + n, end + 1);
    return out;
}
// how many clip distances a vertex shader writes (by the numbers in it: the largest, and one)
static int shader_clips(const char *src) {
    int most = 0;
    for (const char *at = src; (at = strstr(at, "gl_ClipDistance["));) {
        at += 16;
        if (*at >= '0' && *at <= '7' && at[1] == ']' && *at - '0' + 1 > most) most = *at - '0' + 1;
    }
    return most;
}
// the same shader with its clip distances a plain array that nothing reads: what it draws isn't cut, but it is drawn
static char *shader_unclipped(const char *src) {
    const char *at = strstr(src, "precision highp int;");
    if (!at) at = strstr(src, "precision highp float;");
    char *out = shader_with(src, at, "float nx2_clip_away[8];\n");
    if (!out) return NULL;
    for (char *p = out; (p = strstr(p, "float gl_ClipDistance[];"));) memset(p, ' ', 24);
    for (char *p = out; (p = strstr(p, "gl_ClipDistance["));) memcpy(p, "nx2_clip_away  [", 16);
    return out;
}
// A shader's #extension lines put just after its first line: OpenGL ES takes none after anything else. NULL: they stand there already, or
// there are none. (Its remarks and precisions came before them: programs of Tears of the Kingdom's that gather lights weren't built.)
static char *shader_extensions(const char *src) {
    const char *end = strchr(src, '\n');
    if (strncmp(src, "#version", 8) || !end) return NULL;
    const char *at = end + 1, *late = NULL;
    while (*at == '#' && !strncmp(at, "#extension", 10)) {
        at = strchr(at, '\n');
        if (!at) return NULL;
        at++;
    }
    for (late = at; (late = strstr(late, "#extension")); late++)
        if (late[-1] == '\n') break;
    if (!late) return NULL;
    char *out = malloc(strlen(src) + 2), *to = out;
    if (!out) return NULL;
    const size_t head = (size_t)(at - src);
    memcpy(to, src, head), to += head;
    for (int pass = 0; pass < 2; pass++)  // (those lines; then the others)
        for (const char *line = at; *line;) {
            const char *next = strchr(line, '\n');
            const size_t n = next ? (size_t)(next + 1 - line) : strlen(line);
            if (!strncmp(line, "#extension", 10) == !pass) {
                memcpy(to, line, n), to += n;
                if (!next && !pass) *to++ = '\n';
            }
            line += n;
        }
    *to = 0;
    return out;
}
// Is memory of this name written by the shader? (name[..]=, or by a function of it)
static int shader_writes(const char *src, const char *name, size_t len) {
    for (const char *p = src; (p = strstr(p, name)); p += len) {
        if (p > src && ((p[-1] >= '0' && p[-1] <= '9') || (p[-1] >= 'a' && p[-1] <= 'z') || (p[-1] >= 'A' && p[-1] <= 'Z') || p[-1] == '_')) continue;  // (the end of another's)
        if (p[len] != '[') {
            if ((p[len] >= '0' && p[len] <= '9') || (p[len] >= 'a' && p[len] <= 'z') || (p[len] >= 'A' && p[len] <= 'Z') || p[len] == '_') continue;  // (the beginning of another's)
            return 1;  // (given whole to something: not known)
        }
        const char *q = p + len;
        int deep = 0;
        for (; *q; q++) {
            if (*q == '[') deep++;
            if (*q == ']' && !--deep) break;
        }
        if (!*q) return 1;
        if (q == p + len + 1 && q[1] == ';') continue;  // (where it is declared: name[];)
        for (q++; *q == ' ' || *q == '.' || (*q >= 'a' && *q <= 'z'); q++) {}
        if ((*q == '=' && q[1] != '=') || ((*q == '+' || *q == '-' || *q == '*' || *q == '/' || *q == '|' || *q == '&' || *q == '^' || *q == '%') && (q[1] == '=' || q[1] == *q)) || (*q == '<' && q[1] == '<' && q[2] == '=') || (*q == '>' && q[1] == '>' && q[2] == '=')) return 1;
        const char *b = p;
        while (b > src && (b[-1] == ' ')) b--;
        if (b > src && b[-1] == '(') {  // (the first thing given to a function: to an atomic, or an inout)
            const char *e = --b;
            while (b > src && ((b[-1] >= 'a' && b[-1] <= 'z') || (b[-1] >= 'A' && b[-1] <= 'Z') || (b[-1] >= '0' && b[-1] <= '9') || b[-1] == '_')) b--;
            if (e - b > 6 && !strncmp(b, "atomic", 6)) return 1;
        }
    }
    return 0;
}
// Memory a shader only reads said to be only read. (It isn't said by what translates them, and memory that may be written has the host keep
// each draw apart from the one before it: 15 to 40 us of the GPU's for each, a thousand and more a picture. Tears of the Kingdom, 2026-12-01.)
// NULL: there is none, or it is all written.
static char *shader_readonly(const char *src) {
    size_t n = 0, done = 0;
    for (const char *p = src; (p = strstr(p, " buffer ")); p += 8) n++;
    char *out = n ? malloc(strlen(src) + n * 10 + 1) : NULL, *to = out;
    if (!out) return NULL;
    const char *from = src;
    for (const char *p = src; (p = strstr(p, " buffer ")); p += 8) {
        // ( buffer fs_ssbo_0{uint fs_ssbo0[];} )
        const char *open = strchr(p, '{'), *dim = open ? strstr(open, "[]") : NULL, *shut = open ? strchr(open, '}') : NULL;
        if (!dim || !shut || dim > shut || memchr(open, ';', (size_t)(dim - open))) continue;
        const char *name = dim;
        while (name > open && name[-1] != ' ') name--;
        char word[64];
        const size_t len = (size_t)(dim - name);
        if (!len || len >= sizeof word || name == open) continue;
        memcpy(word, name, len), word[len] = 0;
        const char *before = p;
        while (before > src && before[-1] != ')' && before[-1] != ';' && before[-1] != '\n') before--;
        if (memchr(before, 'y', (size_t)(p - before)) || shader_writes(src, word, len)) continue;  // (readonly, writeonly: it says so itself)
        memcpy(to, from, (size_t)(p - from)), to += p - from;
        memcpy(to, " readonly", 9), to += 9;
        from = p, done++;
    }
    strcpy(to, from);
    if (!done) free(out), out = NULL;
    return out;
}
// A shader's additions to memory (atomics whose answer it doesn't take) made by its threads together: those of a group that add to the same
// place put their numbers together, and one of them adds it. (The GPU makes them one after the other, three quarters of a microsecond each:
// every point of one draw of 320x180 counted itself in the same place, two or three times, 90 ms a picture; Tears of the Kingdom,
// 2026-12-01.) A helper's has no effect, and is left out of the sum as it was of the memory. NULL: there are none.
static char *shader_gathered(const char *src, int fragment);
// A number of sixteen bits read from memory, whose half of a word is worked out with "%2" of a number without a sign: OpenGL ES wants "2u" there.
// Shaders that read so weren't built, and what they draw was missing (Tears of the Kingdom's, outdoors, 2026-12-01). NULL: there is none.
static char *shader_halves(const char *src) {
    static const char was[] = ">>1)%2)*16", now[] = ">>1)%2u)*16";
    size_t n = 0;
    for (const char *p = src; (p = strstr(p, was)); p += sizeof was - 1) n++;
    char *out = n ? malloc(strlen(src) + n + 1) : NULL, *to = out;
    if (!out) return NULL;
    for (const char *p; (p = strstr(src, was)); src = p + sizeof was - 1) {
        memcpy(to, src, (size_t)(p - src)), to += p - src;
        memcpy(to, now, sizeof now - 1), to += sizeof now - 1;
    }
    strcpy(to, src);
    return out;
}
static char *shader_gathered(const char *src, int fragment) {
    // (Before one that can only make a number larger, or smaller, or set bits of it: is there anything to do? What is read may be older than what
    // is there, which is then only done again.)
    static const char *const op[5][4] = {{"atomicAdd(", "subgroupAdd", "", ""}, {"atomicMax(", "subgroupMax", "if(nx2_v>", ")"}, {"atomicMin(", "subgroupMin", "if(nx2_v<", ")"},
                                         {"atomicOr(", "subgroupOr", "if((nx2_v&~", ")!=0u)"}, {"atomicAnd(", "subgroupAnd", "if((~nx2_v&", ")!=0u)"}};
    size_t n = 0;
    for (const char *at = src; (at = strstr(at, "\natomic")); at++) n++;
    const char *end = strchr(src, '\n');
    if (!n || !end) return NULL;
    static const char lines[] = "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_ballot : require\n#extension GL_KHR_shader_subgroup_arithmetic : require\n";
    char *out = malloc(strlen(src) + n * 420 + sizeof lines), *to = out;
    if (!out) return NULL;
    memcpy(to, src, (size_t)(end + 1 - src)), to += end + 1 - src;
    strcpy(to, lines), to += sizeof lines - 1;
    size_t done = 0;
    for (const char *line = end + 1; *line;) {
        const char *next = strchr(line, '\n');
        const size_t len = next ? (size_t)(next + 1 - line) : strlen(line);
        int k = 0;
        while (k < 5 && strncmp(line, op[k][0], strlen(op[k][0]))) k++;
        if (k < 5) {
            // (atomicX(block[place],number);)
            const char *const name = line + strlen(op[k][0]), *open = name, *stop = line + len, *shut, *last = stop;
            while (open < stop && *open != '[' && *open != ',' && *open != '(') open++;
            int deep = 0;
            for (shut = open; shut < stop; shut++) {
                if (*shut == '[') deep++;
                if (*shut == ']' && !--deep) break;
            }
            while (last > line && (last[-1] == '\n' || last[-1] == '\r')) last--;
            if (open < stop && *open == '[' && shut + 1 < stop && shut[1] == ',' && last - 2 > shut + 2 && last[-1] == ';' && last[-2] == ')' && !memchr(shut, ';', (size_t)(last - 1 - shut))) {
#define GATHERED_PUT(text) (strcpy(to, text), to += strlen(text))
#define GATHERED_PART(a, b) (memcpy(to, a, (size_t)((b) - (a))), to += (b) - (a))
                GATHERED_PUT(fragment ? "if(!gl_HelperInvocation){uint nx2_i=uint(" : "{uint nx2_i=uint(");
                GATHERED_PART(open + 1, shut);
                GATHERED_PUT("),nx2_v=uint(");
                GATHERED_PART(shut + 2, last - 2);
                GATHERED_PUT(");");
                if (*op[k][2]) {
                    GATHERED_PUT(op[k][2]);
                    GATHERED_PART(name, open);
                    GATHERED_PUT("[nx2_i]");
                    GATHERED_PUT(op[k][3]);
                }
                GATHERED_PUT("for(;;){if(subgroupBroadcastFirst(nx2_i)==nx2_i){uint nx2_s=");
                GATHERED_PUT(op[k][1]);
                GATHERED_PUT("(nx2_v);if(subgroupElect()){");
                GATHERED_PART(line, open);
                GATHERED_PUT("[nx2_i],nx2_s);}break;}}}\n");
                line += len, done++;
                continue;
            }
        }
        memcpy(to, line, len), to += len, line += len;
    }
    *to = 0;
    if (!done) free(out), out = NULL;
    return out;
}
// what a fragment shader's threads tell one another, in the words OpenGL ES has for it; NULL: there is none, or it isn't to be put so
static char *shader_grouped(const char *src) {
    if (!strstr(src, "GL_ARB_shader_ballot")) return NULL;
    if (strstr(src, "ballotARB(") || strstr(src, "InvocationsARB(") || strstr(src, "InvocationARB(1") || strstr(src, "InvocationsEqualARB(")) {
        // (the ballot and the votes as well: which threads run, whether all have the same)
        char *all = shader_with(src, src, "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_ballot : require\n#extension GL_KHR_shader_subgroup_vote : require\n"
                                          "#extension GL_KHR_shader_subgroup_shuffle : require\n#define ballotARB subgroupBallot\n#define allInvocationsEqualARB subgroupAllEqual\n#define allInvocationsARB subgroupAll\n"
                                          "#define anyInvocationARB subgroupAny\n#define readInvocationARB subgroupShuffle\n#define gl_SubGroupInvocationARB gl_SubgroupInvocationID\n#define gl_SubGroupLtMaskARB gl_SubgroupLtMask\n"
                                          "#define gl_SubGroupLeMaskARB gl_SubgroupLeMask\n#define gl_SubGroupGtMaskARB gl_SubgroupGtMask\n#define gl_SubGroupGeMaskARB gl_SubgroupGeMask\n#define gl_SubGroupEqMaskARB gl_SubgroupEqMask\n");
        if (!all) return NULL;
        for (char *p = all; (p = strstr(p, "#extension GL_ARB_"));)
            while (*p && *p != '\n') *p++ = ' ';
        return all;
    }
    char *out = shader_with(src, src, "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_shuffle : require\n");
    if (!out) return NULL;
    for (char *p = out; (p = strstr(p, "#extension GL_ARB_"));)
        while (*p && *p != '\n') *p++ = ' ';
    for (char *p = out; (p = strstr(p, "readInvocationARB("));) memcpy(p, "subgroupShuffle  (", 18);
    for (char *p = out; (p = strstr(p, "gl_SubGroupInvocationARB"));) memcpy(p, "gl_SubgroupInvocationID ", 24);
    return out;
}
// a compute shader that uses the memory its threads share and doesn't declare it (its size isn't in the shader): the most OpenGL ES promises
static char *shader_shared(const char *src) {
    if (!strstr(src, "smem[") || strstr(src, "shared uint smem")) return NULL;
    const char *at = strstr(src, "precision highp int;");
    return at ? shader_with(src, at, "shared uint smem[8192];\n") : NULL;
}
// textureQueryLod, as OpenGL ES has it: an extension's, by another name; NULL: no memory
static char *shader_lod(const char *src) {
    char *out = shader_with(src, src, "#extension GL_EXT_texture_query_lod : require\n");
    for (char *p = out; p && (p = strstr(p, "textureQueryLod("));) memcpy(p, "textureQueryLOD(", 16);
    return out;
}
// or worked out (of plain 2D textures): the level two neighbouring places differ by
static char *shader_lod_made(const char *src) {
    const char *at = strstr(src, "precision highp int;");
    return at ? shader_with(src, at, "vec2 textureQueryLod(highp sampler2D t,vec2 p){vec2 s=vec2(textureSize(t,0));vec2 x=dFdx(p)*s,y=dFdy(p)*s;"
                                     "float l=0.5*log2(max(max(dot(x,x),dot(y,y)),1e-12));return vec2(clamp(l,0.0,15.0),l);}\n") : NULL;
}
