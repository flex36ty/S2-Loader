// SPDX-License-Identifier: MIT
// What one draw of few points costs, by what is changed before it: for finding what makes a picture of a thousand draws slow. (Part of nvn2.c;
// with the launcher's "API report", in a context of its own.)
static void bench_draws(const char *which) {
    enum { DRAWS = 1500, VERTICES = 600, MESHES = 64 };
    static const char *const vs[2] = {
        "#version 320 es\nprecision highp float;layout(location=0) in vec4 p;layout(location=1) in vec4 q;layout(std140,binding=0) uniform A{vec4 a[64];};layout(std140,binding=1) uniform B{vec4 b[64];};out vec4 t;void main(){t=q+b[3];gl_Position=vec4(p.xy*0.1+a[2].xy,0.5,1.0);}\n",
        "#version 320 es\nprecision highp float;layout(location=0) in vec4 p;layout(location=1) in vec4 q;layout(std140,binding=0) uniform A{vec4 a[64];};layout(std140,binding=1) uniform B{vec4 b[64];};out vec4 t;void main(){t=q*b[4];gl_Position=vec4(p.xy*0.1+a[5].xy,0.5,1.0);}\n"};
    static const char *const fs = "#version 320 es\nprecision highp float;in vec4 t;layout(location=0) out vec4 o;layout(std140,binding=2) uniform C{vec4 c[64];};uniform sampler2D s;void main(){o=texture(s,t.xy)*c[1]+t;}\n";
    static const char *const none = "#version 320 es\nprecision highp float;in vec4 t;void main(){}\n";
    u32 prog[3] = {bench_program(vs[0], fs), bench_program(vs[1], fs), bench_program(vs[0], none)}, fbo[2], tex[2][8], vao, ubo, vbo[3], ibo, smp[2];
    if (!prog[0] || !prog[1] || !prog[2] || !buffer_storage) return;
    glGenFramebuffers(2, fbo), glGenVertexArrays(1, &vao), glBindVertexArray(vao), glGenBuffers(1, &ubo), glGenBuffers(3, vbo), glGenBuffers(1, &ibo), glGenTextures(2, smp);
    bench_target(fbo[0], GL_RGBA8, 256, 256, 1, tex[0], 1);
    float *some = calloc(1, MESHES * VERTICES * 32);
    for (u32 k = 0; some && k < MESHES * VERTICES; k++) some[k * 8] = (float)(k * 7 % 31) / 31.0f, some[k * 8 + 1] = (float)(k * 13 % 29) / 29.0f, some[k * 8 + 3] = 1.0f;
    if (!some) return;
    glBindBuffer(GL_UNIFORM_BUFFER, ubo), glBufferData(GL_UNIFORM_BUFFER, 4 << 20, NULL, GL_STATIC_DRAW), glBufferSubData(GL_UNIFORM_BUFFER, 0, MESHES * VERTICES * 32 < (4 << 20) ? MESHES * VERTICES * 32 : 4 << 20, some);
    const u32 size = MESHES * VERTICES * 32;
    glBindBuffer(GL_ARRAY_BUFFER, vbo[0]), glBufferData(GL_ARRAY_BUFFER, size, some, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, vbo[1]), buffer_storage(GL_ARRAY_BUFFER, size, NULL, GL_MAP_WRITE_BIT | 0xC0);
    void *map = glMapBufferRange(GL_ARRAY_BUFFER, 0, size, GL_MAP_WRITE_BIT | 0xC0);
    if (map) memcpy(map, some, size);
    u16 *idx = (u16 *)some;
    for (u32 k = 0; k < VERTICES; k++) idx[k] = (u16)k;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo), glBufferData(GL_ELEMENT_ARRAY_BUFFER, VERTICES * 2, idx, GL_STATIC_DRAW);
    free(some);
    for (int k = 0; k < 2; k++) {
        static const u8 white[64] = {255, 255, 255, 255, 255, 255, 255, 255};
        glBindTexture(GL_TEXTURE_2D, smp[k]), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 4, 4), glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]), glViewport(0, 0, 256, 256), glEnable(GL_DEPTH_TEST), glDepthFunc(GL_ALWAYS);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnableVertexAttribArray(0), glEnableVertexAttribArray(1);
    static const struct { const char *name; u8 uniforms, program, texture, vertices, few, none, raster, blend; } tests[12] = {
        {"3 vertices, nothing changed", 0, 0, 0, 0, 1, 0, 0, 0}, {"3 vertices, three uniform blocks changed", 1, 0, 0, 0, 1, 0, 0, 0}, {"3 vertices, a texture changed", 0, 0, 1, 0, 1, 0, 0, 0},
        {"3 vertices, the program changed", 0, 1, 0, 0, 1, 0, 0, 0}, {"3 vertices, vertex buffers changed", 0, 0, 0, 1, 1, 0, 0, 0}, {"3 vertices, the blending changed", 0, 0, 0, 0, 1, 0, 0, 1}, {"3 vertices, all of it changed", 1, 1, 1, 1, 1, 0, 0, 1},
        {"600 vertices, nothing changed", 0, 0, 0, 0, 0, 0, 0, 0}, {"600 vertices of mapped memory, nothing changed", 0, 0, 0, 2, 0, 0, 0, 0}, {"600 vertices of other places, nothing else changed", 0, 0, 0, 1, 0, 0, 0, 0},
        {"600 vertices of other places, depth alone", 0, 0, 0, 1, 0, 1, 0, 0}, {"600 vertices, nothing reaching the picture", 0, 0, 0, 1, 0, 0, 1, 0}};
    for (int k = 0; k < 12; k++) {
        const u32 from = tests[k].vertices == 2 ? vbo[1] : vbo[0];
        for (int turn = 0; turn < 2; turn++) {  // (what it is built for is built in the first)
            glUseProgram(prog[tests[k].none ? 2 : 0]), glBindTexture(GL_TEXTURE_2D, smp[0]), glDisable(GL_BLEND);
            glColorMask(!tests[k].none, !tests[k].none, !tests[k].none, !tests[k].none);
            if (tests[k].raster) glEnable(GL_RASTERIZER_DISCARD);
            for (u32 u = 0; u < 3; u++) glBindBufferRange(GL_UNIFORM_BUFFER, u, ubo, u * 1024, 1024);
            glBindBuffer(GL_ARRAY_BUFFER, from);
            for (u32 a = 0; a < 2; a++) glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 32, (const void *)(size_t)(a * 16));
            glFinish();
            const u64 t0 = armGetSystemTick();
            for (u32 n = 0; n < DRAWS; n++) {
                if (tests[k].uniforms)
                    for (u32 u = 0; u < 3; u++) glBindBufferRange(GL_UNIFORM_BUFFER, u, ubo, ((n * 3 + u) % 4000) * 1024 % ((4 << 20) - 1024), 1024);
                if (tests[k].program) glUseProgram(prog[n & 1]);
                if (tests[k].texture) glBindTexture(GL_TEXTURE_2D, smp[n & 1]);
                if (tests[k].vertices)
                    for (u32 a = 0; a < 2; a++) glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 32, (const void *)(size_t)((n % MESHES) * VERTICES * 32 + a * 16));
                if (tests[k].blend) {
                    if (n & 1) glEnable(GL_BLEND);
                    else glDisable(GL_BLEND);
                }
                glDrawElements(GL_TRIANGLES, tests[k].few ? 3 : VERTICES, GL_UNSIGNED_SHORT, NULL);
            }
            glFlush();
            const u64 cpu = bench_us(t0);
            glFinish();
            if (turn) nx2_log("[draws] %s: %s: %u ns a draw in all, %u ns of it the processor's\n", which, tests[k].name, bench_us(t0) * 1000 / DRAWS, cpu * 1000 / DRAWS);
            glDisable(GL_RASTERIZER_DISCARD);
        }
    }
    glColorMask(1, 1, 1, 1), glDisable(GL_BLEND), glDisable(GL_DEPTH_TEST);
    for (int k = 0; k < 3; k++) glDeleteProgram(prog[k]);
    glDeleteFramebuffers(2, fbo), glDeleteTextures(1, tex[0]), glDeleteTextures(2, smp), glDeleteBuffers(1, &ubo), glDeleteBuffers(3, vbo), glDeleteBuffers(1, &ibo), glDeleteVertexArrays(1, &vao);
    while (glGetError()) {
    }
}
