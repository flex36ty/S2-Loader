// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own compiled shaders made into Vulkan's (SPIR-V) on the console, for Native's drawing straight into Vulkan (runtime/glvk.c): with
// Eden's shader recompiler, which is in the program already. A program's stages are made together, as they have to agree: what the vertex stage
// gives, and which numbers the things they read have. Beside the words comes what each number is, in the terms of NVN's side: which of a stage's
// blocks, storage buffers, textures and images, by the place of its handle in the bank of handles.
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/runtime_info.h"
#include "nx2_spirv.h"

// The recompiler's own checks end the program when one doesn't hold (they are assert()s in the library that writes SPIR-V): while a shader is being
// made, that shader isn't, and the reason is said.
static thread_local int making_spirv;
extern "C" void __real___assert_func(const char* file, int line, const char* func, const char* what);
extern "C" void __wrap___assert_func(const char* file, int line, const char* func, const char* what) {
    if (making_spirv) {
        making_spirv = 0;
        throw std::runtime_error(std::string("a check of the recompiler's: ") + (what ? what : "?") + " in " + (func ? func : "?"));
    }
    __real___assert_func(file, line, func, what);
}
namespace {
// (what a shader's handles of textures are isn't known as it is made: by what it asks of each; the bank they are in is told)
class Memory final : public Shader::Environment {
public:
    Memory(const Nx2SpirvIn& in) : code{in.data}, length{in.size}, constants{in.constants}, bound{in.texture_bank} {
        if (length < 0x88) throw std::runtime_error("too short for a shader");
        u32 magic;
        std::memcpy(&magic, code, 4);
        if (in.compute) {
            sph = {};
            stage = Shader::Stage::Compute;
            start_address = in.start ? in.start : magic == 0x12345679 ? 0x100 : 0x30;
            group = {in.compute[0], in.compute[1], in.compute[2]};
            local_size = in.compute[3], shared_size = in.compute[4];
            return;
        }
        std::memcpy(&sph, code + 0x30, sizeof sph);
        switch (sph.common0.shader_type) {
        case 1: stage = Shader::Stage::VertexB; break;
        case 2: stage = Shader::Stage::TessellationControl; break;
        case 3: stage = Shader::Stage::TessellationEval; break;
        case 4: stage = Shader::Stage::Geometry; break;
        case 5: stage = Shader::Stage::Fragment; break;
        default: throw std::runtime_error("a stage that isn't known");
        }
        start_address = 0x80;
    }
    u64 ReadInstruction(u32 at) override {
        u64 word;
        if (at > length || length - at < 8) throw std::runtime_error("a read past the shader's code");
        std::memcpy(&word, code + at, 8);
        return word;
    }
    u32 ReadCbufValue(u32 index, u32 offset) override {
        if (index == 1 && constants && u64{constants} + offset + 4 <= length) {
            u32 value;
            std::memcpy(&value, code + constants + offset, 4);
            return value;
        }
        return index << 16 | offset >> 2;
    }
    Shader::TextureType ReadTextureType(u32 handle) override { return type_of ? type_of(of, handle) : Shader::TextureType::Color2D; }
    Shader::TexturePixelFormat ReadTexturePixelFormat(u32) override { return {}; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 1; }
    u32 TextureBoundBuffer() const override { return bound; }
    u32 LocalMemorySize() const override {
        if (stage == Shader::Stage::Compute) return local_size;
        return static_cast<u32>(sph.LocalMemorySize()) + sph.common3.shader_local_memory_crs_size;
    }
    u32 SharedMemorySize() const override { return shared_size; }
    std::array<u32, 3> WorkgroupSize() const override { return group; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<Shader::ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return {}; }
    void Dump(u64, u64) override {}
    std::array<u32, 3> group{1, 1, 1};
    u32 local_size = 0, shared_size = 0;
    Shader::TextureType (*type_of)(void*, u32) = nullptr;
    void* of = nullptr;

private:
    const unsigned char* code;
    u32 length, constants, bound;
};

Shader::Profile profile_of(const Nx2SpirvHost& h) {
    Shader::Profile p{};
    p.supported_spirv = 0x00010500;
    p.unified_descriptor_binding = true;
    p.support_descriptor_aliasing = true;
    p.support_int8 = h.int8, p.support_int16 = h.int16, p.support_int64 = h.int64;
    p.support_uniform_and_storage_buffer_8bit = p.support_storage_buffer_8bit = h.storage8;
    p.support_uniform_and_storage_buffer_16bit = p.support_storage_buffer_16bit = h.storage16;
    p.support_vertex_instance_id = false;
    p.support_float_controls = true, p.support_separate_denorm_behavior = true, p.support_separate_rounding_mode = true;
    p.support_fp16_denorm_preserve = h.keep16, p.support_fp32_denorm_preserve = h.keep32, p.support_fp16_denorm_flush = h.flush16, p.support_fp32_denorm_flush = h.flush32;
    p.support_fp16_signed_zero_nan_preserve = h.float16, p.support_fp32_signed_zero_nan_preserve = true, p.support_fp64_signed_zero_nan_preserve = h.float64;
    p.support_explicit_workgroup_layout = h.workgroup_layout;
    p.support_quad_shuffles = true, p.support_vote = true, p.support_shuffle_relative = true;
    p.support_viewport_index_layer_non_geometry = h.layer;
    p.support_typeless_image_loads = h.typeless_loads;
    p.support_demote_to_helper_invocation = true;
    p.support_int64_atomics = h.atomic64;
    p.support_derivative_control = true;
    p.support_native_ndc = h.depth_clip_control;
    p.support_multi_viewport = true, p.support_geometry_streams = true;
    p.support_sampled_image_array_nonuniform_indexing = p.support_storage_image_array_nonuniform_indexing = true;
    p.support_uniform_texel_buffer_array_nonuniform_indexing = p.support_storage_texel_buffer_array_nonuniform_indexing = true;
    p.max_subgroup_size = 32, p.warp_size_potentially_larger_than_guest = false;
    p.min_ssbo_alignment = h.ssbo_alignment ? h.ssbo_alignment : 16;
    p.max_user_clip_distances = 8;
    return p;
}
Shader::HostTranslateInfo host_of(const Nx2SpirvHost& h) {
    Shader::HostTranslateInfo t{};
    t.min_ssbo_alignment = h.ssbo_alignment ? h.ssbo_alignment : 16;
    t.support_float64 = h.float64, t.support_float16 = h.float16, t.support_int64 = h.int64;
    t.support_snorm_render_buffer = true, t.support_viewport_index_layer = h.layer, t.support_conditional_barrier = true;
    t.ApplyDescriptorLimitPolicy();
    return t;
}
void add(Nx2SpirvOut& out, u32 stage, u32 kind, u32 binding, u32 count, u32 a, u32 b, u32 c, u32 d = 0) {
    if (out.things >= NX2_SPIRV_THINGS) throw std::runtime_error("more things are read than there is room for");
    out.thing[out.things++] = Nx2SpirvThing{static_cast<unsigned char>(stage), static_cast<unsigned char>(kind), static_cast<unsigned short>(count), binding, a, b, c, d};
}
// (the numbers in the order the recompiler gives them: emit_spirv's DefineConstantBuffers, DefineStorageBuffers, and so on)
void describe(Nx2SpirvOut& out, const Shader::Info& info, u32 stage, u32 binding) {
    for (const auto& d : info.constant_buffer_descriptors) {
        add(out, stage, NX2_SPIRV_BLOCK, binding, d.count, d.index, info.constant_buffer_used_sizes[d.index], 0);
        binding += d.count;
    }
    for (const auto& d : info.storage_buffers_descriptors) {
        add(out, stage, NX2_SPIRV_STORAGE, binding, d.count, d.cbuf_index, d.cbuf_offset, d.is_written);
        binding += d.count;
    }
    for (const auto& d : info.texture_buffer_descriptors) {
        add(out, stage, NX2_SPIRV_TEXTURE_BUFFER, binding, d.count, d.cbuf_index, d.cbuf_offset, 0);
        binding += 1;
    }
    for (const auto& d : info.image_buffer_descriptors) {
        add(out, stage, NX2_SPIRV_IMAGE_BUFFER, binding, d.count, d.cbuf_index, d.cbuf_offset, d.is_written);
        binding += 1;
    }
    for (const auto& d : info.texture_descriptors) {
        add(out, stage, NX2_SPIRV_TEXTURE, binding, d.count, d.cbuf_index, d.cbuf_offset, static_cast<u32>(d.type) | static_cast<u32>(d.is_depth) << 8 | static_cast<u32>(d.is_multisample) << 9 | static_cast<u32>(d.has_secondary) << 10, d.secondary_cbuf_offset);
        binding += 1;
    }
    for (const auto& d : info.image_descriptors) {
        add(out, stage, NX2_SPIRV_IMAGE, binding, d.count, d.cbuf_index, d.cbuf_offset, static_cast<u32>(d.type) | static_cast<u32>(d.format) << 8 | static_cast<u32>(d.is_written) << 16 | static_cast<u32>(d.is_read) << 17);
        binding += 1;
    }
}
void say(Nx2SpirvOut* out, const char* text) {
    std::strncpy(out->why, text, sizeof out->why - 1);
}
}  // namespace

// A program of up to five stages (or one of compute): 0 when it is made. The words are to be freed (nx2_spirv_free).
extern "C" int nx2_spirv_make(const Nx2SpirvIn* in, unsigned stages, const Nx2SpirvState* state, const Nx2SpirvHost* host, Nx2SpirvOut* out) {
    std::memset(out, 0, sizeof *out);
    making_spirv = 1;
    try {
        if (!stages || stages > 5) throw std::runtime_error("no stages, or too many");
        const Shader::Profile profile = profile_of(*host);
        const Shader::HostTranslateInfo translate = host_of(*host);
        Shader::ObjectPool<Shader::IR::Inst> instructions;
        Shader::ObjectPool<Shader::IR::Block> blocks;
        Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow;
        std::vector<std::unique_ptr<Memory>> memory;
        std::vector<Shader::IR::Program> programs;
        memory.reserve(stages), programs.reserve(stages);
        for (unsigned k = 0; k < stages; k++) {
            memory.push_back(std::make_unique<Memory>(in[k]));
            Memory& env = *memory.back();
            env.type_of = reinterpret_cast<Shader::TextureType (*)(void*, u32)>(state->texture_type), env.of = state->of;
            Shader::Maxwell::Flow::CFG cfg(env, flow, env.StartAddress());
            programs.push_back(Shader::Maxwell::TranslateProgram(instructions, blocks, env, cfg, translate));
        }
        Shader::Backend::Bindings bindings{};
        const Shader::IR::Program* before = nullptr;
        for (unsigned k = 0; k < stages; k++) {
            Shader::IR::Program& program = programs[k];
            Shader::RuntimeInfo runtime{};
            if (before) {
                runtime.previous_stage_stores = before->info.stores;
                runtime.previous_stage_legacy_stores_mapping = before->info.legacy_stores_mapping;
            } else {
                runtime.previous_stage_stores.mask.set();
            }
            const bool last_before_pixels = k + 1 == stages || programs[k + 1].stage == Shader::Stage::Fragment;
            if (program.stage == Shader::Stage::VertexB)
                for (unsigned a = 0; a < 32; a++) runtime.generic_input_types[a] = static_cast<Shader::AttributeType>(state->attribute[a]);
            if (program.stage != Shader::Stage::Fragment && program.stage != Shader::Stage::Compute && last_before_pixels) {
                runtime.convert_depth_mode = state->depth_minus_one_to_one;
                if (state->topology == 0) runtime.fixed_state_point_size = state->point_size;
            }
            if (program.stage == Shader::Stage::Fragment && state->alpha_test) {
                runtime.alpha_test_func = static_cast<Shader::CompareFunction>(state->alpha_test - 1);
                runtime.alpha_test_reference = state->alpha_reference;
            }
            if (program.stage == Shader::Stage::Fragment) {
                for (unsigned k2 = 0; k2 < 8; k2++)
                    runtime.color_output_types[k2] = state->color_unsigned >> k2 & 1 ? Shader::AttributeType::UnsignedInt : state->color_signed >> k2 & 1 ? Shader::AttributeType::SignedInt : Shader::AttributeType::Float;
                runtime.dual_source_blend = state->dual_source != 0;
            }
            runtime.input_topology = state->topology == 0 ? Shader::InputTopology::Points : state->topology <= 3 ? Shader::InputTopology::Lines : Shader::InputTopology::Triangles;
            runtime.y_negate = state->y_negate;
            Shader::Maxwell::ConvertLegacyToGeneric(program, runtime);
            describe(*out, program.info, static_cast<u32>(program.stage), bindings.unified);
            const std::vector<u32> words = Shader::Backend::SPIRV::EmitSPIRV(profile, runtime, program, bindings);
            out->stage[k].kind = static_cast<unsigned>(program.stage);
            out->stage[k].count = static_cast<unsigned>(words.size());
            out->stage[k].words = static_cast<unsigned*>(std::malloc(words.size() * 4));
            if (!out->stage[k].words) throw std::runtime_error("no memory");
            std::memcpy(out->stage[k].words, words.data(), words.size() * 4);
            for (unsigned a = 0; a < 32; a++)
                if (program.stage == Shader::Stage::VertexB && program.info.loads.Generic(a)) out->attributes |= 1u << a;
            if (program.stage == Shader::Stage::Fragment)
                for (unsigned c = 0; c < 8; c++)
                    if (program.info.stores_frag_color[c]) out->colors |= 1u << c;
            before = &program;
            out->stages = k + 1;
        }
        out->bindings = bindings.unified;
        making_spirv = 0;
        out->rescaling = bindings.texture_scaling_index | bindings.image_scaling_index << 16;
        return 0;
    } catch (const std::exception& error) {
        say(out, error.what());
    } catch (...) {
        say(out, "the recompiler gave up");
    }
    making_spirv = 0;
    for (auto& s : out->stage) std::free(s.words), s.words = nullptr;
    out->stages = 0;
    return 1;
}
extern "C" void nx2_spirv_free(Nx2SpirvOut* out) {
    for (auto& s : out->stage) std::free(s.words), s.words = nullptr, s.count = 0;
}
