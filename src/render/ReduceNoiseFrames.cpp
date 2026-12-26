#include "ReduceNoiseFrames.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace compositor::noise {
namespace {
// The filter's own working budget: 48 bytes for each pixel within 4 GB.
constexpr uint64_t pixelBudget=4000000000ull/48;
// Pictures kept for undo, slider and tab round trips. Those of the render being made are never dropped.
constexpr size_t retainedBytes=768ull*1024*1024,retainedEntries=8;
struct Entry { Key key; std::shared_ptr<const Raster> picture; uint64_t use{},generation{}; };
std::mutex mutex;
std::vector<Entry> entries;
uint64_t tick{},generations{};
std::atomic<uint64_t> computed{};
// Pictures a computation is making now. A key is claimed only while it is not stored, and the claim ends with keep.
struct Claim { Key key; uint64_t generation{}; };
std::vector<Claim> claims;
std::condition_variable ready;

// Call with mutex held.
std::optional<std::shared_ptr<const Raster>> storedLocked(const Key& key,uint64_t generation=0){
    for(auto& entry:entries)if(entry.key==key){entry.use=++tick;if(generation)entry.generation=generation;return entry.picture;}
    return {};
}
std::optional<std::shared_ptr<const Raster>> exact(const Key& key,uint64_t generation=0){
    std::scoped_lock lock(mutex);
    return storedLocked(key,generation);
}
std::shared_ptr<const Raster> standIn(const Key& key){
    std::scoped_lock lock(mutex);
    const Entry* latest=nullptr;
    for(const auto& entry:entries)if(entry.picture&&entry.key.sameInputs(key)&&(!latest||entry.use>latest->use))latest=&entry;
    return latest?latest->picture:nullptr;
}
// Ends the claim on key. The picture is stored unless its computation was cancelled first: forget runs
// under the same mutex after a cancellation, so a closed document cannot be left behind.
bool keep(Key key,std::shared_ptr<const Raster> picture,uint64_t generation,const std::function<bool()>& cancelled={}){
    std::scoped_lock lock(mutex);
    std::erase_if(claims,[&](const Claim& claim){return claim.key==key;});
    ready.notify_all();
    if(cancelled&&cancelled())return false;
    std::erase_if(entries,[&](const Entry& entry){return entry.key==key;});
    entries.push_back({std::move(key),std::move(picture),++tick,generation});
    for(;;){
        size_t bytes=0;for(const auto& entry:entries)if(entry.picture)bytes+=entry.picture->retainedBytes();
        if(bytes<=retainedBytes&&entries.size()<=retainedEntries)return true;
        auto oldest=entries.end();
        for(auto it=entries.begin();it!=entries.end();++it)if(it->generation!=generation&&(oldest==entries.end()||it->use<oldest->use))oldest=it;
        if(oldest==entries.end())return true;
        entries.erase(oldest);
    }
}
bool fedBy(const Key& key,const std::string* layer){
    return layer&&std::any_of(key.inputs.begin(),key.inputs.end(),[&](const Layer& input){return input.id==*layer;});
}
bool hdr(const Document& document){return std::any_of(document.layers.begin(),document.layers.end(),[](const Layer& layer){return layer.deep&&layer.deep->isHdr();});}
std::shared_ptr<const Raster> cropped(const Raster& source,int left,int top,int width,int height,const std::function<bool()>& cancelled){
    std::vector<Pixel> pixels(size_t(width)*height);
    for(int y=0;y<height;++y){
        if(cancelled&&cancelled())throw std::runtime_error("Adjustment cancelled");
        for(int x=0;x<width;++x)pixels[size_t(y)*width+x]=source.pixel(left+x,top+y);
    }
    return Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),size_t(width)*4,cancelled);
}
}

std::vector<Key> keys(const Document& document){
    if(std::none_of(document.layers.begin(),document.layers.end(),[](const Layer& layer){return layer.adjustmentJson.find("Reduce Noise")!=std::string::npos;})||hdr(document))return {};
    const auto count=document.layers.size();
    std::unordered_map<std::string,size_t> ids;
    for(size_t i=0;i<count;++i)ids.emplace(document.layers[i].id,i);
    const auto parentOf=[&](size_t i)->std::optional<size_t>{
        const auto found=ids.find(document.layers[i].parentId);
        if(found==ids.end())return {};
        return found->second;
    };
    std::unordered_map<std::string,std::vector<size_t>> children;
    for(size_t i=0;i<count;++i)children[document.layers[i].parentId].push_back(i);
    // StackRenderer's order: visible layers, depth first from the root.
    std::vector<size_t> order;
    const auto visit=[&](auto&& self,const std::string& parent,int depth)->void{
        const auto found=children.find(parent);
        if(found==children.end()||depth>64)return;
        for(size_t i:found->second){
            const auto& layer=document.layers[i];
            if(!layer.visible)continue;
            if(layer.group)self(self,layer.id,depth+1);else order.push_back(i);
        }
    };
    visit(visit,std::string{},0);
    std::vector<Key> result;
    for(size_t position=0;position<order.size();++position){
        const auto& layer=document.layers[order[position]];
        const auto settings=effects::reduceNoiseAdjustment(layer.adjustmentJson);
        if(!settings||layer.opacity==0)continue;
        bool shown=true;
        for(auto parent=parentOf(order[position]);parent;parent=parentOf(*parent))if(document.layers[*parent].opacity==0){shown=false;break;}
        if(!shown)continue;
        // The layers drawn before it, the hidden sources of their live masks, and their folders.
        std::vector<size_t> pending(order.begin(),order.begin()+std::ptrdiff_t(position));
        std::vector<bool> used(count,false);
        while(!pending.empty()){
            const auto i=pending.back();pending.pop_back();
            if(used[i])continue;
            used[i]=true;
            if(const auto source=ids.find(document.layers[i].maskSourceId);source!=ids.end())pending.push_back(source->second);
            if(const auto parent=parentOf(i))pending.push_back(*parent);
        }
        Key key{document.id,layer.id,document.width,document.height,{},*settings};
        for(size_t i=0;i<count;++i)if(used[i]){key.inputs.push_back(document.layers[i]);key.inputs.back().name.clear();}
        // A clipped adjustment reads its clipping stack, so becoming clipped changes its picture.
        if(!layer.maskSourceId.empty()){Layer clip;clip.id=layer.id;clip.maskSourceId=layer.maskSourceId;clip.parentId=layer.parentId;key.inputs.push_back(std::move(clip));}
        result.push_back(std::move(key));
    }
    return result;
}
std::vector<Key> missing(const Document& document){
    auto result=keys(document);
    std::erase_if(result,[](const Key& key){return exact(key).has_value();});
    return result;
}
ReduceNoiseFrames cached(const Document& document,const std::string* previewLayer,const std::string& draftLayer){
    ReduceNoiseFrames result;
    for(const auto& key:keys(document)){
        std::shared_ptr<const Raster> picture;
        std::shared_ptr<const Layer> draft;
        if(!fedBy(key,previewLayer)){
            auto made=key;
            if(const auto found=std::find_if(made.inputs.begin(),made.inputs.end(),[&](const Layer& input){return input.id==draftLayer;});found!=made.inputs.end()){
                draft=std::make_shared<const Layer>(*found);
                made.inputs.erase(found);
            }
            if(const auto found=exact(made))picture=*found;
            else picture=standIn(made);
        }
        result.push_back({key.layerId,std::move(picture),std::move(draft)});
    }
    return result;
}
ReduceNoiseFrames compute(const Document& document,const std::function<bool()>& cancelled,const std::string* previewLayer){
    auto wanted=keys(document);
    if(wanted.empty())return {};
    std::unordered_map<std::string,std::shared_ptr<const Raster>> pictures;
    std::unordered_map<std::string,const Key*> pending;
    uint64_t generation=0;
    {
        std::unique_lock lock(mutex);
        // A picture another computation is making is awaited rather than made twice. A waiter holds no
        // claim, so two waiters cannot wait on each other.
        for(;;){
            const bool busy=std::any_of(wanted.begin(),wanted.end(),[&](const Key& key){
                return !fedBy(key,previewLayer)&&std::any_of(claims.begin(),claims.end(),[&](const Claim& claim){return claim.key==key;});});
            if(!busy)break;
            if(cancelled&&cancelled())throw std::runtime_error("Adjustment cancelled");
            ready.wait_for(lock,std::chrono::milliseconds(20));
        }
        generation=++generations;
        for(const auto& key:wanted){
            if(fedBy(key,previewLayer))pictures.emplace(key.layerId,nullptr);
            else if(const auto found=storedLocked(key,generation))pictures.emplace(key.layerId,*found);
            else{pending.emplace(key.layerId,&key);claims.push_back({key,generation});}
        }
    }
    // Releases this computation's claims however it ends, so waiting computations go on.
    struct Release {
        uint64_t id;
        ~Release(){std::scoped_lock lock(mutex);std::erase_if(claims,[&](const Claim& claim){return claim.generation==id;});ready.notify_all();}
    } release{generation};
    if(!pending.empty()){
        const int width=document.width,height=document.height;
        if(uint64_t(width)*height>pixelBudget)
            throw std::runtime_error("Reduce Noise needs a document of 83 megapixels or fewer");
        const int margin=effects::adjustmentStackPadding(document);
        struct Complete {};
        graphics::StackRenderer renderer([&](const Layer& layer,std::shared_ptr<const Raster> current,graphics::RenderRegion region){
            if(!effects::reduceNoiseAdjustment(layer.adjustmentJson))
                return effects::applyAdjustment(std::move(current),layer.adjustmentJson,nullptr,{region.x,region.y,region.unitsPerPixel,double(width),double(height)},cancelled);
            if(const auto key=pending.find(layer.id);key!=pending.end()){
                // The whole document at its own pixels, without the padding other adjustments need.
                auto input=margin?cropped(*current,margin,margin,width,height,cancelled):current;
                auto picture=effects::applyAdjustment(std::move(input),layer.adjustmentJson,nullptr,{},cancelled);
                ++computed;
                if(!keep(*key->second,picture,generation,cancelled))throw std::runtime_error("Adjustment cancelled");
                pictures[layer.id]=picture;
                pending.erase(key);
                // Nothing above the last missing picture is needed.
                if(pending.empty())throw Complete{};
            }
            const auto found=pictures.find(layer.id);
            return found!=pictures.end()&&found->second?place(*found->second,std::move(current),region):current;
        });
        try{
            renderer.renderScaled(document,-margin,-margin,width+2*margin,height+2*margin,1,cancelled);
            // An adjustment the renderer never reaches, such as a detached clipped one, has no picture.
            for(const auto& [id,key]:pending){keep(*key,nullptr,generation,cancelled);pictures.emplace(id,nullptr);}
        }catch(const Complete&){}
    }
    ReduceNoiseFrames result;
    for(const auto& key:wanted)result.emplace_back(key.layerId,pictures[key.layerId]);
    return result;
}
std::shared_ptr<const Raster> place(const Raster& picture,std::shared_ptr<const Raster> input,graphics::RenderRegion region,const Layer* draft){
    const int width=input->width,height=input->height;
    std::vector<Pixel> pixels(size_t(width)*height);
    const double units=region.unitsPerPixel;
    // The picture pixels whose centres a rendered pixel covers, or the one under its centre.
    struct Span {int first,last;bool inside;};
    const auto spans=[units](double origin,int count,int limit){
        std::vector<Span> result(static_cast<size_t>(count));
        for(int i=0;i<count;++i){
            const double center=origin+(i+.5)*units;
            const bool inside=center>=0&&center<limit;
            int first=int(std::floor(center)),last=first+1;
            if(units>1){first=int(std::ceil(origin+i*units-.5));last=int(std::ceil(origin+(i+1)*units-.5));}
            result[size_t(i)]={std::clamp(first,0,limit-1),std::clamp(last,1,limit),inside};
        }
        return result;
    };
    const auto columns=spans(region.x,width,picture.width),rows=spans(region.y,height,picture.height);
    const auto drafted=[&](int x,int y){
        if(!draft||!draft->raster)return false;
        const auto& placed=draft->transform;
        const double u=(region.x+(x+.5)*units-placed.x)/placed.width,v=(region.y+(y+.5)*units-placed.y)/placed.height;
        return u>=0&&v>=0&&u<1&&v<1&&draft->raster->pixel(int(u*draft->raster->width),int(v*draft->raster->height)).a>0;
    };
    for(int y=0;y<height;++y){
        const auto row=rows[size_t(y)];
        for(int x=0;x<width;++x){
            const auto column=columns[size_t(x)];
            auto& out=pixels[size_t(y)*width+x];
            if(!row.inside||!column.inside||drafted(x,y)){out=input->pixel(x,y);continue;}
            if(units<=1){out=picture.pixel(column.first,row.first);continue;}
            uint64_t r=0,g=0,b=0,a=0,count=0;
            for(int py=row.first;py<std::max(row.last,row.first+1);++py)
                for(int px=column.first;px<std::max(column.last,column.first+1);++px){
                    const auto p=picture.pixel(px,py);r+=p.r;g+=p.g;b+=p.b;a+=p.a;++count;
                }
            const auto mean=[count](uint64_t sum){return uint8_t((sum+count/2)/count);};
            out={mean(r),mean(g),mean(b),mean(a)};
        }
    }
    return Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),size_t(width)*4);
}
void forget(const std::string& documentId){
    std::scoped_lock lock(mutex);
    std::erase_if(entries,[&](const Entry& entry){return entry.key.documentId==documentId;});
}
void clear(){std::scoped_lock lock(mutex);entries.clear();}
uint64_t computations(){return computed.load();}
}
