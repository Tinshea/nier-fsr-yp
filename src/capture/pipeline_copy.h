#pragma once

#include <d3d12.h>

#include <cstdint>
#include <string>
#include <vector>

namespace capture {

// Copie complète d'une description de pipeline graphique (les pointeurs du jeu ne restent pas valables).
struct PipelineCopy {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    std::vector<uint8_t> vs, ps, ds, hs, gs;
    std::vector<D3D12_INPUT_ELEMENT_DESC> elements;
    std::vector<std::string> semantics;
    std::vector<D3D12_SO_DECLARATION_ENTRY> outputs;
    std::vector<std::string> output_names;
    std::vector<UINT> strides;

    explicit PipelineCopy(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) : desc(d) {
        const auto code = [](const D3D12_SHADER_BYTECODE& in, std::vector<uint8_t>& keep) {
            const auto* bytes = static_cast<const uint8_t*>(in.pShaderBytecode);
            keep.assign(bytes, bytes + (bytes ? in.BytecodeLength : 0));
            return D3D12_SHADER_BYTECODE{keep.empty() ? nullptr : keep.data(), keep.size()};
        };
        desc.VS = code(d.VS, vs);
        desc.PS = code(d.PS, ps);
        desc.DS = code(d.DS, ds);
        desc.HS = code(d.HS, hs);
        desc.GS = code(d.GS, gs);
        semantics.reserve(d.InputLayout.NumElements);
        for (UINT i = 0; i < d.InputLayout.NumElements; ++i) {
            semantics.emplace_back(d.InputLayout.pInputElementDescs[i].SemanticName);
        }
        for (UINT i = 0; i < d.InputLayout.NumElements; ++i) {
            elements.push_back(d.InputLayout.pInputElementDescs[i]);
            elements.back().SemanticName = semantics[i].c_str();
        }
        desc.InputLayout = {elements.empty() ? nullptr : elements.data(), static_cast<UINT>(elements.size())};
        output_names.reserve(d.StreamOutput.NumEntries);
        for (UINT i = 0; i < d.StreamOutput.NumEntries; ++i) {
            const char* name = d.StreamOutput.pSODeclaration[i].SemanticName;
            output_names.emplace_back(name ? name : "");
        }
        for (UINT i = 0; i < d.StreamOutput.NumEntries; ++i) {
            outputs.push_back(d.StreamOutput.pSODeclaration[i]);
            if (outputs.back().SemanticName) outputs.back().SemanticName = output_names[i].c_str();
        }
        strides.assign(d.StreamOutput.pBufferStrides, d.StreamOutput.pBufferStrides + d.StreamOutput.NumStrides);
        desc.StreamOutput.pSODeclaration = outputs.empty() ? nullptr : outputs.data();
        desc.StreamOutput.pBufferStrides = strides.empty() ? nullptr : strides.data();
        desc.CachedPSO = {};
        if (desc.pRootSignature) desc.pRootSignature->AddRef();  // gardée tant que la copie existe (jamais libérée)
    }
};

}  // namespace capture
