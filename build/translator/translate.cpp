
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <cstring>
#include <cstdlib>
#include "shader_recompiler/backend/glsl/emit_glsl.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/frontend/maxwell/control_flow.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"
#include "shader_recompiler/host_translate_info.h"

void AssertFailSoftImpl() { throw std::runtime_error("shader compiler assertion"); }
[[noreturn]] void AssertFatalImpl() { throw std::runtime_error("shader compiler reached an unsupported branch"); }

class ShaderFile final : public Shader::Environment {
public:
    // constants: where in the file the shader's own constants begin (its bank 1), or 0 when that isn't known
    explicit ShaderFile(const char *path, u32 constants_at = 0) : constants{constants_at} {
        std::ifstream input(path, std::ios::binary);
        code.assign(std::istreambuf_iterator<char>(input),{});
        if(code.size()<0x88) throw std::runtime_error("shader file too short");
        // (A compute shader: the other kind of header, 0x12345679, no program header, its code from 0x100. Its group's size
        // and its memories' sizes are in the control section the game gives with it: given here as arguments.)
        u32 magic; std::memcpy(&magic,code.data(),4);
        if(magic==0x12345679) {
            if(code.size()<0x108) throw std::runtime_error("compute shader file too short");
            sph={};
            stage=Shader::Stage::Compute;
            start_address=0x100;
            return;
        }
        std::memcpy(&sph,code.data()+0x30,sizeof sph);
        const u32 type=sph.common0.shader_type;
        if(type!=1 && type!=5) throw std::runtime_error("unexpected stage");
        stage=type==1 ? Shader::Stage::VertexB : Shader::Stage::Fragment;
        start_address=0x80;
    }
    u64 ReadInstruction(u32 addr) override {
        u64 word;
        if(addr>code.size() || code.size()-addr<8) throw std::runtime_error("read past shader code");
        std::memcpy(&word,code.data()+addr,8); return word;
    }
    u32 ReadCbufValue(u32 index,u32 offset) override {
        // The shader's own constants are read as they are: a table of places to jump to is among them, and the
        // recompiler follows it. Everything else gets a distinct handle (texture descriptors are looked up by it);
        // runtime constant loads stay in GLSL.
        if(index==1 && constants && u64{constants}+offset+4<=code.size()) {
            u32 value; std::memcpy(&value,code.data()+constants+offset,4); return value;
        }
        return (index << 16) | (offset >> 2);
    }
    Shader::TextureType ReadTextureType(u32) override { return Shader::TextureType::Color2D; }
    Shader::TexturePixelFormat ReadTexturePixelFormat(u32) override { return {}; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 1; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return stage==Shader::Stage::Compute ? local_size : sph.common1.shader_local_memory_low_size; }
    u32 SharedMemorySize() const override { return shared_size; }
    std::array<u32,3> WorkgroupSize() const override { return group; }
    std::array<u32,3> group{1,1,1};
    u32 local_size=0, shared_size=0;
    bool HasHLEMacroState() const override { return false; }
    std::optional<Shader::ReplaceConstant> GetReplaceConstBuffer(u32,u32) override { return {}; }
    void Dump(u64,u64) override {}
private:
    std::vector<char> code;
    u32 constants;
};

int main(int argc,char **argv) {
    // (file [constants]; or, for a compute shader: file constants group-x group-y group-z local-memory shared-memory)
    if(argc!=2 && argc!=3 && argc!=8) return 2;
    try {
        ShaderFile env(argv[1], argc>=3 ? static_cast<u32>(std::strtoul(argv[2],nullptr,0)) : 0);
        if(argc==8) {
            for(int k=0;k<3;k++) env.group[k]=static_cast<u32>(std::strtoul(argv[3+k],nullptr,0));
            env.local_size=static_cast<u32>(std::strtoul(argv[6],nullptr,0));
            env.shared_size=static_cast<u32>(std::strtoul(argv[7],nullptr,0));
        }
        Shader::ObjectPool<Shader::IR::Inst> instructions;
        Shader::ObjectPool<Shader::IR::Block> blocks;
        Shader::ObjectPool<Shader::Maxwell::Flow::Block> flow_blocks;
        Shader::Maxwell::Flow::CFG cfg(env,flow_blocks,env.StartAddress());
        Shader::HostTranslateInfo host{};
        host.support_float16=false;
        host.support_float64=false;
        host.support_int64=false;
        host.ApplyDescriptorLimitPolicy();
        auto program=Shader::Maxwell::TranslateProgram(instructions,blocks,env,cfg,host);
        Shader::Profile profile{};
        Shader::RuntimeInfo runtime{};
        runtime.previous_stage_stores.mask.set();
        Shader::Backend::Bindings bindings{};
        std::cout << Shader::Backend::GLSL::EmitGLSL(profile,runtime,program,bindings);
        // (a vertex shader that says which layer of a layered target its triangle goes to: the recompiler puts the layer in a
        // value passed on to the next stage, for a geometry shader to set; tools/shaders.py and the port make that one)
        if(program.info.requires_layer_emulation && Shader::IR::IsGeneric(program.info.emulated_layer))
            std::cerr<<"layer "<<Shader::IR::GenericAttributeIndex(program.info.emulated_layer)<<' '
                     <<Shader::IR::GenericAttributeElement(program.info.emulated_layer)<<'\n';
        // (what a compute shader reads and writes besides textures, for the port to bind: its uniform blocks, its storage
        // buffers and its images, each with where the game's handle or address for it is found)
        for(const auto &desc: program.info.constant_buffer_descriptors)
            std::cerr<<"cbuf "<<desc.index<<' '<<desc.count<<'\n';
        {
            std::size_t at=0;
            for(const auto &desc: program.info.storage_buffers_descriptors) {
                std::cerr<<"ssbo "<<at<<" bank "<<desc.cbuf_index<<" offset "<<desc.cbuf_offset<<" count "<<desc.count<<" written "<<desc.is_written<<'\n';
                at+=desc.count;
            }
            at=0;
            for(const auto &desc: program.info.image_descriptors) {
                std::cerr<<"image "<<at<<" bank "<<desc.cbuf_index<<" offset "<<desc.cbuf_offset<<" count "<<desc.count<<" type "<<static_cast<int>(desc.type)
                         <<" format "<<static_cast<int>(desc.format)<<" written "<<desc.is_written<<" read "<<desc.is_read<<'\n';
                at+=desc.count;
            }
        }
        std::size_t binding=0;
        for(const auto &desc: program.info.texture_buffer_descriptors) {
            std::cerr<<"tex "<<binding<<' '<<desc.cbuf_offset<<' '<<desc.count<<'\n';
            binding+=desc.count;
        }
        for(const auto &desc: program.info.texture_descriptors) {
            std::cerr<<"tex "<<binding<<' '<<desc.cbuf_offset<<' '<<desc.count<<'\n';
            // (the rest of what is known of it, for tools/shaders.py to tell two textures at one place apart)
            std::cerr<<"texmore "<<binding<<" bank "<<desc.cbuf_index<<" type "<<static_cast<int>(desc.type)<<" depth "<<desc.is_depth
                     <<" second "<<desc.has_secondary<<' '<<desc.secondary_cbuf_index<<' '<<desc.secondary_cbuf_offset
                     <<" shifts "<<desc.shift_left<<' '<<desc.secondary_shift_left<<'\n';
            binding+=desc.count;
        }
    } catch(const std::exception &err) {
        std::cerr<<err.what()<<'\n'; return 1;
    }
}
