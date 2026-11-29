#include "BlurGpu.h"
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
// The same sums as the CPU kernels, rounded like the 8-bit filter output.
constexpr const char* shaderSource=R"(
struct Cell{int dx;int dy;float weight;float unused;};
Texture2D<uint4> source:register(t0);
StructuredBuffer<Cell> cells:register(t1);
StructuredBuffer<float> weights:register(t2);
Texture2D<float4> rowsIn:register(t3);
RWTexture2D<uint4> target:register(u0);
RWTexture2D<float4> rowsOut:register(u1);
cbuffer Params:register(b0){int width;int height;int count;int firstRow;int endRow;int left;int right;int unused;int4 sides;};
bool column(inout int x){if(x<0){if(sides.x==0)return false;x=0;}else if(x>=width){if(sides.y==0)return false;x=width-1;}return true;}
bool row(inout int y){if(y<0){if(sides.z==0)return false;y=0;}else if(y>=height){if(sides.w==0)return false;y=height-1;}return true;}
uint4 rounded(float4 sum){return uint4(clamp(floor(sum+0.5),0,255));}
[numthreads(16,16,1)]
void motion(uint3 id:SV_DispatchThreadID){
    const int x=left+int(id.x),y=firstRow+int(id.y);
    if(x>=right||y>=endRow)return;
    float4 sum=0;
    for(int i=0;i<count;++i){const Cell c=cells[i];int xs=x+c.dx,ys=y+c.dy;if(!column(xs)||!row(ys))continue;sum+=c.weight*float4(source.Load(int3(xs,ys,0)));}
    target[uint2(x,y)]=rounded(sum);
}
[numthreads(16,16,1)]
void gaussianRows(uint3 id:SV_DispatchThreadID){
    const int x=left+int(id.x),y=firstRow+int(id.y);
    if(x>=right||y>=endRow)return;
    const int r=count/2;float4 sum=0;
    for(int i=0;i<count;++i){int xs=x+i-r;if(!column(xs))continue;sum+=weights[i]*float4(source.Load(int3(xs,y,0)));}
    rowsOut[uint2(x,y)]=sum;
}
[numthreads(16,16,1)]
void gaussianColumns(uint3 id:SV_DispatchThreadID){
    const int x=left+int(id.x),y=firstRow+int(id.y);
    if(x>=right||y>=endRow)return;
    const int r=count/2;float4 sum=0;
    for(int i=0;i<count;++i){int ys=y+i-r;if(!row(ys))continue;sum+=weights[i]*rowsIn.Load(int3(x,ys,0));}
    target[uint2(x,y)]=rounded(sum);
}
)";
struct Params {std::int32_t width,height,count,firstRow,endRow,left,right,unused,sides[4];};
struct Device {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11ComputeShader> motion,gaussianRows,gaussianColumns;
    ComPtr<ID3D11Buffer> params;ComPtr<ID3D11Query> done;
};
// Out of video memory: the call falls back to the CPU kernel and the device is kept.
struct OutOfMemory {};
// A lost or removed device: the call falls back to the CPU kernel and the device is created again.
struct DeviceFailure {};
void ok(HRESULT hr){if(hr==E_OUTOFMEMORY)throw OutOfMemory{};if(FAILED(hr))throw DeviceFailure{};}
// The immediate context is single-threaded; the mutex also guards creation.
std::mutex mutex;
std::unique_ptr<Device> current;
bool unavailable=false;

ComPtr<ID3D11ComputeShader> compile(ID3D11Device* device,const char* entry){
    ComPtr<ID3DBlob> code,errors;ComPtr<ID3D11ComputeShader> shader;
    if(FAILED(D3DCompile(shaderSource,std::strlen(shaderSource),"BlurGpu",nullptr,nullptr,entry,"cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors))){
        // The compiler's message goes to the debugger; the GPU path then stays off for this session.
        if(errors)OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
        return nullptr;
    }
    if(FAILED(device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader)))return nullptr;
    return shader;
}
std::unique_ptr<Device> create(){
    ComPtr<IDXGIFactory6> factory;if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))return nullptr;
    ComPtr<IDXGIAdapter1> adapter;if(FAILED(factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&adapter))))return nullptr;
    // A software adapter is slower than the CPU kernels.
    DXGI_ADAPTER_DESC1 description{};if(FAILED(adapter->GetDesc1(&description))||(description.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))return nullptr;
    auto result=std::make_unique<Device>();const D3D_FEATURE_LEVEL levels[]={D3D_FEATURE_LEVEL_11_0};
    if(FAILED(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,levels,1,D3D11_SDK_VERSION,&result->device,nullptr,&result->context)))return nullptr;
    auto* device=result->device.Get();
    result->motion=compile(device,"motion");result->gaussianRows=compile(device,"gaussianRows");result->gaussianColumns=compile(device,"gaussianColumns");
    if(!result->motion||!result->gaussianRows||!result->gaussianColumns)return nullptr;
    D3D11_BUFFER_DESC params{};params.ByteWidth=sizeof(Params);params.Usage=D3D11_USAGE_DEFAULT;params.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    if(FAILED(device->CreateBuffer(&params,nullptr,&result->params)))return nullptr;
    const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};if(FAILED(device->CreateQuery(&query,&result->done)))return nullptr;
    return result;
}
// Leaves no resource bound to the shared context, including when cancellation throws.
struct Unbind {
    ID3D11DeviceContext* context;
    ~Unbind(){ID3D11UnorderedAccessView* views[2]{};context->CSSetUnorderedAccessViews(0,2,views,nullptr);
        ID3D11ShaderResourceView* inputs[4]{};context->CSSetShaderResources(0,4,inputs);context->CSSetShader(nullptr,nullptr,0);}
};
D3D11_TEXTURE2D_DESC textureDescription(int width,int height,DXGI_FORMAT format,D3D11_USAGE usage,UINT bind){
    D3D11_TEXTURE2D_DESC texture{};texture.Width=UINT(width);texture.Height=UINT(height);texture.MipLevels=1;texture.ArraySize=1;
    texture.Format=format;texture.SampleDesc.Count=1;texture.Usage=usage;texture.BindFlags=bind;return texture;
}
ComPtr<ID3D11ShaderResourceView> sourceTexture(ID3D11Device* device,const std::vector<std::uint8_t>& rgba,int width,int height){
    const auto texture=textureDescription(width,height,DXGI_FORMAT_R8G8B8A8_UINT,D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE);
    const D3D11_SUBRESOURCE_DATA pixels{rgba.data(),UINT(width)*4,0};
    ComPtr<ID3D11Texture2D> input;ok(device->CreateTexture2D(&texture,&pixels,&input));
    ComPtr<ID3D11ShaderResourceView> view;ok(device->CreateShaderResourceView(input.Get(),nullptr,&view));return view;
}
template<class T> ComPtr<ID3D11ShaderResourceView> structured(ID3D11Device* device,const std::vector<T>& values){
    D3D11_BUFFER_DESC buffer{};buffer.ByteWidth=UINT(values.size()*sizeof(T));buffer.Usage=D3D11_USAGE_IMMUTABLE;buffer.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    buffer.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;buffer.StructureByteStride=sizeof(T);
    const D3D11_SUBRESOURCE_DATA data{values.data(),0,0};
    ComPtr<ID3D11Buffer> resource;ok(device->CreateBuffer(&buffer,&data,&resource));
    ComPtr<ID3D11ShaderResourceView> view;ok(device->CreateShaderResourceView(resource.Get(),nullptr,&view));return view;
}
// Rows [begin, end) are dispatched in bands. Each band is resized to take about 100 ms, so that a slow GPU
// never approaches the driver's two-second timeout, and cancellation is checked between bands.
void dispatchBands(Device& gpu,ID3D11ComputeShader* shader,Params values,int begin,int end,double rowWork,const std::function<bool()>& cancelled){
    auto* context=gpu.context.Get();context->CSSetShader(shader,nullptr,0);
    int band=std::clamp(int(2e9/std::max(rowWork,1.)),1,end-begin);
    for(int first=begin;first<end;){
        if(cancelled&&cancelled())throw std::runtime_error("Filter cancelled");
        const int rows=std::min(band,end-first);values.firstRow=first;values.endRow=first+rows;
        context->UpdateSubresource(gpu.params.Get(),0,nullptr,&values,0,0);
        const auto start=std::chrono::steady_clock::now();
        context->Dispatch(UINT((values.right-values.left+15)/16),UINT((rows+15)/16),1);context->End(gpu.done.Get());
        HRESULT state;while((state=context->GetData(gpu.done.Get(),nullptr,0,0))==S_FALSE)SwitchToThread();
        ok(state);
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        first+=rows;band=std::clamp(int(rows*std::clamp(100./std::max(ms,1.),.5,4.)),1,end-begin);
    }
}
// Copies rows [top, bottom) and columns [left, right) of an RGBA8 texture; the rest stays zero.
std::vector<std::uint8_t> read(Device& gpu,ID3D11Texture2D* output,int width,int height,BlurRegion region){
    const auto texture=textureDescription(width,height,DXGI_FORMAT_R8G8B8A8_UINT,D3D11_USAGE_STAGING,0);
    auto staging=texture;staging.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> readback;ok(gpu.device->CreateTexture2D(&staging,nullptr,&readback));
    gpu.context->CopyResource(readback.Get(),output);
    D3D11_MAPPED_SUBRESOURCE mapped{};ok(gpu.context->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped));
    std::vector<std::uint8_t> result(std::size_t(width)*height*4);const std::size_t span=std::size_t(region.right-region.left)*4;
    for(int y=region.top;y<region.bottom;++y)
        std::memcpy(&result[(std::size_t(y)*width+region.left)*4],static_cast<const std::uint8_t*>(mapped.pData)+std::size_t(y)*mapped.RowPitch+std::size_t(region.left)*4,span);
    gpu.context->Unmap(readback.Get(),0);
    return result;
}
std::vector<std::uint8_t> runMotion(Device& gpu,const std::vector<std::uint8_t>& rgba,int width,int height,const std::vector<MotionCell>& cells,
                                    const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    auto* device=gpu.device.Get();auto* context=gpu.context.Get();
    const auto input=sourceTexture(device,rgba,width,height);const auto cellView=structured(device,cells);
    const auto texture=textureDescription(width,height,DXGI_FORMAT_R8G8B8A8_UINT,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS);
    ComPtr<ID3D11Texture2D> output;ok(device->CreateTexture2D(&texture,nullptr,&output));
    ComPtr<ID3D11UnorderedAccessView> outputView;ok(device->CreateUnorderedAccessView(output.Get(),nullptr,&outputView));
    const Unbind unbind{context};
    ID3D11ShaderResourceView* inputs[]={input.Get(),cellView.Get()};context->CSSetShaderResources(0,2,inputs);
    ID3D11UnorderedAccessView* target=outputView.Get();context->CSSetUnorderedAccessViews(0,1,&target,nullptr);
    ID3D11Buffer* params=gpu.params.Get();context->CSSetConstantBuffers(0,1,&params);
    const Params values{width,height,std::int32_t(cells.size()),0,0,0,width,0,{clampSides[0],clampSides[1],clampSides[2],clampSides[3]}};
    dispatchBands(gpu,gpu.motion.Get(),values,0,height,double(width)*double(cells.size()),cancelled);
    return read(gpu,output.Get(),width,height,{0,0,width,height});
}
std::vector<std::uint8_t> runGaussian(Device& gpu,const std::vector<std::uint8_t>& rgba,int width,int height,const std::vector<float>& weights,BlurRegion region,
                                      const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    auto* device=gpu.device.Get();auto* context=gpu.context.Get();
    const int r=int(weights.size()/2),passTop=std::max(0,region.top-r),passBottom=std::min(height,region.bottom+r);
    const auto input=sourceTexture(device,rgba,width,height);const auto weightView=structured(device,weights);
    const auto rowsTexture=textureDescription(width,height,DXGI_FORMAT_R32G32B32A32_FLOAT,D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS);
    ComPtr<ID3D11Texture2D> rows;ok(device->CreateTexture2D(&rowsTexture,nullptr,&rows));
    ComPtr<ID3D11ShaderResourceView> rowsView;ok(device->CreateShaderResourceView(rows.Get(),nullptr,&rowsView));
    ComPtr<ID3D11UnorderedAccessView> rowsTarget;ok(device->CreateUnorderedAccessView(rows.Get(),nullptr,&rowsTarget));
    const auto texture=textureDescription(width,height,DXGI_FORMAT_R8G8B8A8_UINT,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS);
    ComPtr<ID3D11Texture2D> output;ok(device->CreateTexture2D(&texture,nullptr,&output));
    ComPtr<ID3D11UnorderedAccessView> outputView;ok(device->CreateUnorderedAccessView(output.Get(),nullptr,&outputView));
    const Unbind unbind{context};
    ID3D11Buffer* params=gpu.params.Get();context->CSSetConstantBuffers(0,1,&params);
    const Params values{width,height,std::int32_t(weights.size()),0,0,region.left,region.right,0,{clampSides[0],clampSides[1],clampSides[2],clampSides[3]}};
    const double rowWork=double(region.right-region.left)*double(weights.size());
    // Horizontal pass: the kept columns, over every row the vertical taps read.
    ID3D11ShaderResourceView* rowInputs[]={input.Get(),nullptr,weightView.Get()};context->CSSetShaderResources(0,3,rowInputs);
    ID3D11UnorderedAccessView* rowTargets[]={nullptr,rowsTarget.Get()};context->CSSetUnorderedAccessViews(0,2,rowTargets,nullptr);
    dispatchBands(gpu,gpu.gaussianRows.Get(),values,passTop,passBottom,rowWork,cancelled);
    // Vertical pass reads the horizontal result, so it is unbound as a target first.
    ID3D11UnorderedAccessView* columnTargets[]={outputView.Get(),nullptr};context->CSSetUnorderedAccessViews(0,2,columnTargets,nullptr);
    ID3D11ShaderResourceView* columnInputs[]={input.Get(),nullptr,weightView.Get(),rowsView.Get()};context->CSSetShaderResources(0,4,columnInputs);
    dispatchBands(gpu,gpu.gaussianColumns.Get(),values,region.top,region.bottom,rowWork,cancelled);
    return read(gpu,output.Get(),width,height,region);
}
template<class Run> std::optional<std::vector<std::uint8_t>> onGpu(int width,int height,std::size_t bytes,Run run){
    if(width<1||height<1||width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION||bytes!=std::size_t(width)*height*4)return std::nullopt;
    std::unique_lock lock(mutex,std::try_to_lock);
    if(!lock.owns_lock()||unavailable)return std::nullopt;
    if(!current){current=create();if(!current){unavailable=true;return std::nullopt;}}
    try{return run(*current);}
    catch(const OutOfMemory&){return std::nullopt;}
    // A lost or failed device is created again on the next call.
    catch(const DeviceFailure&){current.reset();return std::nullopt;}
}
}
std::optional<std::vector<std::uint8_t>> motionBlurGpu(const std::vector<std::uint8_t>& rgba,int width,int height,
    const std::vector<MotionCell>& cells,const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    if(cells.empty())return std::nullopt;
    return onGpu(width,height,rgba.size(),[&](Device& gpu){return runMotion(gpu,rgba,width,height,cells,clampSides,cancelled);});
}
std::optional<std::vector<std::uint8_t>> gaussianBlurGpu(const std::vector<std::uint8_t>& rgba,int width,int height,
    const std::vector<float>& weights,BlurRegion region,const std::array<bool,4>& clampSides,const std::function<bool()>& cancelled){
    if(weights.size()%2==0||region.left<0||region.top<0||region.right>width||region.bottom>height||region.left>=region.right||region.top>=region.bottom)return std::nullopt;
    return onGpu(width,height,rgba.size(),[&](Device& gpu){return runGaussian(gpu,rgba,width,height,weights,region,clampSides,cancelled);});
}
}
