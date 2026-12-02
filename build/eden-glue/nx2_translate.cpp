// A copy of build/translator/nx2_translate.cpp for a program that has Eden's graphics core: built against Eden's own recompiler,
// which the two share (2026-11-28).
// The translator of build/hades-shaders/translate.cpp as a function a port calls on the console: a compiled shader of a Switch
// game's in, GLSL as the recompiler writes it out, with the lines tools/shaders.py reads beside it (where each texture's handle
// is, its storage buffers, its layer). What tools/shaders.py's fit() does to that text is done by nx2_fit.cpp.
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "shader_recompiler/backend/glsl/emit_glsl.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"
#include "shader_recompiler/host_translate_info.h"

// (with Eden's core in the program, its own answers to a failed check stand: build/translator/nx2_translate.cpp has the port's)

namespace {
class ShaderMemory final : public Shader::Environment {
public:
    ShaderMemory(const unsigned char *data, u32 size, u32 constants_at) : code{data}, length{size}, constants{constants_at} {
        if (size < 0x88) throw std::runtime_error("shader too short");
        u32 magic;
        std::memcpy(&magic, code, 4);
        if (magic == 0x12345679) {  // (a compute shader: no program header, its code from 0x100)
            if (size < 0x108) throw std::runtime_error("compute shader too short");
            sph = {};
            stage = Shader::Stage::Compute;
            start_address = 0x100;
            return;
        }
        std::memcpy(&sph, code + 0x30, sizeof sph);
        const u32 type = sph.common0.shader_type;
        if (type != 1 && type != 5) throw std::runtime_error("unexpected stage");
        stage = type == 1 ? Shader::Stage::VertexB : Shader::Stage::Fragment;
        start_address = 0x80;
    }
    u64 ReadInstruction(u32 addr) override {
        u64 word;
        if (addr > length || length - addr < 8) throw std::runtime_error("read past shader code");
        std::memcpy(&word, code + addr, 8);
        return word;
    }
    u32 ReadCbufValue(u32 index, u32 offset) override {
        if (index == 1 && constants && u64{constants} + offset + 4 <= length) {
            u32 value;
            std::memcpy(&value, code + constants + offset, 4);
            return value;
        }
        return (index << 16) | (offset >> 2);
    }
    Shader::TextureType ReadTextureType(u32) override { return Shader::TextureType::Color2D; }
    Shader::TexturePixelFormat ReadTexturePixelFormat(u32) override { return {}; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 1; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return stage == Shader::Stage::Compute ? local_size : static_cast<u32>(sph.common1.shader_local_memory_low_size); }
    u32 SharedMemorySize() const override { return shared_size; }
    std::array<u32, 3> WorkgroupSize() const override { return group; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<Shader::ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return {}; }
    void Dump(u64, u64) override {}
    std::array<u32, 3> group{1, 1, 1};
    u32 local_size = 0, shared_size = 0;
    bool compute() const { return stage == Shader::Stage::Compute; }
    bool vertex() const { return stage == Shader::Stage::VertexB; }

private:
    const unsigned char *code;
    u32 length, constants;
};

char *copy(const std::string &s) {
    char *out = static_cast<char *>(std::malloc(s.size() + 1));
    if (out) std::memcpy(out, s.c_str(), s.size() + 1);
    return out;
}
}  // namespace

std::string nx2_fit(const std::string &shader, char stage, const std::string &info);

// 0: translated, *text the GLSL as the port builds it (to be freed), *stage 'v', 'f' or 'c'. Otherwise *text says why not.
// compute: null, or five numbers of a compute shader's control section (its group's size, its two memories' sizes).
extern "C" int nx2_translate(const unsigned char *data, unsigned size, unsigned constants, const unsigned *compute, char **text, char *stage_out) {
    *text = nullptr;
    try {
        ShaderMemory env(data, size, constants);
        if (compute) {
            env.group = {compute[0], compute[1], compute[2]};
            env.local_size = compute[3], env.shared_size = compute[4];
        }
        Shader::ObjectPool<Shader::IR::Inst> instructions;
        Shader::ObjectPool<Shader::IR::Block> blocks;
        Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow_blocks;
        Shader::Maxwell::Flow::CFG cfg(env, flow_blocks, env.StartAddress());
        Shader::HostTranslateInfo host{};
        host.support_float16 = false;
        host.support_float64 = false;
        host.support_int64 = false;
        host.ApplyDescriptorLimitPolicy();
        auto program = Shader::Maxwell::TranslateProgram(instructions, blocks, env, cfg, host);
        Shader::Profile profile{};
        Shader::RuntimeInfo runtime{};
        runtime.previous_stage_stores.mask.set();
        Shader::Backend::Bindings bindings{};
        const std::string glsl = Shader::Backend::GLSL::EmitGLSL(profile, runtime, program, bindings);
        std::ostringstream info;
        if (program.info.requires_layer_emulation && Shader::IR::IsGeneric(program.info.emulated_layer))
            info << "layer " << Shader::IR::GenericAttributeIndex(program.info.emulated_layer) << ' ' << Shader::IR::GenericAttributeElement(program.info.emulated_layer) << '\n';
        for (const auto &desc : program.info.constant_buffer_descriptors) info << "cbuf " << desc.index << ' ' << desc.count << '\n';
        {
            std::size_t at = 0;
            for (const auto &desc : program.info.storage_buffers_descriptors) {
                info << "ssbo " << at << " bank " << desc.cbuf_index << " offset " << desc.cbuf_offset << " count " << desc.count << " written " << desc.is_written << '\n';
                at += desc.count;
            }
            at = 0;
            for (const auto &desc : program.info.image_descriptors) {
                info << "image " << at << " bank " << desc.cbuf_index << " offset " << desc.cbuf_offset << " count " << desc.count << '\n';
                at += desc.count;
            }
        }
        std::size_t binding = 0;
        for (const auto &desc : program.info.texture_buffer_descriptors) {
            info << "tex " << binding << ' ' << desc.cbuf_offset << ' ' << desc.count << ' ' << (desc.has_secondary ? desc.secondary_cbuf_offset : 0) << ' ' << desc.cbuf_index << '\n';
            binding += desc.count;
        }
        for (const auto &desc : program.info.texture_descriptors) {
            info << "tex " << binding << ' ' << desc.cbuf_offset << ' ' << desc.count << ' ' << (desc.has_secondary ? desc.secondary_cbuf_offset : 0) << ' ' << desc.cbuf_index << '\n';
            binding += desc.count;
        }
        const char stage = env.compute() ? 'c' : env.vertex() ? 'v' : 'f';
        if (stage_out) *stage_out = stage;
        *text = copy(nx2_fit(glsl, stage, info.str()));
        return *text ? 0 : 1;
    } catch (const std::exception &err) {
        *text = copy(err.what());
        return 1;
    } catch (...) {
        *text = copy("the translator gave up");
        return 1;
    }
}
