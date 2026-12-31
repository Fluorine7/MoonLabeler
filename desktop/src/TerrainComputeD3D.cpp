// SPDX-License-Identifier: GPL-3.0-or-later
#include "TerrainComputeBackend.h"
#include "TerrainComputeShader.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>
#include <stdexcept>

namespace moon::terrain {
namespace {
using Microsoft::WRL::ComPtr;

void check(HRESULT status) {
    if (FAILED(status))
        throw std::runtime_error("Direct3D terrain compute failed ("+std::to_string(status)+")");
}

// Load the shader compiler only on demand. A machine without the runtime
// compiler can still launch the application and render on the CPU.
struct Compiler {
    HMODULE module = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    ~Compiler() { if (module) FreeLibrary(module); }

    void build(ID3D11Device *device, ID3D11ComputeShader **output) const {
        auto compile = module ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(module, "D3DCompile")) : nullptr;
        if (!compile) throw std::runtime_error("No system D3DCompiler");
        ComPtr<ID3DBlob> code, error;
        const auto status = compile(shader, sizeof(shader)-1, "terrain", nullptr, nullptr,
                                    "moon_terrain", "cs_5_0", D3DCOMPILE_IEEE_STRICTNESS, 0,
                                    &code, &error);
        if (FAILED(status) && error && error->GetBufferSize()) {
            // Some runtime compilers return a diagnostic without a trailing NUL.
            const auto *bytes=static_cast<const char *>(error->GetBufferPointer());
            throw std::runtime_error(std::string(bytes,error->GetBufferSize()));
        }
        check(status);
        check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                          nullptr, output));
    }
};

ComPtr<ID3D11Buffer> buffer(ID3D11Device *device, UINT count, UINT bind, const void *data = nullptr) {
    D3D11_BUFFER_DESC spec{};
    spec.ByteWidth = count*4;
    spec.BindFlags = bind;
    if (bind) {
        spec.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
        spec.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        spec.StructureByteStride = 4;
    } else {
        spec.Usage = D3D11_USAGE_STAGING;
        spec.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    }
    D3D11_SUBRESOURCE_DATA initial{data,0,0};
    ComPtr<ID3D11Buffer> result;
    check(device->CreateBuffer(&spec, data ? &initial : nullptr, &result));
    return result;
}

struct D3DStrip : Dispatch {
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Buffer> coords, parameters, result, readback;

    ~D3DStrip() override {
        // The immediate context holds references to all currently bound views.
        if (context) context->ClearState();
    }

    void run(const float *positions, const float *params, std::uint32_t *values, int count) override {
        const UINT bytes = UINT(count)*4;
        D3D11_BOX region{0, 0, 0, bytes*6, 1, 1};
        context->UpdateSubresource(coords.Get(), 0, &region, positions, 0, 0);
        context->UpdateSubresource(parameters.Get(), 0, nullptr, params, 0, 0);
        context->Dispatch((count+255)/256, 1, 1);
        region.right = bytes;
        context->CopySubresourceRegion(readback.Get(), 0, 0, 0, 0, result.Get(), 0, &region);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped));
        std::memcpy(values, mapped.pData, bytes);
        context->Unmap(readback.Get(), 0);
    }
};

struct D3DBackend : Backend {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> pipeline;

    D3DBackend() {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &level, 1,
                                D3D11_SDK_VERSION, &device, nullptr, &context));
        ComPtr<IDXGIDevice> graphics;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter1> info;
        check(device.As(&graphics));
        check(graphics->GetAdapter(&adapter));
        check(adapter.As(&info));
        DXGI_ADAPTER_DESC1 description{};
        check(info->GetDesc1(&description));
        if (description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            throw std::runtime_error("No hardware Direct3D device");
        char label[512]{};
        WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, label, sizeof(label), nullptr, nullptr);
        name = std::string(label) + " · Direct3D 11";
        Compiler{}.build(device.Get(), &pipeline);
    }

    std::unique_ptr<Dispatch> prepare(const float *dem, int cells, int capacity) override {
        auto work = std::make_unique<D3DStrip>();
        work->context = context;
        const UINT input = D3D11_BIND_SHADER_RESOURCE;
        auto grid = buffer(device.Get(), cells, input, dem);
        work->coords = buffer(device.Get(), capacity*6, input);
        work->parameters = buffer(device.Get(), 27, input);
        work->result = buffer(device.Get(), capacity, D3D11_BIND_UNORDERED_ACCESS);
        work->readback = buffer(device.Get(), capacity, 0);
        ComPtr<ID3D11ShaderResourceView> heights, coords, parameters;
        check(device->CreateShaderResourceView(grid.Get(), nullptr, &heights));
        check(device->CreateShaderResourceView(work->coords.Get(), nullptr, &coords));
        check(device->CreateShaderResourceView(work->parameters.Get(), nullptr, &parameters));
        ComPtr<ID3D11UnorderedAccessView> output;
        check(device->CreateUnorderedAccessView(work->result.Get(), nullptr, &output));
        ID3D11ShaderResourceView *sources[] = {heights.Get(), coords.Get(), parameters.Get()};
        context->CSSetShader(pipeline.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 3, sources);
        context->CSSetUnorderedAccessViews(0, 1, output.GetAddressOf(), nullptr);
        return work;
    }
};
} // namespace

std::unique_ptr<Backend> openDevice() {
    return std::make_unique<D3DBackend>();
}
} // namespace moon::terrain
