// SPDX-License-Identifier: MIT
// What the GPU does here of each thing a picture is made of, measured once in a context of its own (nothing of the game's is touched): with the
// launcher's "API report". For finding what is far from what the console's GPU can. (Part of nvn2.c.)
static u32 bench_program(const char *vs, const char *fs) {
    const u32 p = glCreateProgram();
    const char *text[2] = {vs, fs};
    const GLenum kind[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int k = 0; k < 2; k++) {
        const u32 s = glCreateShader(kind[k]);
        glShaderSource(s, 1, &text[k], NULL), glCompileShader(s), glAttachShader(p, s), glDeleteShader(s);
    }
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char said[200] = "";
        glGetProgramInfoLog(p, sizeof said - 1, NULL, said);
        nx2_log("[bench] a program doesn't link: %s\n", said);
    }
    return ok ? p : 0;
}
static u32 bench_target(u32 fbo, GLenum format, int w, int h, int colors, u32 *tex, int depth) {
    glGenTextures(colors, tex);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    GLenum to[8];
    for (int k = 0; k < colors; k++) {
        glBindTexture(GL_TEXTURE_2D, tex[k]);
        glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + (GLenum)k, GL_TEXTURE_2D, tex[k], 0);
        to[k] = GL_COLOR_ATTACHMENT0 + (GLenum)k;
    }
    glDrawBuffers(colors, to);
    if (depth) {
        u32 d;
        glGenTextures(1, &d), glBindTexture(GL_TEXTURE_2D, d), glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, d, 0);
    }
    return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
static int bench_way;  // (how the rest of the memory is mapped: hostend.c)
static void glClearBufferData_(u32 b) {
    (void)b;
    void *some = calloc(1, 1 << 20);
    for (int k = 0; some && k < 32; k++) glBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr)k << 20, 1 << 20, some);
    free(some);
}
static u64 bench_us(u64 from) { return armTicksToNs(armGetSystemTick() - from) / 1000; }
static void bench_one(const char *which) {
    static const char *const vs = "#version 320 es\nprecision highp float;out vec2 t;void main(){vec2 p=vec2(float(gl_VertexID&1)*4.0-1.0,float(gl_VertexID&2)*2.0-1.0);t=p*0.5+0.5;gl_Position=vec4(p,0.5,1.0);}\n";
    static const char *const body[7] = {
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;void main(){o=vec4(0.5);}\n",
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;uniform sampler2D s;void main(){o=texture(s,t);}\n",
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;uniform sampler2D s;void main(){vec4 a=vec4(0.0);for(int k=0;k<8;k++)a+=texture(s,t+vec2(float(k)*0.01,0.0));o=a*0.125;}\n",
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;layout(std140,binding=0) uniform B{vec4 b[256];};void main(){vec4 a=vec4(0.0);int n=int(t.x*200.0);for(int k=0;k<16;k++)a+=b[(n+k*3)&255];o=a;}\n",
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;layout(std430,binding=0) buffer B{vec4 b[];};void main(){vec4 a=vec4(0.0);int n=int(t.x*200.0);for(int k=0;k<16;k++)a+=b[(n+k*3)&255];o=a;}\n",
        "#version 320 es\nprecision highp float;in vec2 t;out vec4 o;void main(){float x=t.x;for(int k=0;k<64;k++)x=x*0.999+t.y;o=vec4(x);}\n",
        "#version 320 es\nprecision highp float;in vec2 t;layout(location=0) out vec4 a;layout(location=1) out vec4 b;layout(location=2) out vec4 c;layout(location=3) out vec4 d;void main(){a=b=c=d=vec4(t,0.5,1.0);}\n"};
    u32 prog[7];
    for (int k = 0; k < 7; k++) prog[k] = bench_program(vs, body[k]);
    u32 fbo[8], tex[8][8], vao, buf[2];
    glGenFramebuffers(8, fbo), glGenVertexArrays(1, &vao), glBindVertexArray(vao);
    glGenBuffers(2, buf);
    float *some = calloc(1, 65536);
    glBindBuffer(GL_UNIFORM_BUFFER, buf[0]), glBufferData(GL_UNIFORM_BUFFER, 4096, some, GL_STATIC_DRAW), glBindBufferBase(GL_UNIFORM_BUFFER, 0, buf[0]);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf[1]), glBufferData(GL_SHADER_STORAGE_BUFFER, 65536, some, GL_STATIC_DRAW), glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf[1]);
    free(some);
    int good = bench_target(fbo[0], GL_RGBA8, 1280, 720, 1, tex[0], 0);
    good &= bench_target(fbo[1], GL_RGBA8, 1280, 720, 1, tex[1], 0);
    good &= bench_target(fbo[2], GL_RGBA16F, 1280, 720, 1, tex[2], 0);
    good &= bench_target(fbo[3], GL_R11F_G11F_B10F, 1280, 720, 1, tex[3], 0);
    good &= bench_target(fbo[4], GL_RGBA8, 1280, 720, 4, tex[4], 0);
    good &= bench_target(fbo[5], GL_RGBA8, 1280, 720, 1, tex[5], 1);
    good &= bench_target(fbo[6], GL_RGBA8, 16, 16, 1, tex[6], 0);
    good &= bench_target(fbo[7], GL_RGBA8, 16, 16, 1, tex[7], 0);
    if (!good) nx2_log("[bench] a target isn't complete\n");
    glViewport(0, 0, 1280, 720);
    static const struct { const char *name; u8 to, what, draws; } tests[11] = {{"one color of 8888, filled", 0, 0, 32}, {"one color of 16161616F, filled", 2, 0, 32}, {"one color of 111110F, filled", 3, 0, 32}, {"four colors of 8888, filled", 4, 6, 32},
        {"one texture read", 0, 1, 32}, {"a texture read eight times", 0, 2, 16}, {"a uniform block read sixteen times", 0, 3, 16}, {"a storage block read sixteen times", 0, 4, 16}, {"64 multiply-adds", 0, 5, 16},
        {"filled, with depth written", 5, 0, 32}, {"filled, with blending", 0, 0, 32}};
    for (int k = 0; k < 11; k++) {
        if (!prog[tests[k].what]) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[tests[k].to]);
        glClearColor(0, 0, 0, 1), glClear(GL_COLOR_BUFFER_BIT | (k == 9 ? GL_DEPTH_BUFFER_BIT : 0));
        glBindTexture(GL_TEXTURE_2D, tex[1][0]);
        if (k == 9) glEnable(GL_DEPTH_TEST), glDepthFunc(GL_ALWAYS), glDepthMask(GL_TRUE);
        else glDisable(GL_DEPTH_TEST);
        if (k == 10) glEnable(GL_BLEND), glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        else glDisable(GL_BLEND);
        glUseProgram(prog[tests[k].what]);
        glDrawArrays(GL_TRIANGLES, 0, 3), glFinish();  // (what it is built for is built)
        const u64 t0 = armGetSystemTick();
        for (int n = 0; n < tests[k].draws; n++) glDrawArrays(GL_TRIANGLES, 0, 3);
        glFinish();
        const u64 us = bench_us(t0);
        nx2_log("[bench] %s: %s: %u us for one of 1280x720 (%u million points a second)\n", which, tests[k].name, us / tests[k].draws, us ? 921600ull * tests[k].draws / us : 0);
    }
    glDisable(GL_DEPTH_TEST), glDisable(GL_BLEND);
    glUseProgram(prog[0]), glViewport(0, 0, 16, 16);
    for (int way = 0; way < 2; way++) {  // (changes of target, nothing read; and each reading what the other drew)
        glUseProgram(prog[way]);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[6]), glDrawArrays(GL_TRIANGLES, 0, 3), glBindFramebuffer(GL_FRAMEBUFFER, fbo[7]), glDrawArrays(GL_TRIANGLES, 0, 3), glFinish();
        const u64 t0 = armGetSystemTick();
        for (int n = 0; n < 200; n++) glBindFramebuffer(GL_FRAMEBUFFER, fbo[6 + (n & 1)]), glBindTexture(GL_TEXTURE_2D, tex[7 - (n & 1)][0]), glDrawArrays(GL_TRIANGLES, 0, 3);
        glFlush();
        const u64 cpu = bench_us(t0);
        glFinish();
        nx2_log("[bench] %s: a change of target%s: %u ns in all, %u ns of it the processor's\n", which, way ? ", which reads the one before" : "", bench_us(t0) * 5, cpu * 5);
    }
    {
        u32 b[2];
        glGenBuffers(2, b);
        for (int k = 0; k < 2; k++) glBindBuffer(GL_COPY_READ_BUFFER, b[k]), glBufferData(GL_COPY_READ_BUFFER, 32 << 20, NULL, GL_STATIC_DRAW);
        glBindBuffer(GL_COPY_READ_BUFFER, b[0]), glBindBuffer(GL_COPY_WRITE_BUFFER, b[1]);
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, 32 << 20), glFinish();
        const u64 t0 = armGetSystemTick();
        for (int n = 0; n < 8; n++) glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, 32 << 20);
        glFinish();
        const u64 us = bench_us(t0);
        nx2_log("[bench] %s: copying memory: %u MB a second\n", which, us ? 256ull * 1000000 / us : 0);
        glDeleteBuffers(2, b);
    }
    {  // (memory so large, and read so far apart, that a small cache beside the shaders has none of it: with the GPU's own cache, and without)
        extern volatile int nx2_gpu_map_way;
        extern u32 nx2_gpu_maps[2];
        static const char *const far_[3] = {
            "#version 320 es\nprecision highp float;precision highp int;in vec2 t;out vec4 o;layout(std430,binding=0) readonly buffer B{uint b[];};void main(){uint a=0u,n=uint(gl_FragCoord.x)*7919u+uint(gl_FragCoord.y)*104729u;for(int k=0;k<8;k++)a+=b[(n+uint(k)*40503u)&8388607u];o=vec4(float(a&255u));}\n",
            "#version 320 es\nprecision highp float;precision highp int;in vec2 t;out vec4 o;uniform sampler2D s;void main(){vec4 a=vec4(0.0);ivec2 p=ivec2(gl_FragCoord.xy);for(int k=0;k<8;k++)a+=texelFetch(s,ivec2((p.x*61+k*389)&2047,(p.y*37+k*211)&2047),0);o=a;}\n",
            "#version 320 es\nprecision highp float;precision highp int;in vec2 t;out vec4 o;layout(std430,binding=0) readonly buffer B{uint b[];};void main(){uint a=0u,n=(uint(gl_FragCoord.x)+uint(gl_FragCoord.y)*1280u);for(int k=0;k<8;k++)a+=b[(n*8u+uint(k))&8388607u];o=vec4(float(a&255u));}\n"};
        static const char *const said_[3] = {"a storage block of 32 MB read eight times, far apart", "a texture of 16 MB read eight times, far apart", "a storage block of 32 MB read eight times, one after the other"};
        u32 p[3];
        for (int k = 0; k < 3; k++) p[k] = bench_program(vs, far_[k]);
        for (int way = 1; way < 3; way++) {
            u32 b, x;
            const u32 was1_ = nx2_gpu_maps[1], was0_ = nx2_gpu_maps[0];
            nx2_gpu_map_way = way;
            glGenBuffers(1, &b), glBindBuffer(GL_SHADER_STORAGE_BUFFER, b), glBufferData(GL_SHADER_STORAGE_BUFFER, 32 << 20, NULL, GL_STATIC_DRAW);
            glClearBufferData_(b);
            glGenTextures(1, &x), glBindTexture(GL_TEXTURE_2D, x), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 2048, 2048);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glFinish();
            nx2_gpu_map_way = bench_way;
            for (int k = 0; k < 3; k++) {
                if (!p[k]) continue;
                glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]), glViewport(0, 0, 1280, 720), glUseProgram(p[k]);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, b), glBindTexture(GL_TEXTURE_2D, x);
                glDrawArrays(GL_TRIANGLES, 0, 3), glFinish();
                const u64 t0 = armGetSystemTick();
                for (int n = 0; n < 8; n++) glDrawArrays(GL_TRIANGLES, 0, 3);
                glFinish();
                nx2_log("[bench] %s: %s, memory %s the GPU's cache: %u us for one of 1280x720\n", which, said_[k], way == 1 ? "with" : "without", bench_us(t0) / 8);
            }
            nx2_log("[bench] (mapped for that: %u with, %u without)\n", (u64)(nx2_gpu_maps[1] - was1_), (u64)(nx2_gpu_maps[0] - was0_));
            glDeleteBuffers(1, &b), glDeleteTextures(1, &x), glFinish();
        }
        for (int k = 0; k < 3; k++) glDeleteProgram(p[k]);
    }
    for (int way = 0; way < 2; way++) {  // (sums with no loop in them: 1024 multiply-adds one after the other in four chains, or sixteen)
        static char text[32768];
        int at = snprintf(text, sizeof text, "#version 320 es@layout(local_size_x=64) in;layout(std430,binding=0) buffer B{vec4 b[];};@void main(){vec4 x=vec4(float(gl_GlobalInvocationID.x)),y=x*1.1,z=x*1.2,w=x*1.3;vec4 c=b[1],d=b[2];@");
        for (int k = 0; k < 256; k++) at += snprintf(text + at, sizeof text - (size_t)at, "%c=fma(%c,c,d);", "xyzw"[way ? k & 3 : 0], "xyzw"[way ? k & 3 : 0]);
        snprintf(text + at, sizeof text - (size_t)at, "@if((x+y+z+w).x==1.5)b[0]=x;}@");
        for (char *p = text; *p; p++)
            if (*p == '@') *p = 10;
        const char *const src = text;
        const u32 sh = glCreateShader(GL_COMPUTE_SHADER), gl = glCreateProgram();
        glShaderSource(sh, 1, &src, NULL), glCompileShader(sh), glAttachShader(gl, sh), glLinkProgram(gl), glDeleteShader(sh);
        GLint ok = 0;
        glGetProgramiv(gl, GL_LINK_STATUS, &ok);
        if (ok) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf[1]);
            glUseProgram(gl), glDispatchCompute(1, 1, 1), glFinish();
            const u64 t0 = armGetSystemTick();
            glDispatchCompute(4096, 1, 1), glFinish();
            const u64 us = bench_us(t0);
            nx2_log("[bench] %s: 1024 multiply-adds, no loop, %s: %u us for 262144 (%u thousand million a second)\n", which, way ? "sixteen chains" : "four chains", us, us ? 268435456ull / 1000 / us : 0);
        } else nx2_log("[bench] %s: the sums with no loop aren't taken\n", which);
        glDeleteProgram(gl);
    }
    for (int k = 0; k < 7; k++) glDeleteProgram(prog[k]);
    glDeleteFramebuffers(8, fbo), glDeleteBuffers(2, buf), glDeleteVertexArrays(1, &vao);
    for (int k = 0; k < 8; k++) glDeleteTextures(k == 4 ? 4 : 1, tex[k]);
    while (glGetError()) {
    }
}
// a sum by the GPU and one by the processor, with each of the clocks a game may ask for (what each does isn't known beforehand)
static void bench_clocks(void) {
    static const u32 all[9] = {0x00020003, 0x00020004, 0x00020005, 0x00020006, 0x92220007, 0x92220008, 0x00010000, 0x00010001, 0x00010002};
    const char *text = "#version 320 es\nlayout(local_size_x=64) in;layout(std430,binding=0) buffer B{uint b[];};\nvoid main(){float x=float(gl_GlobalInvocationID.x);for(int k=0;k<512;k++)x=x*0.99999+0.5;if(x==1.5)b[0]=1u;}\n";
    u32 was = 0, buf;
    if (R_FAILED(apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &was))) return;
    const u32 sh = glCreateShader(GL_COMPUTE_SHADER), gl = glCreateProgram();
    glShaderSource(sh, 1, &text, NULL), glCompileShader(sh), glAttachShader(gl, sh), glLinkProgram(gl), glDeleteShader(sh);
    glGenBuffers(1, &buf), glBindBuffer(GL_SHADER_STORAGE_BUFFER, buf), glBufferData(GL_SHADER_STORAGE_BUFFER, 256, NULL, GL_DYNAMIC_DRAW), glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buf);
    glUseProgram(gl), glDispatchCompute(1, 1, 1), glFinish();
    for (int k = 0; k < 9; k++) {
        const Result rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, all[k]);
        if (R_FAILED(rc)) {
            nx2_log("[bench] clocks %x: refused (%x)\n", (u64)all[k], (u64)rc);
            continue;
        }
        svcSleepThread(60000000);
        u64 best = ~0ull;
        for (int n = 0; n < 4; n++) {
            const u64 t0 = armGetSystemTick();
            glDispatchCompute(4096, 1, 1), glFinish();
            const u64 us = bench_us(t0);
            if (us < best) best = us;
        }
        const u64 t1 = armGetSystemTick();
        u64 n = 2000000;
        __asm__ volatile("1: subs %0, %0, #1\n\tb.ne 1b" : "+r"(n)::"cc");
        nx2_log("[bench] clocks %x: the GPU's sum takes %u us, the processor's %u us\n", (u64)all[k], best, bench_us(t1));
    }
    nx2_log("[bench] clocks: %x again: %x\n", (u64)was, (u64)apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, was));
    glDeleteProgram(gl), glDeleteBuffers(1, &buf);
}
#include "drawbench.h"
static void bench_look(void) {
    static int done;
    if (done || picture < 500) return;  // (the title, or near it: not as the game loads, with the clocks it has for that)
    done = 1;
    glFinish();
    {
        extern volatile int nx2_gpu_map_way;
        extern u32 nx2_gpu_maps[2];
        extern u64 nx2_gpu_mapped[2];
        bench_way = nx2_gpu_map_way;
        nx2_log("[bench] mapped for the GPU so far: with its cache %u (%u MB), without %u (%u MB)\n", (u64)nx2_gpu_maps[1], nx2_gpu_mapped[1] >> 20, (u64)nx2_gpu_maps[0], nx2_gpu_mapped[0] >> 20);
    }
    {
        extern void glvk_processors(u32 *count, u32 *warps);
        u32 count, warps;
        glvk_processors(&count, &warps);
        nx2_log("[bench] the driver says the GPU has %u shader processors, of %u threads each\n", (u64)count, (u64)warps);
        extern void glvk_sms(void);
    }
    EGLContext mine[2];
    static const EGLint plain[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
    mine[0] = eglCreateContext(display, bench_config, EGL_NO_CONTEXT, bench_kind), mine[1] = eglCreateContext(display, bench_config, EGL_NO_CONTEXT, plain);
    for (int k = 0; k < 2; k++) {
        if (mine[k] == EGL_NO_CONTEXT || !eglMakeCurrent(display, surface, surface, mine[k])) {
            nx2_log("[bench] a context of its own can't be had (%x)\n", (u64)eglGetError());
            continue;
        }
        bench_one(k ? "plain" : "as the game's");
        bench_draws(k ? "plain" : "as the game's");
        if (!k) bench_clocks();
        glFinish();
    }
    const int back = eglMakeCurrent(display, surface, surface, gl_context);
    for (int k = 0; k < 2; k++)
        if (mine[k] != EGL_NO_CONTEXT) eglDestroyContext(display, mine[k]);
    nx2_log("[bench] done; the game's context again: %u\n", (u64)back);
}
