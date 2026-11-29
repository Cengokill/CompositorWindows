#include "MotionBlurGpu.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace compositor::filters {
namespace {
using Microsoft::WRL::ComPtr;
// Same sum as the CPU kernel: each cell adds weight times the source pixel at its offset, then the
// total is rounded like the 8-bit filter output.
constexpr const char* shaderSource=R"(
struct Cell{int dx;int dy;float weight;float unused;};
Texture2D<uint4> source:register(t0);
StructuredBuffer<Cell> cells:register(t1);
RWTexture2D<uint4> target:register(u0);
cbuffer Params:register(b0){int width;int height;int count;int firstRow;int endRow;int3 padding;int4 sides;};
[numthreads(16,16,1)]
void motion(uint3 id:SV_DispatchThreadID){
    const int x=int(id.x),y=int(id.y)+firstRow;
    if(x>=width||y>=endRow)return;
    float4 sum=0;
    for(int i=0;i<count;++i){
        const Cell c=cells[i];int xs=x+c.dx,ys=y+c.dy;
        if(xs<0){if(sides.x==0)continue;xs=0;}else if(xs>=width){if(sides.y==0)continue;xs=width-1;}
        if(ys<0){if(sides.z==0)continue;ys=0;}else if(ys>=height){if(sides.w==0)continue;ys=height-1;}
        sum+=c.weight*float4(source.Load(int3(xs,ys,0)));
    }
    target[uint2(x,y)]=uint4(clamp(floor(sum+0.5),0,255));
}
)";
struct Params {std::int32_t width,height,count,firstRow,endRow,padding[3],sides[4];};
struct Device {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> params;ComPtr<ID3D11Query> done;
};
// A device-level failure (lost device, allocation): the call falls back to the CPU kernel.
struct DeviceFailure {};
void ok(HRESULT hr){if(FAILED(hr))throw DeviceFailure{};}
// The immediate context is single-threaded; the mutex also guards creation.
std::mutex mutex;
std::unique_ptr<Device> current;
bool unavailable=false;

std::unique_ptr<Device> create(){
    ComPtr<IDXGIFactory6> factory;if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return nullptr;
    ComPtr<IDXGIAdapter1> adapter;if(FAILED(factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&adapter))))return nullptr;
    // A software adapter is slower than the CPU kernel.
    DXGI_ADAPTER_DESC1 description{};if(FAILED(adapter->GetDesc1(&description))||(description.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))return nullptr;
    auto result=std::make_unique<Device>();const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
    if(FAILED(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,levels,1,D3D11_SDK_VERSION,&result->device,nullptr,&result->context)))return nullptr;
    ComPtr<ID3DBlob> code;
    if(FAILED(D3DCompile(shaderSource,std::strlen(shaderSource),"MotionBlur",nullptr,nullptr,"motion","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr)))return nullptr;
    if(FAILED(result->device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&result->shader)))return nullptr;
    D3D11_BUFFER_DESC params{};params.ByteWidth=sizeof(Params);params.Usage=D3D11_USAGE_DEFAULT;params.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    if(FAILED(result->device->CreateBuffer(&params,nullptr,&result->params)))return nullptr;
    const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};if(FAILED(result->device->CreateQuery(&query,&result->done)))return nullptr;
    return result;
}
// Leaves no resource bound to the shared context, including when cancellation throws.
struct Unbind {
    ID3D11DeviceContext* context;
    ~Unbind(){ID3D11UnorderedAccessView* view=nullptr;context->CSSetUnorderedAccessViews(0,1,&view,nullptr);
        ID3D11ShaderResourceView* inputs[2]{};context->CSSetShaderResources(0,2,inputs);context->CSSetShader(nullptr,nullptr,0);}
};
std::vector<std::uint8_t> run(Device& gpu,const std::vector<std::uint8_t>& rgba,int width,int height,const std::vector<MotionCell>& cells,
                              const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    auto* device=gpu.device.Get();auto* context=gpu.context.Get();
    D3D11_TEXTURE2D_DESC texture{};texture.Width=UINT(width);texture.Height=UINT(height);texture.MipLevels=1;texture.ArraySize=1;
    texture.Format=DXGI_FORMAT_R8G8B8A8_UINT;texture.SampleDesc.Count=1;texture.Usage=D3D11_USAGE_IMMUTABLE;texture.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA pixels{rgba.data(),UINT(width)*4,0};
    ComPtr<ID3D11Texture2D> input;ok(device->CreateTexture2D(&texture,&pixels,&input));
    ComPtr<ID3D11ShaderResourceView> inputView;ok(device->CreateShaderResourceView(input.Get(),nullptr,&inputView));
    texture.Usage=D3D11_USAGE_DEFAULT;texture.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> output;ok(device->CreateTexture2D(&texture,nullptr,&output));
    ComPtr<ID3D11UnorderedAccessView> outputView;ok(device->CreateUnorderedAccessView(output.Get(),nullptr,&outputView));
    D3D11_BUFFER_DESC buffer{};buffer.ByteWidth=UINT(cells.size()*sizeof(MotionCell));buffer.Usage=D3D11_USAGE_IMMUTABLE;buffer.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    buffer.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;buffer.StructureByteStride=sizeof(MotionCell);
    const D3D11_SUBRESOURCE_DATA terms{cells.data(),0,0};
    ComPtr<ID3D11Buffer> cellBuffer;ok(device->CreateBuffer(&buffer,&terms,&cellBuffer));
    ComPtr<ID3D11ShaderResourceView> cellView;ok(device->CreateShaderResourceView(cellBuffer.Get(),nullptr,&cellView));
    texture.Usage=D3D11_USAGE_STAGING;texture.BindFlags=0;texture.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;ok(device->CreateTexture2D(&texture,nullptr,&readback));

    const Unbind unbind{context};
    context->CSSetShader(gpu.shader.Get(),nullptr,0);
    ID3D11ShaderResourceView* inputs[]={inputView.Get(),cellView.Get()};context->CSSetShaderResources(0,2,inputs);
    ID3D11UnorderedAccessView* target=outputView.Get();context->CSSetUnorderedAccessViews(0,1,&target,nullptr);
    ID3D11Buffer* params=gpu.params.Get();context->CSSetConstantBuffers(0,1,&params);
    // Rows are dispatched in bands. Each band is resized to take about 100 ms, so that a slow GPU never
    // approaches the driver's two-second timeout and cancellation is checked between bands.
    const double rowWork=double(width)*double(cells.size());
    int band=std::clamp(int(2e9/rowWork),1,height);
    for(int first=0;first<height;){
        if(cancelled&&cancelled())throw std::runtime_error("Filter cancelled");
        const int rows=std::min(band,height-first);
        const Params values{width,height,std::int32_t(cells.size()),first,first+rows,{},{clampSides[0],clampSides[1],clampSides[2],clampSides[3]}};
        context->UpdateSubresource(gpu.params.Get(),0,nullptr,&values,0,0);
        const auto start=std::chrono::steady_clock::now();
        context->Dispatch(UINT((width+15)/16),UINT((rows+15)/16),1);context->End(gpu.done.Get());
        HRESULT state;while((state=context->GetData(gpu.done.Get(),nullptr,0,0))==S_FALSE)SwitchToThread();
        ok(state);
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        first+=rows;band=std::clamp(int(rows*std::clamp(100./std::max(ms,1.),.5,4.)),1,height);
    }
    context->CopyResource(readback.Get(),output.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};ok(context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::vector<std::uint8_t> result(rgba.size());
    for(int y=0;y<height;++y)std::memcpy(&result[std::size_t(y)*width*4],static_cast<const std::uint8_t*>(mapped.pData)+std::size_t(y)*mapped.RowPitch,std::size_t(width)*4);
    context->Unmap(readback.Get(),0);
    return result;
}
}
std::optional<std::vector<std::uint8_t>> motionBlurGpu(const std::vector<std::uint8_t>& rgba,int width,int height,
    const std::vector<MotionCell>& cells,const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    if(width<1||height<1||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||cells.empty()
       ||rgba.size()!=std::size_t(width)*height*4)return std::nullopt;
    std::unique_lock lock(mutex,std::try_to_lock);
    if(!lock.owns_lock()||unavailable)return std::nullopt;
    if(!current){current=create();if(!current){unavailable=true;return std::nullopt;}}
    try{return run(*current,rgba,width,height,cells,clampSides,cancelled);}
    // A lost or failed device is created again on the next call.
    catch(const DeviceFailure&){current.reset();return std::nullopt;}
}
}
