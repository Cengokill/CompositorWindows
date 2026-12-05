#include "core/Document.h"
#include "core/DocumentExport.h"
#include "effects/Adjustments.h"
#include "filters/PixelFilters.h"
#include "render/ReduceNoiseFrames.h"
#include "imaging/wic_codec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>
using namespace compositor;
#define REQUIRE(...) do{if(!(__VA_ARGS__))throw std::runtime_error(std::string(__FILE__)+":"+std::to_string(__LINE__)+": " #__VA_ARGS__);}while(false)
Document document(int width,int height,Pixel color={90,40,20,128}){Document d;d.id=newId();d.width=width;d.height=height;Layer layer;layer.id=newId();layer.raster=Raster::filled(width,height,color);layer.transform={0,0,double(width),double(height),0,false,false,Transform::Sampling::Nearest};layer.opacity=.75;d.layers={layer};return d;}
void equal(const Raster& a,const Raster& b,int slop=0){REQUIRE(a.width==b.width&&a.height==b.height);for(int y=0;y<a.height;++y)for(int x=0;x<a.width;++x){const auto p=a.pixel(x,y),q=b.pixel(x,y);auto delta=[&](uint8_t u,uint8_t v){return std::abs(int(u)-int(v));};if(delta(p.r,q.r)>slop||delta(p.g,q.g)>slop||delta(p.b,q.b)>slop||delta(p.a,q.a)>slop)throw std::runtime_error("pixel mismatch at "+std::to_string(x)+","+std::to_string(y)+" tiled="+std::to_string(p.r)+","+std::to_string(p.g)+","+std::to_string(p.b)+","+std::to_string(p.a)+" full="+std::to_string(q.r)+","+std::to_string(q.g)+","+std::to_string(q.b)+","+std::to_string(q.a));}}
// A viewport patch holds composed pixels inside its cover rectangle, or everywhere when it has none.
bool covered(const CompositeViewport& view,int x,int y){if(view.coverWidth<=0)return true;const double cx=view.documentX+(x+.5)*view.unitsPerPixel,cy=view.documentY+(y+.5)*view.unitsPerPixel;return cx>=view.coverX&&cy>=view.coverY&&cx<view.coverX+view.coverWidth&&cy<view.coverY+view.coverHeight;}
size_t unique(const Raster& raster){std::set<const Raster::Tile*> pointers;for(auto& tile:raster.tiles){REQUIRE(tile);pointers.insert(tile.get());}return pointers.size();}
void blank_30000(){Document d;d.width=d.height=30000;CompositeCache cache;Raster::resetMaterializationCount();auto full=cache.render(d);REQUIRE(full->width==30000&&full->height==30000&&full->tiles.size()==13924&&unique(*full)==1);REQUIRE(full->pixel(29999,29999)==Pixel{}&&cache.render(d)==full);auto view=cache.renderViewport(d,0,0,30000,30000);REQUIRE(view.documentWidth==30000&&view.documentHeight==30000&&view.unitsPerPixel==16);REQUIRE(view.raster->tiles.size()==64&&unique(*view.raster)==1&&view.raster->pixel(1874,1874)==Pixel{});REQUIRE(Raster::materializationCount()==0);}
void identity_fastpath(){auto d=document(768,512);d.layers[0].opacity=1;CompositeCache cache;REQUIRE(cache.render(d)==d.layers[0].raster);auto view=cache.renderViewport(d,256,256,256,256);REQUIRE(view.documentX==256&&view.documentY==256&&view.unitsPerPixel==1&&view.raster->tiles.size()==1&&view.raster->tiles[0]==d.layers[0].raster->tiles[4]);}
void identity_fastpath_respects_effects(){
    auto d=document(768,512,{0,0,0,255});d.layers[0].opacity=1;
    d.layers[0].effects.specified=true;d.layers[0].effects.colorOverlay.enabled=true;d.layers[0].effects.colorOverlay.color={255,0,0,255};d.layers[0].effects.colorOverlay.opacity=1;
    CompositeCache cache;auto full=cache.render(d);REQUIRE(full!=d.layers[0].raster);REQUIRE(full->pixel(10,10)==Pixel{255,0,0,255});
    equal(*full,*SoftwareRenderer().render(d,0,0,d.width,d.height));
    auto view=cache.renderViewport(d,0,0,256,256);REQUIRE(view.raster->pixel(10,10)==Pixel{255,0,0,255});
}
void normal_equivalence(){auto d=document(513,259);Layer over=d.layers[0];over.id=newId();over.raster=Raster::filled(50,100,{0,160,0,200});over.transform={21.5,48.25,80,170,19,true,false,Transform::Sampling::Smooth};over.blend=Blend::Multiply;d.layers.push_back(over);CompositeCache cache;auto full=cache.render(d);equal(*full,*SoftwareRenderer().render(d,0,0,d.width,d.height));REQUIRE(cache.render(d)==full);auto view=cache.renderViewport(d,260,0,240,258);REQUIRE(view.documentX==256&&view.unitsPerPixel==1);for(int y=0;y<view.raster->height;++y)for(int x=0;x<view.raster->width;++x)REQUIRE(!covered(view,x,y)||view.raster->pixel(x,y)==full->pixel(x+256,y));}
void offscreen_invalidation(){auto d=document(768,256);CompositeCache cache;auto fullBefore=cache.render(d);auto left=cache.renderViewport(d,0,0,256,256,1,1,3);auto right=cache.renderViewport(d,512,0,256,256,1,1,3);Pixel changed{0,0,255,255};d.layers[0].raster=d.layers[0].raster->replacing(600,50,1,1,&changed,1);auto leftAfter=cache.renderViewport(d,0,0,256,256,1,1,3);REQUIRE(leftAfter.raster->tiles[0]==left.raster->tiles[0]);auto rightAfter=cache.renderViewport(d,512,0,256,256,1,1,3);REQUIRE(rightAfter.raster->tiles[0]!=right.raster->tiles[0]&&rightAfter.raster->pixel(88,50).b==191);auto full=cache.render(d);REQUIRE(full->tiles[0]==fullBefore->tiles[0]&&full->pixel(600,50).b==191);REQUIRE(right.raster->pixel(88,50).b!=191);equal(*full,*SoftwareRenderer().render(d,0,0,768,256));}
void bounded_eviction(){auto d=document(768,256);CompositeCache cache;auto first=cache.renderViewport(d,0,0,256,256,1,1,2);auto middle=cache.renderViewport(d,256,0,256,256,1,1,2);auto last=cache.renderViewport(d,512,0,256,256,1,1,2);auto again=cache.renderViewport(d,0,0,256,256,1,1,2);REQUIRE(again.raster->tiles[0]!=first.raster->tiles[0]);equal(*again.raster,*first.raster);REQUIRE(middle.raster->tiles.size()==1&&last.raster->tiles.size()==1);}
void metadata_and_hidden_source(){auto d=document(513,1,{255,0,0,255});Layer mask=d.layers[0];mask.id=newId();mask.visible=false;mask.opacity=1;mask.raster=Raster::filled(513,1,{0,0,0,128});d.layers[0].maskSourceId=mask.id;d.layers[0].opacity=1;d.layers.push_back(mask);CompositeCache cache;auto before=cache.renderViewport(d,512,0,1,1);REQUIRE(before.raster->pixel(0,0).a==128);d.layers[1].raster=Raster::filled(513,1,{0,0,0,64});cache.renderViewport(d,0,0,1,1);auto after=cache.renderViewport(d,512,0,1,1);REQUIRE(after.raster->pixel(0,0).a==64&&before.raster->pixel(0,0).a==128);d.layers[0].visible=false;auto empty=cache.renderViewport(d,512,0,1,1);REQUIRE(empty.raster->pixel(0,0)==Pixel{});}
void full_after_partial(){auto d=document(513,257);CompositeCache cache;auto partial=cache.renderViewport(d,0,0,32,32);REQUIRE(partial.raster->width==256&&partial.raster->height==256);auto full=cache.render(d);REQUIRE(full->width==513&&full->height==257&&full->tiles.size()==6);equal(*full,*SoftwareRenderer().render(d,0,0,513,257));}
void partial_edges_then_pan_and_edit(){
    // A zoom composes edge tiles only near the view; a pan, a repeat and an edit then
    // show the same pixels as a full render wherever the patch says it holds them.
    Document d;d.id=newId();d.width=1500;d.height=900;
    for(int i=0;i<4;++i){
        std::vector<Pixel> pixels(size_t(700)*500);
        for(int y=0;y<500;++y)for(int x=0;x<700;++x){const auto a=uint8_t(150+(x*3+y+i*40)%106);pixels[size_t(y)*700+x]={uint8_t((x+i*30)%256*a/255),uint8_t((y*2)%256*a/255),uint8_t((x+y)%256*a/255),a};}
        Layer layer;layer.id=newId();layer.raster=Raster::fromRgba(700,500,reinterpret_cast<const uint8_t*>(pixels.data()),700*4);
        layer.transform={i*150.,i*90.,1100,700};layer.opacity=.9;d.layers.push_back(std::move(layer));
    }
    for(double units:{.5,2.}){
        CompositeCache cache;
        const auto check=[&](const CompositeViewport& view,const Document& document,bool partial){
            const auto reference=SoftwareRenderer().renderScaled(document,view.documentX,view.documentY,view.raster->width,view.raster->height,units);
            bool skipped=false;
            for(int y=0;y<view.raster->height;++y)for(int x=0;x<view.raster->width;++x){
                if(!covered(view,x,y)){skipped|=view.raster->pixel(x,y)!=reference->pixel(x,y);continue;}
                REQUIRE(view.raster->pixel(x,y)==reference->pixel(x,y));
            }
            REQUIRE(!partial||skipped);
        };
        const auto zoomed=cache.renderViewport(d,301,205,400,300,units,64,256);
        REQUIRE(zoomed.coverWidth>0&&zoomed.coverHeight>0);check(zoomed,d,true);
        const auto panned=cache.renderViewport(d,341,235,400,300,units,64,256);check(panned,d,false);
        const auto again=cache.renderViewport(d,341,235,400,300,units,64,256);REQUIRE(cache.lastViewportComposedTiles()==0);check(again,d,false);
        Pixel changed{0,0,200,255};auto edited=d;edited.layers[3].raster=edited.layers[3].raster->replacing(10,10,1,1,&changed,1);
        const auto after=cache.renderViewport(edited,341,235,400,300,units,64,256);check(after,edited,false);
    }
}
void spatial_adjustments_compose_only_kept_pixels(){
    // Viewport tiles render with a margin and keep only their middle, so the highest spatial
    // adjustment computes only that. A full render computes every pixel: they must agree.
    Document d;d.id=newId();d.width=700;d.height=520;
    std::vector<Pixel> pixels(size_t(700)*520);
    for(int y=0;y<520;++y)for(int x=0;x<700;++x){const auto a=uint8_t(x<350?255:120+(x*7+y*3)%136);pixels[size_t(y)*700+x]={uint8_t((x*5+y)%256*a/255),uint8_t((y*3+x/2)%256*a/255),uint8_t(((x^y)*7)%256*a/255),a};}
    Layer image;image.id=newId();image.raster=Raster::fromRgba(700,520,reinterpret_cast<const uint8_t*>(pixels.data()),700*4);image.transform={0,0,700,520};
    Layer over=image;over.id=newId();over.opacity=.6;over.transform={90,40,500,400,17,false,false,Transform::Sampling::High};
    const auto adjustment=[](const char* kind){Layer layer;layer.id=newId();layer.adjustmentJson=effects::defaultAdjustmentJson(kind);layer.transform={0,0,700,520};return layer;};
    const std::vector<std::vector<const char*>> stacks{{"Gaussian Blur"},{"Bloom / Glow"},{"Sharpen"},{"Gaussian Blur","Bloom / Glow"}};
    for(const auto& kinds:stacks){
        auto document=d;document.layers={image,over};
        for(const auto* kind:kinds)document.layers.push_back(adjustment(kind));
        const auto full=SoftwareRenderer().render(document,0,0,700,520);
        CompositeCache cache;
        const auto view=cache.renderViewport(document,130,70,420,300,1,64,256);
        REQUIRE(view.unitsPerPixel==1);
        for(int y=0;y<view.raster->height;++y)for(int x=0;x<view.raster->width;++x){
            const int dx=int(view.documentX)+x,dy=int(view.documentY)+y;
            if(dx<0||dy<0||dx>=700||dy>=520||!covered(view,x,y))continue;
            REQUIRE(view.raster->pixel(x,y)==full->pixel(dx,dy));
        }
    }
}
void lod_large_content(){Document d;d.width=d.height=30000;Layer layer;layer.id=newId();layer.raster=Raster::filled(1,1,{30,60,90,255});layer.transform={0,0,30000,30000};d.layers={layer};CompositeCache cache;auto view=cache.renderViewport(d,0,0,30000,30000,1,4,8);REQUIRE(view.unitsPerPixel==64&&view.raster->tiles.size()==4&&view.raster->width==469);REQUIRE(view.raster->pixel(200,200)==Pixel{30,60,90,255});auto zoomed=cache.renderViewport(d,1234,2345,30,30,1,4,8);REQUIRE(zoomed.unitsPerPixel==1&&zoomed.raster->tiles.size()<=4&&zoomed.raster->pixel(int((1240-zoomed.documentX)/zoomed.unitsPerPixel),int((2350-zoomed.documentY)/zoomed.unitsPerPixel))==Pixel{30,60,90,255});auto smallest=cache.renderViewport(d,0,0,30000,30000,30000,1,1);REQUIRE(smallest.raster->width==1&&smallest.unitsPerPixel==30000);}
void scaled_renderer_contract(){auto d=document(10,4);std::vector<Pixel> pixels(40);for(int y=0;y<4;++y)for(int x=0;x<10;++x)pixels[size_t(y)*10+x]={uint8_t(x*20),uint8_t(y*40),0,255};d.layers[0].raster=Raster::fromRgba(10,4,reinterpret_cast<const uint8_t*>(pixels.data()),40);d.layers[0].opacity=1;SoftwareRenderer renderer;equal(*renderer.render(d,0,0,10,4),*renderer.renderScaled(d,0,0,10,4,1));auto scaled=renderer.renderScaled(d,.25,.25,5,2,2);for(int y=0;y<2;++y)for(int x=0;x<5;++x)REQUIRE(scaled->pixel(x,y)==pixels[size_t(y*2+1)*10+x*2+1]);}
void scaled_grain_partition(){auto d=document(1032,8,{100,100,100,255});Layer grain;grain.id=newId();grain.adjustmentJson=effects::defaultAdjustmentJson("Grain");grain.transform={0,0,1032,8};d.layers.push_back(grain);SoftwareRenderer renderer;auto full=renderer.renderScaled(d,0,0,258,2,4);auto left=renderer.renderScaled(d,0,0,256,2,4),right=renderer.renderScaled(d,1024,0,2,2,4);for(int y=0;y<2;++y)for(int x=0;x<258;++x)REQUIRE(full->pixel(x,y)==(x<256?left->pixel(x,y):right->pixel(x-256,y)));}
void outside_and_rejections(){auto d=document(20,20);CompositeCache cache;REQUIRE(!cache.renderViewport(d,21,0,5,5).raster);REQUIRE(!cache.renderViewport(d,0,0,0,0).raster);for(auto action:std::vector<std::function<void()>>{[&]{cache.renderViewport(d,0,0,-1,1);},[&]{cache.renderViewport(d,NAN,0,1,1);},[&]{cache.renderViewport(d,0,0,1,1,0);},[&]{cache.renderViewport(d,0,0,1,1,1,2,1);}}){bool rejected=false;try{action();}catch(const std::invalid_argument&){rejected=true;}REQUIRE(rejected);}for(double units:{0.,-1.,double(NAN),double(INFINITY),1/64.}){bool rejected=false;try{SoftwareRenderer().renderScaled(d,0,0,1,1,units);}catch(const std::invalid_argument&){rejected=true;}REQUIRE(rejected);}auto halfDocument=d;halfDocument.layers[0].opacity=1;const std::array<Pixel,2> pair{{{255,0,0,255},{0,255,0,255}}};halfDocument.layers[0].raster=halfDocument.layers[0].raster->replacing(0,0,2,1,pair.data(),2);auto half=SoftwareRenderer().renderScaled(halfDocument,0,0,4,2,.5);REQUIRE(half->width==4&&half->height==2);for(int y=0;y<2;++y)for(int x=0;x<4;++x)REQUIRE(half->pixel(x,y)==pair[size_t(x/2)]);cache.reset();REQUIRE(cache.renderViewport(d,0,0,20,20).raster->pixel(10,10)==SoftwareRenderer().render(d,10,10,1,1)->pixel(0,0));}
void blank_culling(){Document d;d.width=d.height=30000;Layer l;l.id=newId();l.raster=Raster::filled(1,1,{255,0,0,255});l.transform={-100,-100,1,1};d.layers={l};CompositeCache cache;auto full=cache.render(d);REQUIRE(unique(*full)==1&&full->pixel(0,0)==Pixel{});Layer group;group.id=newId();group.group=true;group.visible=false;l.parentId=group.id;l.transform={0,0,30000,30000};d.layers={group,l};REQUIRE(unique(*cache.render(d))==1);}

void lod_offscreen_invalidation(){auto d=document(768,64);d.width=2304;d.layers[0].transform.width=2304;CompositeCache cache;auto left=cache.renderViewport(d,0,0,512,64,2,1,3);auto right=cache.renderViewport(d,1536,0,512,64,2,1,3);std::vector<Pixel> blue(256*64,{0,0,255,255});d.layers[0].raster=d.layers[0].raster->replacing(512,0,256,64,blue.data(),256);auto leftAfter=cache.renderViewport(d,0,0,512,64,2,1,3);REQUIRE(leftAfter.raster->tiles[0]==left.raster->tiles[0]);auto rightAfter=cache.renderViewport(d,1536,0,512,64,2,1,3);REQUIRE(rightAfter.unitsPerPixel==2&&rightAfter.raster->tiles[0]!=right.raster->tiles[0]&&rightAfter.raster->pixel(0,0).b==191);}
void blur_adjustment_tile_seam(){Document d;d.id=newId();d.width=512;d.height=32;Layer image;image.id=newId();image.opacity=1;image.raster=Raster::filled(512,32,{255,0,0,255});image.transform={0,0,512,32,0,false,false,Transform::Sampling::Nearest};Layer blur;blur.id=newId();blur.adjustmentJson=effects::defaultAdjustmentJson("Gaussian Blur");blur.transform={0,0,512,32};d.layers={image,blur};auto full=SoftwareRenderer().render(d,0,0,512,32);CompositeCache cache;auto tiled=cache.render(d);REQUIRE(tiled->pixel(255,16)==full->pixel(255,16)&&tiled->pixel(256,16)==full->pixel(256,16));REQUIRE(tiled->pixel(256,16).a>200);}
std::string blurAdjustmentJson(const char* kind,double radius,double distance){
    auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson(kind))).object();
    json["filterSettings"]=QJsonObject{{"radius",radius},{"angle",0},{"distance",distance},{"amount",20},{"gaussian",false},{"monochromatic",false}};
    return QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
}
void blur_adjustment_scaled_tile_seam(){
    // Zoomed views compose reduced pixels: the blur radius must shrink with them, or it reaches past each tile's margin.
    constexpr int width=1400,height=1100;
    std::vector<Pixel> pixels(size_t(width)*height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)pixels[size_t(y)*width+x]={uint8_t((x/48+y/48)%2?255:0),uint8_t((x*7+y*3)%256),uint8_t((x/200)%2?255:30),255};
    Document d;d.id=newId();d.width=width;d.height=height;
    Layer image;image.id=newId();image.raster=Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),width*4);image.transform={0,0,double(width),double(height)};
    Layer blur;blur.id=newId();blur.transform=image.transform;
    struct Case {const char* kind;filters::Kind filter;double radius,distance,units;};
    for(const auto& c:{Case{"Gaussian Blur",filters::Kind::GaussianBlur,3,16,2},Case{"Gaussian Blur",filters::Kind::GaussianBlur,20,16,2},Case{"Gaussian Blur",filters::Kind::GaussianBlur,20,16,4},
            Case{"Gaussian Blur",filters::Kind::GaussianBlur,250,16,4},Case{"Gaussian Blur",filters::Kind::GaussianBlur,3,16,.5},Case{"Motion Blur",filters::Kind::MotionBlur,8,120,2}}){
        blur.adjustmentJson=blurAdjustmentJson(c.kind,c.radius,c.distance);
        auto base=d;base.layers={image};auto document=d;document.layers={image,blur};
        // The whole picture, blurred in one pass.
        const double extent=c.filter==filters::Kind::MotionBlur?c.distance+2:c.radius*3+2;
        const int margin=int(std::ceil(extent/c.units))+4,columns=int(std::ceil(width/c.units)),rows=int(std::ceil(height/c.units));
        const bool zoomedIn=c.units<1;
        const int shownColumns=zoomedIn?700:columns,shownRows=zoomedIn?600:rows;
        const auto input=SoftwareRenderer().renderScaled(base,-margin*c.units,-margin*c.units,shownColumns+2*margin,shownRows+2*margin,c.units);
        filters::Settings settings;settings.radius=c.radius;settings.distance=c.distance;settings.angle=0;
        const auto whole=filters::runPixels(c.filter,*input,settings,1/c.units,0);
        CompositeCache cache;
        // The second view is a pan by whole pixels of every grid used here.
        for(const double pan:{0.,128.}){
            const auto view=cache.renderViewport(document,pan,pan,shownColumns*c.units-pan,shownRows*c.units-pan,c.units,64,256);
            REQUIRE(view.unitsPerPixel==c.units);
            const int ox=int(std::lround(view.documentX/c.units)),oy=int(std::lround(view.documentY/c.units));
            for(int y=0;y<view.raster->height;++y)for(int x=0;x<view.raster->width;++x){
                if(ox+x<0||oy+y<0||ox+x>=shownColumns||oy+y>=shownRows||!covered(view,x,y))continue;
                const auto actual=view.raster->pixel(x,y),expected=whole->pixel(margin+ox+x,margin+oy+y);
                if(actual!=expected)throw std::runtime_error(std::string(c.kind)+" radius "+std::to_string(c.radius)+" units "+std::to_string(c.units)+" differs at "+std::to_string(ox+x)+","+std::to_string(oy+y)+": "+std::to_string(actual.r)+"/"+std::to_string(actual.a)+" expected "+std::to_string(expected.r)+"/"+std::to_string(expected.a));
            }
        }
    }
}
void blur_adjustment_scaled_strength(){
    // A reduced view must look like the export reduced by as much, in 8-bit and HDR documents.
    constexpr int width=1024,height=64;
    std::vector<Pixel> pixels(size_t(width)*height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){const uint8_t v=x<512?0:255;pixels[size_t(y)*width+x]={v,v,v,255};}
    Document d;d.id=newId();d.width=width;d.height=height;
    Layer image;image.id=newId();image.raster=Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),width*4);image.transform={0,0,double(width),double(height),0,false,false,Transform::Sampling::Nearest};
    Layer blur;blur.id=newId();blur.transform=image.transform;
    for(const bool hdr:{false,true})for(const auto* kind:{"Gaussian Blur","Motion Blur"}){
        blur.adjustmentJson=blurAdjustmentJson(kind,40,120);
        auto document=d;document.layers={image,blur};
        if(hdr)document.layers.front().deep=deepFromRaster(*image.raster);
        const auto full=SoftwareRenderer().render(document,0,0,width,height);
        const auto reduced=SoftwareRenderer().renderScaled(document,0,0,width/4,height/4,4);
        // The middle row, away from the transparent canvas edges.
        for(int x=64;x<192;++x){
            int sum=0;for(int i=0;i<4;++i)sum+=full->pixel(x*4+i,32).r;
            const int expected=(sum+2)/4,actual=reduced->pixel(x,8).r;
            if(std::abs(actual-expected)>6)throw std::runtime_error(std::string(hdr?"HDR ":"")+kind+" strength differs at "+std::to_string(x)+": "+std::to_string(actual)+" expected "+std::to_string(expected));
        }
    }
}
void motion_blur_adjustment_painted_reach(){
    // Motion Blur spreads farther than half its distance: no tile within its reach may be culled as empty.
    Document d;d.id=newId();d.width=768;d.height=64;
    Layer image;image.id=newId();image.raster=Raster::filled(400,64,{255,255,255,255});image.transform={0,0,400,64,0,false,false,Transform::Sampling::Nearest};
    Layer blur;blur.id=newId();blur.adjustmentJson=blurAdjustmentJson("Motion Blur",8,200);blur.transform={0,0,768,64};
    d.layers={image,blur};
    const auto full=SoftwareRenderer().render(d,0,0,768,64);
    REQUIRE(full->pixel(520,32).a>0);
    CompositeCache cache;equal(*cache.render(d),*full);
}
void tonal_adjustment_tile_seam(){
    Document d;d.id=newId();d.width=512;d.height=32;std::vector<Pixel> pixels(512*32);for(int y=0;y<32;++y)for(int x=0;x<512;++x)pixels[size_t(y)*512+x]={uint8_t((x*17+y*3)%256),uint8_t((x*7+y*19)%256),uint8_t((x*13+y*11)%256),255};
    Layer image;image.id=newId();image.raster=Raster::filled(512,32,{})->replacing(0,0,512,32,pixels.data(),512);image.transform={0,0,512,32,0,false,false,Transform::Sampling::Nearest};Layer tonal;tonal.id=newId();tonal.transform={0,0,512,32};auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Tonal Contrast"))).object();auto group=json["filterLayerSettings"].toObject();auto settings=group["tonal"].toObject();settings["radius"]=4;settings["amount"]=100;group["tonal"]=settings;json["filterLayerSettings"]=group;tonal.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers={image,tonal};
    auto full=SoftwareRenderer().render(d,0,0,512,32);CompositeCache cache;auto tiled=cache.render(d);equal(*tiled,*full);auto scaled=SoftwareRenderer().renderScaled(d,0,0,256,16,2);auto view=cache.renderViewport(d,0,0,512,32,2);equal(*view.raster,*scaled);
    auto overview=SoftwareRenderer().renderScaled(d,0,0,8,1,64);auto left=SoftwareRenderer().renderScaled(d,0,0,4,1,64);auto right=SoftwareRenderer().renderScaled(d,256,0,4,1,64);for(int x=0;x<8;++x)REQUIRE(overview->pixel(x,0)==(x<4?left->pixel(x,0):right->pixel(x-4,0)));
    settings["radius"]=100;group["tonal"]=settings;json["filterLayerSettings"]=group;d.layers[1].adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    auto largeFull=SoftwareRenderer().render(d,0,0,512,32);CompositeCache largeCache;equal(*largeCache.render(d),*largeFull);
    settings["amount"]=0;group["tonal"]=settings;json["filterLayerSettings"]=group;d.layers[1].adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    auto identity=SoftwareRenderer().renderScaled(d,0,0,256,256,1./32);d.layers.pop_back();equal(*identity,*SoftwareRenderer().renderScaled(d,0,0,256,256,1./32));
}
void sharpen_adjustment_tile_seam(){
    Document d;d.id=newId();d.width=512;d.height=32;std::vector<Pixel> pixels(512*32);for(int y=0;y<32;++y)for(int x=0;x<512;++x)pixels[size_t(y)*512+x]={uint8_t((x*17+y*3)%256),uint8_t((x*7+y*19)%256),uint8_t((x*13+y*11)%256),255};
    Layer image;image.id=newId();image.raster=Raster::filled(512,32,{})->replacing(0,0,512,32,pixels.data(),512);image.transform={0,0,512,32,0,false,false,Transform::Sampling::Nearest};Layer sharpen;sharpen.id=newId();sharpen.transform={0,0,512,32};auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Sharpen"))).object();auto group=json["filterLayerSettings"].toObject();auto settings=group["sharpen"].toObject();settings["radius"]=4;settings["amount"]=100;group["sharpen"]=settings;json["filterLayerSettings"]=group;sharpen.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers={image,sharpen};
    auto full=SoftwareRenderer().render(d,0,0,512,32);CompositeCache cache;auto tiled=cache.render(d);equal(*tiled,*full);auto scaled=SoftwareRenderer().renderScaled(d,0,0,256,16,2);auto view=cache.renderViewport(d,0,0,512,32,2);equal(*view.raster,*scaled);
    const Pixel changed{255,255,255,255};d.layers[0].raster=d.layers[0].raster->replacing(255,16,1,1,&changed,1);equal(*cache.render(d),*SoftwareRenderer().render(d,0,0,512,32));
    auto overview=SoftwareRenderer().renderScaled(d,0,0,8,1,64);auto left=SoftwareRenderer().renderScaled(d,0,0,4,1,64);auto right=SoftwareRenderer().renderScaled(d,256,0,4,1,64);for(int x=0;x<8;++x)REQUIRE(overview->pixel(x,0)==(x<4?left->pixel(x,0):right->pixel(x-4,0)));
    settings["radius"]=20;group["sharpen"]=settings;json["filterLayerSettings"]=group;d.layers[1].adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    auto largeFull=SoftwareRenderer().render(d,0,0,512,32);CompositeCache largeCache;equal(*largeCache.render(d),*largeFull);
    settings["amount"]=0;group["sharpen"]=settings;json["filterLayerSettings"]=group;d.layers[1].adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();
    auto identity=SoftwareRenderer().renderScaled(d,0,0,256,256,1./32);d.layers.pop_back();equal(*identity,*SoftwareRenderer().renderScaled(d,0,0,256,256,1./32));
}
void rgb_split_adjustment_tile_seam(){
    Document d;d.id=newId();d.width=512;d.height=32;
    std::vector<Pixel> pixels(512*32);
    for(int y=0;y<32;++y)for(int x=0;x<512;++x)
        pixels[std::size_t(y)*512+x]={std::uint8_t((x*17+y*3)%256),std::uint8_t((x*7+y*19)%256),std::uint8_t((x*13+y*11)%256),255};
    Layer image;image.id=newId();image.opacity=1;image.raster=Raster::filled(512,32,{})->replacing(0,0,512,32,pixels.data(),512);image.transform={0,0,512,32,0,false,false,Transform::Sampling::Nearest};
    Layer split;split.id=newId();auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("RGB Split"))).object();auto layer=json["filterLayerSettings"].toObject();layer["rgbSplitDistance"]=18;layer["rgbSplitBlur"]=8;layer["rgbSplitCenter"]=QJsonArray{256,16};
    for(bool radial:{false,true}){
        layer["rgbSplitRadial"]=radial;json["filterLayerSettings"]=layer;split.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();split.transform={0,0,512,32};d.layers={image,split};
        auto full=SoftwareRenderer().render(d,0,0,512,32);CompositeCache cache;auto tiled=cache.render(d);equal(*tiled,*full);
    }
    layer["rgbSplitRadial"]=true;layer["rgbSplitDistance"]=40;layer["rgbSplitBlur"]=24;layer["rgbSplitReach"]=80;layer["rgbSplitCenter"]=QJsonObject{{"x",2},{"y",16}};
    json["filterLayerSettings"]=layer;split.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers={image,split};
    auto full=SoftwareRenderer().render(d,0,0,512,32);CompositeCache cache;auto tiled=cache.render(d);
    equal(*tiled,*full);
    auto scaled=SoftwareRenderer().renderScaled(d,0,0,256,16,2);auto view=cache.renderViewport(d,0,0,512,32,2);
    equal(*view.raster,*scaled);
    layer.remove("rgbSplitCenter");json["filterLayerSettings"]=layer;split.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers={image,split};
    full=SoftwareRenderer().render(d,0,0,512,32);cache.reset();tiled=cache.render(d);
    equal(*tiled,*full);
}
void filter_default_points_tiles(){
    Document d;d.id=newId();d.width=512;d.height=48;
    std::vector<Pixel> pixels(512*48);
    for(int y=0;y<48;++y)for(int x=0;x<512;++x)
        pixels[std::size_t(y)*512+x]={std::uint8_t((x*11+y)%256),std::uint8_t((x+y*5)%256),std::uint8_t((x*3)%256),255};
    Layer image;image.id=newId();image.opacity=1;image.raster=Raster::filled(512,48,{})->replacing(0,0,512,48,pixels.data(),512);image.transform={0,0,512,48,0,false,false,Transform::Sampling::Nearest};
    auto attach=[&](const char* kind,std::initializer_list<std::pair<const char*,QJsonValue>> fields){
        Layer adj;adj.id=newId();auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson(kind))).object();auto layer=json["filterLayerSettings"].toObject();
        for(const auto& field:fields)layer.insert(field.first,field.second);
        layer.remove("progressiveStart");layer.remove("progressiveEnd");layer.remove("rgbSplitCenter");
        json["filterLayerSettings"]=layer;adj.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();adj.transform={0,0,512,48};d.layers={image,adj};
        auto full=SoftwareRenderer().render(d,0,0,512,48);CompositeCache cache;equal(*cache.render(d),*full,1);
        auto view=cache.renderViewport(d,0,0,512,48,2);
        REQUIRE(view.raster&&view.unitsPerPixel==2);
        equal(*view.raster,*SoftwareRenderer().renderScaled(d,view.documentX,view.documentY,view.raster->width,view.raster->height,view.unitsPerPixel),1);
    };
    attach("RGB Split",{{"rgbSplitDistance",18},{"rgbSplitBlur",10},{"rgbSplitRadial",true}});
    attach("Progressive Blur",{{"progressiveFrom",0},{"progressiveTo",16}});
}
void progressive_deep_scaled(){
    auto fill=[&](DeepImage::Format format,float peak){
        Document d;d.id=newId();d.width=320;d.height=48;
        auto deep=makeDeep(320,48,format);
        for(int y=0;y<48;++y)for(int x=0;x<320;++x){const float t=float(x)/319.f;deep->setPixel(x,y,{t*peak,.25f*peak,(1.f-t)*peak,1});}
        Layer image;image.id=newId();image.opacity=1;image.deep=deep;image.raster=rasterFromDeep(*deep);image.transform={0,0,320,48};
        Layer adj;adj.id=newId();auto json=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Progressive Blur"))).object();auto layer=json["filterLayerSettings"].toObject();
        layer["progressiveFrom"]=2;layer["progressiveTo"]=14;layer.remove("progressiveStart");layer.remove("progressiveEnd");json["filterLayerSettings"]=layer;
        adj.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();adj.transform={0,0,320,48};d.layers={image,adj};
        auto full=SoftwareRenderer().renderDeep(d,0,0,320,48);auto left=SoftwareRenderer().renderDeep(d,0,0,256,48);auto right=SoftwareRenderer().renderDeep(d,256,0,64,48);
        REQUIRE(full&&left&&right);
        if(format==DeepImage::Format::HalfFloat)REQUIRE(full->format==format);
        auto close=[&](const DeepImage& a,const DeepImage& b,int dx){
            for(int y=0;y<b.height;++y)for(int x=0;x<b.width;++x){const auto p=a.pixel(x+dx,y),q=b.pixel(x,y);
                for(int c=0;c<4;++c)if(std::abs(p[c]-q[c])>1.5f/255.f)throw std::runtime_error("deep seam at "+std::to_string(x+dx)+","+std::to_string(y)+" d="+std::to_string(std::abs(p[c]-q[c])));}
        };
        close(*full,*left,0);close(*full,*right,256);
        auto canvas=SoftwareRenderer().render(d,0,0,320,48);CompositeCache cache;equal(*cache.render(d),*canvas,1);
        for(double units:{1.,2.,4.}){
            auto view=cache.renderViewport(d,0,0,320,48,units);
            REQUIRE(view.raster&&view.unitsPerPixel==units);
            equal(*view.raster,*SoftwareRenderer().renderScaled(d,view.documentX,view.documentY,view.raster->width,view.raster->height,view.unitsPerPixel),1);
        }
        QTemporaryDir dir;REQUIRE(dir.isValid());
        const auto png=std::filesystem::path(dir.filePath("progressive-deep.png").toStdWString());
        imaging::ExportOptions pngOptions;pngOptions.format=imaging::ImageFormat::Png;
        exportDocumentAtomic(d,png,pngOptions);
        REQUIRE(imaging::WicCodec::decode(png).image.pixels==canvas->rgba());
    };
    fill(DeepImage::Format::Unorm16,1.f);fill(DeepImage::Format::HalfFloat,2.f);
}
Layer solid(const char* id,int width,int height,Pixel color,Transform transform){Layer layer;layer.id=id;layer.opacity=1;layer.raster=Raster::filled(width,height,color);layer.transform=transform;return layer;}
void visibility_tile_paths(){
    for(double units:{1.,2.}){
        Document d;
        d.id=newId();
        d.width=1100;
        d.height=460;
        d.layers={solid("base",550,230,{20,40,80,255},{0,0,1100,460}),
                  solid("middle",550,230,{20,100,50,180},{0,0,1100,460}),
                  solid("eye",48,60,{120,20,35,150},{0,0,1100,460})};
        const auto render=[&](CompositeCache& cache){
            return cache.renderViewport(d,-.25,-.5,1101,461,units);
        };
        for(bool small:{false,true}){
            d.layers.back().transform=small?Transform{24,30,48,60}:Transform{0,0,1100,460};
            CompositeCache cache;
            const auto initial=render(cache);
            for(bool visible:{false,true}){
                d.layers.back().visible=visible;
                const auto updated=render(cache);
                REQUIRE(cache.lastViewportComposedTiles()==(small?1:initial.raster->tiles.size()));
                REQUIRE(cache.lastViewportPatchedTiles()==(small?1:0));
                if(small) REQUIRE(updated.raster->tiles.back()==initial.raster->tiles.back());
                CompositeCache fresh;
                equal(*updated.raster,*render(fresh).raster);
            }
        }
    }
}
void partial_metadata_damage(){
    Document d;d.id=newId();d.width=768;d.height=256;
    d.layers.push_back(solid("bg",768,256,{20,40,80,255},{0,0,768,256,0,false,false,Transform::Sampling::Nearest}));
    Layer over=solid("over",200,80,{200,30,30,255},{20,40,200,80,0,false,false,Transform::Sampling::Nearest});
    over.effects.specified=true;over.effects.dropShadow.enabled=true;over.effects.dropShadow.opacity=1;over.effects.dropShadow.distance=80;over.effects.dropShadow.size=8;over.effects.dropShadow.angle=0;
    d.layers.push_back(over);
    CompositeCache cache;auto before=cache.renderViewport(d,0,0,768,256,1,64,256);const auto far=before.raster->tiles[2];
    d.layers[1].visible=false;auto hidden=cache.renderViewport(d,0,0,768,256,1,64,256);
    REQUIRE(hidden.raster->tiles[2]==far);REQUIRE(hidden.raster->tiles[0]!=before.raster->tiles[0]);
    equal(*hidden.raster,*SoftwareRenderer().renderScaled(d,hidden.documentX,hidden.documentY,hidden.raster->width,hidden.raster->height,1));
    d.layers[1].visible=true;auto shown=cache.renderViewport(d,0,0,768,256,1,64,256);REQUIRE(shown.raster->tiles[2]==far);
    d.layers[1].name="Renamed";auto renamed=cache.renderViewport(d,0,0,768,256,1,64,256);REQUIRE(renamed.raster->tiles==shown.raster->tiles);
    d.layers[1].opacity=.4;auto faded=cache.renderViewport(d,0,0,768,256,1,64,256);
    REQUIRE(faded.raster->tiles[2]==renamed.raster->tiles[2]);
    equal(*faded.raster,*SoftwareRenderer().renderScaled(d,faded.documentX,faded.documentY,faded.raster->width,faded.raster->height,1));
    d.layers[1].opacity=1;d.layers[1].transform.flipX=true;auto flipped=cache.renderViewport(d,0,0,768,256,1,64,256);
    REQUIRE(flipped.raster->tiles[2]==faded.raster->tiles[2]);
    equal(*flipped.raster,*SoftwareRenderer().renderScaled(d,flipped.documentX,flipped.documentY,flipped.raster->width,flipped.raster->height,1));
}
void group_visibility_damage(){
    Document d;d.id=newId();d.width=768;d.height=256;
    d.layers.push_back(solid("bg",768,256,{20,40,80,255},{0,0,768,256,0,false,false,Transform::Sampling::Nearest}));
    Layer group;group.id="group";group.group=true;group.opacity=1;
    Layer child=solid("child",180,90,{220,180,20,255},{30,20,180,90,0,false,false,Transform::Sampling::Nearest});child.parentId=group.id;
    d.layers.push_back(group);d.layers.push_back(child);
    CompositeCache cache;auto before=cache.renderViewport(d,0,0,768,256,1,64,256);const auto far=before.raster->tiles[2];
    d.layers[1].visible=false;auto hidden=cache.renderViewport(d,0,0,768,256,1,64,256);
    REQUIRE(hidden.raster->tiles[2]==far);REQUIRE(hidden.raster->tiles[0]!=before.raster->tiles[0]);
    equal(*hidden.raster,*SoftwareRenderer().renderScaled(d,hidden.documentX,hidden.documentY,hidden.raster->width,hidden.raster->height,1));
}
void flip_full_frame_matches(){
    Document d;d.id=newId();d.width=512;d.height=256;
    auto raster=Raster::filled(512,256,{10,20,30,255});const Pixel red{255,0,0,255},blue{0,0,255,255};
    raster=raster->replacing(0,4,1,1,&red,1);raster=raster->replacing(511,20,1,1,&blue,1);
    Layer layer;layer.id="photo";layer.opacity=1;layer.raster=raster;layer.transform={0,0,512,256};
    d.layers={layer};
    CompositeCache cache;cache.renderViewport(d,0,0,512,256,1,64,256);
    d.layers[0].transform.flipX=true;auto horizontal=cache.renderViewport(d,0,0,512,256,1,64,256);
    equal(*horizontal.raster,*SoftwareRenderer().renderScaled(d,horizontal.documentX,horizontal.documentY,horizontal.raster->width,horizontal.raster->height,1));
    REQUIRE(horizontal.raster->pixel(0,20).b==255);REQUIRE(horizontal.raster->pixel(511,4).r==255);
    d.layers[0].transform.flipY=true;auto both=cache.renderViewport(d,0,0,512,256,1,64,256);
    equal(*both.raster,*SoftwareRenderer().renderScaled(d,both.documentX,both.documentY,both.raster->width,both.raster->height,1));
}
void navigator_overview_isolated(){
    auto d=document(1024,512,{255,0,0,255});d.layers[0].opacity=1;
    CompositeCache view,overview;
    auto patch=view.renderViewport(d,0,0,256,256,1,4,8);const auto tile=patch.raster->tiles[0];
    const double units=std::max(1.,d.width/160.);
    auto mini=overview.renderViewport(d,0,0,d.width,d.height,units,4,16);
    REQUIRE(mini.raster&&mini.unitsPerPixel+1e-9>=units&&mini.raster->width<=256&&mini.raster->height<=256);
    equal(*mini.raster,*SoftwareRenderer().renderScaled(d,mini.documentX,mini.documentY,mini.raster->width,mini.raster->height,mini.unitsPerPixel));
    auto again=view.renderViewport(d,0,0,256,256,1,4,8);REQUIRE(again.raster->tiles[0]==tile);
    std::vector<Pixel> blue(64*64,{0,0,255,255});d.layers[0].raster=d.layers[0].raster->replacing(0,0,64,64,blue.data(),64);
    auto updated=overview.renderViewport(d,0,0,d.width,d.height,units,4,16);
    REQUIRE(updated.raster->pixel(1,1).b>200&&updated.raster->tiles[0]!=mini.raster->tiles[0]);
    auto untouched=view.renderViewport(d,256,0,256,256,1,4,8);REQUIRE(untouched.raster->pixel(0,0).r>200);
}
void unsupported_blank_adjustment(){Document d;d.width=d.height=30000;Layer adjustment;adjustment.id=newId();adjustment.adjustmentJson="{\"kind\":\"unsupported\"}";d.layers={adjustment};for(bool viewport:{false,true}){CompositeCache cache;bool rejected=false;try{if(viewport)cache.renderViewport(d,0,0,30000,30000);else cache.render(d);}catch(const std::exception&){rejected=true;}REQUIRE(rejected);}d.layers[0].visible=false;CompositeCache cache;REQUIRE(unique(*cache.render(d))==1);}
void lens_large_viewport(){
    Document d;d.id=newId();d.width=2240;d.height=3360;
    auto source=Raster::filled(4,4,{20,20,20,255});
    const Pixel white{255,255,255,255};source=source->replacing(2,1,1,1,&white,1);
    Layer photo;photo.id=newId();photo.raster=source;photo.transform={0,0,2240,3360,0,false,false,Transform::Sampling::Nearest};
    d.layers={photo};CompositeCache cache;
    const auto before=cache.renderViewport(d,0,0,d.width,d.height,8).raster->rgba();
    Layer lens;lens.id=newId();lens.adjustmentJson=effects::defaultAdjustmentJson("Lens Effects");lens.transform={0,0,2240,3360};
    auto json=QJsonDocument::fromJson(QByteArray::fromStdString(lens.adjustmentJson)).object();
    auto filter=json["filterLayerSettings"].toObject();auto settings=filter["lens"].toObject();settings["effect"]="Prism";filter["lens"]=settings;json["filterLayerSettings"]=filter;
    lens.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers.push_back(lens);
    cache.setLensPreviewMaxEdge(256);
    const auto after=cache.renderViewport(d,0,0,d.width,d.height,8).raster->rgba();
    REQUIRE(after!=before);
}
void lens_large_full_render(){
    auto d=document(2240,3360,{32,32,32,255});d.layers[0].opacity=1;
    Layer lens;lens.id=newId();lens.adjustmentJson=effects::defaultAdjustmentJson("Lens Effects");lens.transform={0,0,2240,3360};
    auto json=QJsonDocument::fromJson(QByteArray::fromStdString(lens.adjustmentJson)).object();
    auto filter=json["filterLayerSettings"].toObject();auto settings=filter["lens"].toObject();settings["effect"]="Mist";filter["lens"]=settings;json["filterLayerSettings"]=filter;
    lens.adjustmentJson=QJsonDocument(json).toJson(QJsonDocument::Compact).toStdString();d.layers.push_back(lens);
    auto pixel=SoftwareRenderer().render(d,0,0,1,1);
    REQUIRE(pixel&&pixel->width==1&&pixel->height==1);
    QTemporaryDir temporary;REQUIRE(temporary.isValid());
    const auto output=std::filesystem::path(temporary.filePath("lens-large.png").toStdWString());
    exportDocumentAtomic(d,output);
    const auto decoded=imaging::WicCodec::decode(output).image;
    REQUIRE(decoded.width==d.width&&decoded.height==d.height);
    const auto first=pixel->pixel(0,0);
    REQUIRE(decoded.pixels[0]==first.r&&decoded.pixels[1]==first.g&&decoded.pixels[2]==first.b&&decoded.pixels[3]==first.a);
}

void text_preview_start_and_end_redraw_only_the_text(){
    Document document;document.id=newId();document.width=1920;document.height=1080;
    document.layers.push_back(solid("background",4,4,{20,40,80,255},{0,0,1920,1080,0,false,false,Transform::Sampling::Smooth}));
    document.layers.push_back(solid("text",200,60,{250,250,250,255},{400,300,200,60,0,false,false,Transform::Sampling::Smooth}));
    const double units=4;CompositeCache cache;
    const auto idle=cache.renderViewport(document,0,0,1920,1080,units,64,256);const auto allTiles=cache.lastViewportComposedTiles();
    // The edited text is a bigger raster at the same place, reported as damage against the canonical layer.
    auto preview=std::make_shared<LayerRenderPreview>();preview->layer=document.layers[1];preview->layer.transform={400,300,320,60,0,false,false,Transform::Sampling::Smooth};
    preview->layer.raster=Raster::filled(320,60,{200,30,30,255});preview->identity=std::make_shared<int>(1);preview->damageCoversCanonical=true;
    const Transform placed=preview->layer.transform,canonical=document.layers[1].transform;
    preview->damageComparedWith=[placed,canonical](const LayerRenderPreview*){
        std::vector<LayerRenderPreview::Damage> damage{{canonical.x-1,canonical.y-1,canonical.x+canonical.width+1,canonical.y+canonical.height+1},{placed.x-1,placed.y-1,placed.x+placed.width+1,placed.y+placed.height+1}};
        return std::optional<std::vector<LayerRenderPreview::Damage>>{std::move(damage)};
    };
    const auto started=cache.renderViewport(document,0,0,1920,1080,units,64,256,preview);
    REQUIRE(cache.lastViewportComposedTiles()<allTiles);
    CompositeCache fresh;const auto expected=fresh.renderViewport(document,0,0,1920,1080,units,64,256,preview);
    equal(*started.raster,*expected.raster);
    // Typing grows the text again: the next preview is compared with the previous one, not the canonical layer.
    auto next=std::make_shared<LayerRenderPreview>();next->layer=preview->layer;next->layer.transform={400,300,480,60,0,false,false,Transform::Sampling::Smooth};
    next->layer.raster=Raster::filled(480,60,{30,200,30,255});next->identity=std::make_shared<int>(2);next->damageCoversCanonical=true;
    const Transform grown=next->layer.transform;
    next->damageComparedWith=[grown,canonical](const LayerRenderPreview* previous){
        const Transform before=previous?previous->layer.transform:canonical;
        return std::optional<std::vector<LayerRenderPreview::Damage>>{std::vector<LayerRenderPreview::Damage>{{before.x-1,before.y-1,before.x+before.width+1,before.y+before.height+1},{grown.x-1,grown.y-1,grown.x+grown.width+1,grown.y+grown.height+1}}};
    };
    const auto typed=cache.renderViewport(document,0,0,1920,1080,units,64,256,next);
    REQUIRE(cache.lastViewportComposedTiles()<allTiles);
    CompositeCache freshNext;equal(*typed.raster,*freshNext.renderViewport(document,0,0,1920,1080,units,64,256,next).raster);
    const auto ended=cache.renderViewport(document,0,0,1920,1080,units,64,256);
    REQUIRE(cache.lastViewportComposedTiles()<allTiles);
    equal(*ended.raster,*idle.raster);
}
void move_translation_damage(){
    Document document;document.id=newId();document.width=1920;document.height=1080;
    document.layers.push_back(solid("background",4,4,{20,40,80,255},{0,0,1920,1080,0,false,false,Transform::Sampling::Smooth}));
    Layer photo=solid("photo",960,700,{180,40,20,255},{0,0,960,700,0,false,false,Transform::Sampling::Smooth});
    const Pixel mark{0,220,255,255};photo.raster=photo.raster->replacing(24,36,1,1,&mark,1);document.layers.push_back(photo);
    const double units=4;CompositeCache cache;const auto started=std::chrono::steady_clock::now();
    auto before=cache.renderViewport(document,0,0,1920,1080,units,64,256);
    const auto firstMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    const auto firstTiles=cache.lastViewportComposedTiles();const auto far=before.raster->tiles.at(1);
    document.layers[1].transform.x=10;document.layers[1].transform.y=12;
    const auto moveStarted=std::chrono::steady_clock::now();
    auto moved=cache.renderViewport(document,0,0,1920,1080,units,64,256);
    const auto moveMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-moveStarted).count();
    const auto moveTiles=cache.lastViewportComposedTiles();
    std::cout<<"move_translation_damage zoom_units="<<units<<" first_ms="<<firstMs<<" first_tiles="<<firstTiles<<" translation_ms="<<moveMs<<" translation_tiles="<<moveTiles<<"\n";
    REQUIRE(firstTiles>moveTiles&&moveTiles>0);REQUIRE(moved.raster->tiles.at(1)==far);
    CompositeCache fresh;equal(*moved.raster,*fresh.renderViewport(document,0,0,1920,1080,units,64,256).raster);
    Document shadowed=document;shadowed.layers[1].effects.specified=true;shadowed.layers[1].effects.dropShadow.enabled=true;shadowed.layers[1].effects.dropShadow.opacity=1;shadowed.layers[1].effects.dropShadow.distance=12;shadowed.layers[1].effects.dropShadow.size=4;shadowed.layers[1].effects.dropShadow.angle=0;shadowed.layers[1].transform={0,0,800,500};
    CompositeCache shadowCache;auto shadowBefore=shadowCache.renderViewport(shadowed,0,0,1920,1080,units,64,256);const auto shadowFar=shadowBefore.raster->tiles.at(1);
    shadowed.layers[1].transform.x=8;shadowed.layers[1].transform.y=6;auto shadowMoved=shadowCache.renderViewport(shadowed,0,0,1920,1080,units,64,256);
    REQUIRE(shadowMoved.raster->tiles.at(1)==shadowFar&&shadowCache.lastViewportComposedTiles()<shadowBefore.raster->tiles.size());
    equal(*shadowMoved.raster,*CompositeCache{}.renderViewport(shadowed,0,0,1920,1080,units,64,256).raster);
    Document dependent=document;Layer clipped=document.layers[1];clipped.id="clipped";clipped.maskSourceId=document.layers[1].id;clipped.opacity=.6;dependent.layers.push_back(clipped);
    CompositeCache dependentCache;auto dependentBefore=dependentCache.renderViewport(dependent,0,0,1920,1080,units,64,256);const auto dependentFar=dependentBefore.raster->tiles.at(1);
    dependent.layers[1].transform.x=40;auto dependentMoved=dependentCache.renderViewport(dependent,0,0,1920,1080,units,64,256);
    REQUIRE(dependentMoved.raster->tiles.at(1)!=dependentFar);REQUIRE(dependentCache.lastViewportComposedTiles()>moveTiles);
    equal(*dependentMoved.raster,*CompositeCache{}.renderViewport(dependent,0,0,1920,1080,units,64,256).raster);
    Document native=document;CompositeCache fullScale;const auto nativeStarted=std::chrono::steady_clock::now();
    fullScale.renderViewport(native,0,0,1920,1080,1,64,256);
    const auto nativeMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-nativeStarted).count();
    const auto nativeTiles=fullScale.lastViewportComposedTiles();
    native.layers[1].transform.x=48;const auto nativeMoveStarted=std::chrono::steady_clock::now();
    auto nativeMoved=fullScale.renderViewport(native,0,0,1920,1080,1,64,256);
    const auto nativeMoveMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-nativeMoveStarted).count();
    std::cout<<"move_translation_damage zoom_units=1 first_ms="<<nativeMs<<" first_tiles="<<nativeTiles<<" translation_ms="<<nativeMoveMs<<" translation_tiles="<<fullScale.lastViewportComposedTiles()<<"\n";
    equal(*nativeMoved.raster,*CompositeCache{}.renderViewport(native,0,0,1920,1080,1,64,256).raster);
}

void lens_global_cache(){
    auto d=document(512,32,{0,0,0,255});d.layers[0].opacity=1;
    std::vector<Pixel> light(12*12,{255,255,255,255});
    d.layers[0].raster=d.layers[0].raster->replacing(4,10,12,12,light.data(),12);
    Layer lens;lens.id=newId();lens.name="Lens Effects";lens.transform={0,0,512,32};
    lens.adjustmentJson=effects::defaultAdjustmentJson("Lens Effects");d.layers.push_back(lens);
    CompositeCache cache;auto full=SoftwareRenderer().render(d,0,0,512,32);
    equal(*cache.render(d),*full);
    auto distant=cache.renderViewport(d,256,0,256,32);
    for(int y=0;y<32;++y)for(int x=0;x<256;++x)REQUIRE(distant.raster->pixel(x,y)==full->pixel(x+256,y));
    const double beforeOrigin=std::nextafter(-1.,0.);
    auto nearBoundary=cache.renderViewport(d,beforeOrigin,0,512,32);
    REQUIRE(nearBoundary.raster);
    const int offset=int(std::lround(-nearBoundary.documentX/nearBoundary.unitsPerPixel));
    REQUIRE(nearBoundary.raster->pixel(offset+12,14)==full->pixel(12,14));
    SoftwareRenderer draft({},256);
    constexpr double units=.9,phase=-.23;
    auto first=draft.renderScaled(d,phase,0,256,32,units);
    // A cancellation probe would abort a second lens calculation. Both tiles
    // belong to one image even when their floating-point phases round apart.
    auto second=draft.renderScaled(d,phase+256*units,0,256,32,units,[]{return true;});
    auto combined=SoftwareRenderer({},256).renderScaled(d,phase,0,512,32,units);
    for(int y=0;y<32;++y)for(int x=0;x<256;++x){
        REQUIRE(first->pixel(x,y)==combined->pixel(x,y));
        REQUIRE(second->pixel(x,y)==combined->pixel(x+256,y));
    }
    auto portrait=document(1366,2048,{16,16,16,255});portrait.layers[0].opacity=1;
    std::vector<Pixel> highlight(128*128,{255,255,255,255});
    portrait.layers[0].raster=portrait.layers[0].raster->replacing(160,256,128,128,highlight.data(),128);
    lens.transform={0,0,1366,2048};portrait.layers.push_back(lens);
    CompositeCache portraitPreview;portraitPreview.setLensPreviewMaxEdge(256);
    auto zoomed=portraitPreview.renderViewport(portrait,0,0,800,700,1./1.5);
    REQUIRE(zoomed.raster&&zoomed.unitsPerPixel>=1.);
    REQUIRE(zoomed.raster->pixel(int(350/zoomed.unitsPerPixel),int(320/zoomed.unitsPerPixel)).b>16);
    std::vector<Pixel> dark(12*12,{0,0,0,255});
    d.layers[0].raster=d.layers[0].raster->replacing(4,10,12,12,dark.data(),12);
    auto changed=SoftwareRenderer().render(d,0,0,512,32);
    REQUIRE(changed->rgba()!=full->rgba());equal(*cache.render(d),*changed);
    auto after=cache.renderViewport(d,256,0,256,32);
    for(int y=0;y<32;++y)for(int x=0;x<256;++x)REQUIRE(after.raster->pixel(x,y)==changed->pixel(x+256,y));
    bool rejected=false;try{SoftwareRenderer().renderScaled(d,0,0,1,1,0);}catch(const std::invalid_argument&){rejected=true;}REQUIRE(rejected);
    d.width=3000;d.height=3000;d.layers[0].transform={0,0,3000,3000};d.layers[1].transform={0,0,3000,3000};
    rejected=false;try{SoftwareRenderer().render(d,0,0,1,1);}catch(const std::runtime_error&){rejected=true;}REQUIRE(rejected);
}
void vignette_cache(){
    for(auto size:{std::pair{1026,146},std::pair{146,1026}}){
        auto d=document(size.first,size.second,{40,70,30,128});Layer v;v.id=newId();v.name="Vignette";v.transform={0,0,double(d.width),double(d.height)};v.adjustmentJson=effects::defaultAdjustmentJson("Vignette");v.opacity=.6;d.layers.push_back(v);
        const auto started=std::chrono::steady_clock::now();auto full=SoftwareRenderer().render(d,0,0,d.width,d.height);CompositeCache cache;equal(*cache.render(d),*full);
        auto scaled=SoftwareRenderer().renderScaled(d,0,0,d.width/2,d.height/2,2);auto view=cache.renderViewport(d,0,0,d.width,d.height,2);equal(*view.raster,*scaled);
        auto patch=cache.renderViewport(d,64,32,64,64,1);REQUIRE(patch.raster);auto expected=SoftwareRenderer().renderScaled(d,patch.documentX,patch.documentY,patch.raster->width,patch.raster->height,patch.unitsPerPixel);equal(*patch.raster,*expected);
        std::cout<<"vignette "<<d.width<<"x"<<d.height<<" full/cache/scaled/patch_ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count()<<"\n";
    }
}

void viewport_cancellation_reaches_renderer(){
    auto d=document(512,512,{30,40,50,255});
    size_t polls=0;
    bool cancelled=false;
    try{
        SoftwareRenderer().renderScaled(d,0,0,256,256,1,[&]{return ++polls>=4;});
    }catch(const std::runtime_error& error){
        cancelled=std::string_view(error.what()).find("cancelled")!=std::string_view::npos;
    }
    REQUIRE(cancelled&&polls>=4);
}

void parallel_tiles_match_serial(){
    auto d=document(1030,770);
    Layer over=d.layers[0];over.id=newId();over.raster=Raster::filled(90,60,{0,160,0,200});over.transform={21.5,48.25,700,540,13,false,false,Transform::Sampling::Smooth};over.opacity=.6;d.layers.push_back(over);
    Layer top=d.layers[0];top.id=newId();top.opacity=.99;d.layers.push_back(top);
    const auto sameAsSerial=[&](const Document& doc,double units,const CompositeViewport& view){
        const int columns=(view.raster->width+255)/256;REQUIRE(view.unitsPerPixel==units);
        for(size_t i=0;i<view.raster->tiles.size();++i){
            const int ix=int(i%columns)*256,iy=int(i/columns)*256,w=std::min(256,view.raster->width-ix),h=std::min(256,view.raster->height-iy);
            const auto reference=SoftwareRenderer().renderScaled(doc,view.documentX+ix*units,view.documentY+iy*units,w,h,units);
            REQUIRE(reference->tiles.front()->pixels==view.raster->tiles[i]->pixels);
        }
    };
    for(const double units:{.625,1.,1.91,3.25}){
        CompositeCache cache;auto doc=d;
        auto view=cache.renderViewport(doc,0,0,doc.width,doc.height,units,64,256);
        REQUIRE(cache.lastViewportComposedTiles()>=2);sameAsSerial(doc,units,view);
        // Damage that recomposes whole retained tiles and patches others must still match a fresh serial render.
        doc.layers[1].opacity=.3;view=cache.renderViewport(doc,0,0,doc.width,doc.height,units,64,256);sameAsSerial(doc,units,view);
        doc.layers[2].visible=false;view=cache.renderViewport(doc,0,0,doc.width,doc.height,units,64,256);sameAsSerial(doc,units,view);
    }
}
// Deterministic grain over flat patches with hard edges.
std::vector<Pixel> noisyPixels(int width,int height,uint32_t seed=1){
    std::vector<Pixel> pixels(size_t(width)*height);
    uint32_t state=seed*2654435761u+1;
    const auto next=[&]{state^=state<<13;state^=state>>17;state^=state<<5;return int(state%41)-20;};
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        const bool left=x<width/2,top=y<height/2;
        const int base[3]={left?60:180,top?90:150,left==top?70:200};
        const int grain=next();
        const auto channel=[&](int value){return uint8_t(std::clamp(value+grain+next()/2,0,255));};
        pixels[size_t(y)*width+x]={channel(base[0]),channel(base[1]),channel(base[2]),255};
    }
    return pixels;
}
std::shared_ptr<const Raster> rasterOf(const std::vector<Pixel>& pixels,int width,int height){return Raster::fromRgba(width,height,reinterpret_cast<const uint8_t*>(pixels.data()),size_t(width)*4);}
std::string noiseJson(double strength=70,double details=30,double color=60){
    auto object=QJsonDocument::fromJson(QByteArray::fromStdString(effects::defaultAdjustmentJson("Reduce Noise"))).object();
    auto group=object["filterLayerSettings"].toObject();
    group["reduceNoise"]=QJsonObject{{"strength",strength},{"details",details},{"color",color}};
    object["filterLayerSettings"]=group;
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}
Layer noiseLayer(const Document& d,const std::string& json=noiseJson()){Layer layer;layer.id=newId();layer.name="Reduce Noise";layer.adjustmentJson=json;layer.transform={0,0,double(d.width),double(d.height)};return layer;}
Document noisyDocument(int width,int height){
    noise::clear();
    auto d=document(width,height);d.layers[0].opacity=1;d.layers[0].raster=rasterOf(noisyPixels(width,height),width,height);
    d.layers[0].transform.sampling=Transform::Sampling::Nearest;
    return d;
}
// The standalone filter on the same picture is the reference.
std::shared_ptr<const Raster> filtered(const Raster& source,double strength=70,double details=30,double color=60){
    filters::Settings settings;settings.reduceNoiseStrength=strength;settings.reduceNoiseDetail=details;settings.reduceNoiseColor=color;
    return filters::runPixels(filters::Kind::ReduceNoise,source,settings,1,0);
}
bool rejects(const std::function<void()>& action,const std::string& text={}){
    try{action();}catch(const std::exception& error){return std::string(error.what()).find(text)!=std::string::npos;}
    return false;
}
void reduce_noise_matches_filter(){
    auto d=noisyDocument(700,540);const auto source=d.layers[0].raster;d.layers.push_back(noiseLayer(d));
    const auto expected=filtered(*source);
    REQUIRE(expected->pixel(100,100)!=source->pixel(100,100)||expected->pixel(101,100)!=source->pixel(101,100));
    const auto before=noise::computations();
    CompositeCache cache;equal(*cache.render(d),*expected);
    // Tiles, partial regions and a viewport cut the same picture: no tile has its own noise estimate.
    SoftwareRenderer renderer;
    for(const auto& [x,y]:{std::pair{0,0},{250,250},{511,255},{600,500}}){
        const auto part=renderer.render(d,x,y,64,32);
        for(int row=0;row<32;++row)for(int column=0;column<64;++column)REQUIRE(part->pixel(column,row)==expected->pixel(x+column,y+row));
    }
    CompositeCache viewport;const auto view=viewport.renderViewport(d,0,0,700,540);
    for(int y=0;y<540;++y)for(int x=0;x<700;++x)REQUIRE(view.raster->pixel(x-int(view.documentX),y-int(view.documentY))==expected->pixel(x,y));
    REQUIRE(noise::computations()==before+1);
    // Outside the canvas there is no picture.
    const auto outside=renderer.render(d,-8,-8,16,16);
    REQUIRE(outside->pixel(0,0).a==0&&outside->pixel(12,12)==expected->pixel(4,4));
}
void reduce_noise_scaled_views(){
    auto d=noisyDocument(640,384);const auto expected=filtered(*d.layers[0].raster);d.layers.push_back(noiseLayer(d));
    const auto before=noise::computations();
    CompositeCache cache;
    for(const double units:{2.,4.,.5,1.}){
        const auto view=cache.renderViewport(d,0,0,640,384,units);
        const int width=int(640/units),height=int(384/units);
        for(int y=0;y<height;y+=3)for(int x=0;x<width;x+=3){
            if(!covered(view,x,y))continue;
            Pixel want;
            if(units<=1)want=expected->pixel(int((x+.5)*units),int((y+.5)*units));
            else{
                const int side=int(units);unsigned sum[4]{};
                for(int row=0;row<side;++row)for(int column=0;column<side;++column){const auto p=expected->pixel(x*side+column,y*side+row);sum[0]+=p.r;sum[1]+=p.g;sum[2]+=p.b;sum[3]+=p.a;}
                const unsigned count=unsigned(side*side);
                want={uint8_t((sum[0]+count/2)/count),uint8_t((sum[1]+count/2)/count),uint8_t((sum[2]+count/2)/count),uint8_t((sum[3]+count/2)/count)};
            }
            REQUIRE(view.raster->pixel(x,y)==want);
        }
    }
    // Panning, zooming, the layer's own appearance and layers above it reuse the picture.
    cache.renderViewport(d,200,100,300,200,1);
    auto changed=d;changed.layers[1].opacity=.4;changed.layers[1].blend=Blend::Screen;cache.render(changed);
    Layer above=changed.layers[0];above.id=newId();above.opacity=.5;above.raster=Raster::filled(640,384,{0,40,0,80});changed.layers.push_back(above);cache.render(changed);
    changed.layers[1].name="Renamed";cache.render(changed);
    REQUIRE(noise::computations()==before+1);
    // Content underneath and the settings make a new one; undoing either reuses the first.
    auto edited=d;edited.layers[0].opacity=.5;cache.render(edited);REQUIRE(noise::computations()==before+2);
    auto settings=d;settings.layers[1].adjustmentJson=noiseJson(20,80,10);
    equal(*cache.render(settings),*filtered(*d.layers[0].raster,20,80,10));REQUIRE(noise::computations()==before+3);
    equal(*cache.render(d),*expected);REQUIRE(noise::computations()==before+3);
    auto off=d;off.layers[1].adjustmentJson=noiseJson(0,40,0);
    equal(*cache.render(off),*d.layers[0].raster);REQUIRE(noise::keys(off).empty()&&noise::computations()==before+3);
}
void reduce_noise_edges(){
    // An irregular transparent outline, and saturated colors beside black and white.
    constexpr int width=320,height=240;
    auto opaque=noisyPixels(width,height,7);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        auto& p=opaque[size_t(y)*width+x];
        if(x<40)p=y<80?Pixel{255,0,0,255}:y<160?Pixel{0,255,0,255}:Pixel{0,0,255,255};
        else if(x<60)p={0,0,0,255};
        else if(x<80)p={255,255,255,255};
    }
    auto cut=opaque;
    const auto inside=[](int x,int y){return y>12+((x/5)%7)*3&&y<height-12-((x/9)%5)*4&&x<width-10-((y/6)%4)*5;};
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)if(!inside(x,y))cut[size_t(y)*width+x]={};
    const auto render=[&](const std::vector<Pixel>& pixels){
        auto d=noisyDocument(width,height);d.layers[0].raster=rasterOf(pixels,width,height);d.layers.push_back(noiseLayer(d,noiseJson(80,20,80)));
        CompositeCache cache;return cache.render(d);
    };
    const auto whole=render(opaque),ragged=render(cut);
    equal(*ragged,*filtered(*rasterOf(cut,width,height),80,20,80));
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        const auto p=ragged->pixel(x,y);
        REQUIRE(p.a==cut[size_t(y)*width+x].a&&p.r<=p.a&&p.g<=p.a&&p.b<=p.a);
    }
    int largest=0;
    for(int y=50;y<height-50;++y)for(int x=90;x<width-50;++x){
        const auto a=whole->pixel(x,y),b=ragged->pixel(x,y);
        largest=std::max({largest,std::abs(int(a.r)-b.r),std::abs(int(a.g)-b.g),std::abs(int(a.b)-b.b)});
    }
    std::cout<<"largest interior difference "<<largest<<"\n";
    REQUIRE(largest<=3);
    // Black, white and the saturated bands keep their color away from the borders between them.
    const auto black=whole->pixel(50,120),white=whole->pixel(70,120),green=whole->pixel(20,120);
    REQUIRE(black.r<=2&&black.g<=2&&black.b<=2&&white.r>=253&&white.g>=253&&white.b>=253);
    REQUIRE(green.g>=250&&green.r<=5&&green.b<=5);
}
void reduce_noise_structure(){
    constexpr int width=400,height=300;
    auto d=noisyDocument(width,height);const auto source=d.layers[0].raster;const auto expected=filtered(*source);
    // A mask limits the layer to the left half.
    auto masked=d;masked.layers.push_back(noiseLayer(masked));
    auto mask=std::make_shared<GrayRaster>();mask->width=width;mask->height=height;mask->pixels.assign(size_t(width)*height,0);
    for(int y=0;y<height;++y)std::fill_n(mask->pixels.begin()+size_t(y)*width,width/2,uint8_t(255));
    masked.layers[1].mask=Mask{mask,true,true,{}};
    auto result=SoftwareRenderer().render(masked,0,0,width,height);
    for(int y=0;y<height;y+=7){
        REQUIRE(result->pixel(30,y)==expected->pixel(30,y));
        REQUIRE(result->pixel(width-30,y)==source->pixel(width-30,y));
    }
    // Opacity mixes the picture with what is below; a folder passes both its opacity and its layer on.
    for(const bool folder:{false,true}){
        auto faded=d;auto layer=noiseLayer(faded);
        if(folder){Layer group;group.id=newId();group.group=true;group.opacity=.5;layer.parentId=group.id;faded.layers.push_back(group);}
        else layer.opacity=.5;
        faded.layers.push_back(layer);
        result=SoftwareRenderer().render(faded,0,0,width,height);
        for(int y=0;y<height;y+=11)for(int x=0;x<width;x+=11)
            REQUIRE(std::abs(2*int(result->pixel(x,y).r)-int(expected->pixel(x,y).r)-int(source->pixel(x,y).r))<=2);
    }
    // Hidden layers and hidden folders compute nothing.
    auto hidden=d;hidden.layers.push_back(noiseLayer(hidden));hidden.layers[1].visible=false;REQUIRE(noise::keys(hidden).empty());
    // Two layers stack, each over the picture below it.
    noise::clear();
    auto stacked=d;stacked.layers.push_back(noiseLayer(stacked));stacked.layers.push_back(noiseLayer(stacked,noiseJson(40,90,20)));
    auto before=noise::computations();
    CompositeCache cache;equal(*cache.render(stacked),*filtered(*expected,40,90,20));
    REQUIRE(noise::computations()==before+2);
    // Other adjustments below feed it and those above receive its picture.
    auto between=d;Layer invert=noiseLayer(between,effects::defaultAdjustmentJson("Invert"));
    between.layers.push_back(invert);between.layers.push_back(noiseLayer(between));invert.id=newId();between.layers.push_back(invert);
    const auto inverted=[](const Raster& input){return effects::applyAdjustment(std::make_shared<const Raster>(input),effects::defaultAdjustmentJson("Invert"));};
    equal(*SoftwareRenderer().render(between,0,0,width,height),*inverted(*filtered(*inverted(*source))));
    // Clipped to a layer, it reads that layer alone.
    auto clipped=d;
    std::vector<Pixel> small(size_t(width)*height);const auto grain=noisyPixels(width,height,3);
    for(int y=60;y<220;++y)for(int x=80;x<300;++x)small[size_t(y)*width+x]=grain[size_t(y)*width+x];
    Layer top=clipped.layers[0];top.id=newId();top.raster=rasterOf(small,width,height);clipped.layers.push_back(top);
    auto reducer=noiseLayer(clipped);reducer.maskSourceId=top.id;clipped.layers.push_back(reducer);
    result=SoftwareRenderer().render(clipped,0,0,width,height);
    // The clipping group is handed to adjustments opaque, black outside its base.
    auto group=small;for(auto& p:group)p.a=255;
    const auto alone=filtered(*rasterOf(group,width,height));
    REQUIRE(result->pixel(10,10)==source->pixel(10,10));
    for(int y=60;y<220;y+=5)for(int x=80;x<300;x+=5)REQUIRE(result->pixel(x,y)==alone->pixel(x,y));
}
void reduce_noise_deferred(){
    auto d=noisyDocument(600,300);const auto source=d.layers[0].raster;d.layers.push_back(noiseLayer(d));
    const auto expected=filtered(*source);const auto before=noise::computations();
    CompositeCache cache;cache.setDeferReduceNoise(true);
    const auto shown=[&](const Document& document,const Raster& want){
        const auto view=cache.renderViewport(document,0,0,600,300);
        for(int y=0;y<300;y+=3)for(int x=0;x<600;x+=3)REQUIRE(view.raster->pixel(x-int(view.documentX),y-int(view.documentY))==want.pixel(x,y));
    };
    shown(d,*source);
    REQUIRE(noise::computations()==before&&noise::missing(d).size()==1);
    noise::compute(d);
    // The retained tiles are redrawn once the picture exists.
    shown(d,*expected);REQUIRE(noise::missing(d).empty());
    // New settings keep the previous picture on screen until theirs is made.
    auto settings=d;settings.layers[1].adjustmentJson=noiseJson(20,80,10);
    shown(settings,*expected);REQUIRE(noise::missing(settings).size()==1);
    // New content underneath shows through unfiltered.
    auto painted=d;painted.layers[0].raster=rasterOf(noisyPixels(600,300,9),600,300);
    shown(painted,*painted.layers[0].raster);
    REQUIRE(noise::computations()==before+1);
    // A live preview of a layer underneath is never covered by an old picture.
    auto preview=std::make_shared<LayerRenderPreview>();preview->layer=d.layers[0];preview->identity=std::make_shared<int>(0);
    SoftwareRenderer gesture(preview);gesture.deferReduceNoise();
    const auto frames=gesture.reduceNoiseFrames(d);
    REQUIRE(frames.size()==1&&!frames.front().second);
    noise::forget(d.id);REQUIRE(noise::missing(d).size()==1);
}
void reduce_noise_cancel_budget(){
    auto d=noisyDocument(1200,900);d.layers.push_back(noiseLayer(d));
    const auto before=noise::computations();
    REQUIRE(rejects([&]{noise::compute(d,[]{return true;});}));
    int polls=0;
    REQUIRE(rejects([&]{noise::compute(d,[&]{return ++polls>40;});}));
    REQUIRE(noise::computations()==before&&noise::missing(d).size()==1);
    CompositeCache cache;
    REQUIRE(rejects([&]{cache.renderViewport(d,0,0,256,256,1,64,256,{},[]{return true;});}));
    equal(*cache.render(d),*filtered(*d.layers[0].raster));
    // Past the filter's working budget the screen passes through and an exact render explains why.
    Document large;large.id=newId();large.width=10000;large.height=9000;
    Layer dot;dot.id=newId();dot.raster=Raster::filled(1,1,{255,0,0,255});dot.transform={0,0,10000,9000};large.layers={dot};large.layers.push_back(noiseLayer(large));
    CompositeCache screen;screen.setDeferReduceNoise(true);
    REQUIRE(screen.renderViewport(large,0,0,256,256).raster->pixel(10,10)==Pixel{255,0,0,255});
    REQUIRE(rejects([&]{SoftwareRenderer().render(large,0,0,16,16);},"83 megapixels"));
    // Deep rendering refuses rather than dropping to 8 bits.
    REQUIRE(rejects([&]{SoftwareRenderer().renderDeep(d,0,0,32,32);},"8-bit only"));
}
void reduce_noise_concurrent_compute_joins(){
    auto d=noisyDocument(1024,768);d.layers.push_back(noiseLayer(d));
    const auto before=noise::computations();
    // The second caller arrives while the first is still making the picture: it must wait for it, not repeat it.
    auto background=std::async(std::launch::async,[&]{return noise::compute(d);});
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto foreground=noise::compute(d);
    const auto worker=background.get();
    REQUIRE(noise::computations()==before+1);
    REQUIRE(foreground.size()==1&&worker.size()==1&&foreground.front().second&&foreground.front().second==worker.front().second);
    equal(*foreground.front().second,*filtered(*d.layers[0].raster));
}
int main(int argc,char** argv){std::map<std::string,void(*)()> tests{{"sharpen_adjustment_tile_seam",sharpen_adjustment_tile_seam},{"lens_global_cache",lens_global_cache},{"lens_large_viewport",lens_large_viewport},{"lens_large_full_render",lens_large_full_render},{"tonal_adjustment_tile_seam",tonal_adjustment_tile_seam},{"vignette_cache",vignette_cache},{"lod_offscreen_invalidation",lod_offscreen_invalidation},{"visibility_tile_paths",visibility_tile_paths},{"partial_metadata_damage",partial_metadata_damage},{"group_visibility_damage",group_visibility_damage},{"flip_full_frame_matches",flip_full_frame_matches},{"unsupported_blank_adjustment",unsupported_blank_adjustment},{"navigator_overview_isolated",navigator_overview_isolated},{"blur_adjustment_tile_seam",blur_adjustment_tile_seam},{"blur_adjustment_scaled_tile_seam",blur_adjustment_scaled_tile_seam},{"blur_adjustment_scaled_strength",blur_adjustment_scaled_strength},{"motion_blur_adjustment_painted_reach",motion_blur_adjustment_painted_reach},{"rgb_split_adjustment_tile_seam",rgb_split_adjustment_tile_seam},{"filter_default_points_tiles",filter_default_points_tiles},{"progressive_deep_scaled",progressive_deep_scaled},{"blank_30000",blank_30000},{"identity_fastpath",identity_fastpath},{"identity_fastpath_respects_effects",identity_fastpath_respects_effects},{"normal_equivalence",normal_equivalence},{"offscreen_invalidation",offscreen_invalidation},{"bounded_eviction",bounded_eviction},{"metadata_and_hidden_source",metadata_and_hidden_source},{"full_after_partial",full_after_partial},{"lod_large_content",lod_large_content},{"spatial_adjustments_compose_only_kept_pixels",spatial_adjustments_compose_only_kept_pixels},{"partial_edges_then_pan_and_edit",partial_edges_then_pan_and_edit},{"scaled_renderer_contract",scaled_renderer_contract},{"scaled_grain_partition",scaled_grain_partition},{"outside_and_rejections",outside_and_rejections},{"blank_culling",blank_culling},{"move_translation_damage",move_translation_damage},{"viewport_cancellation_reaches_renderer",viewport_cancellation_reaches_renderer},{"text_preview_start_and_end_redraw_only_the_text",text_preview_start_and_end_redraw_only_the_text},{"parallel_tiles_match_serial",parallel_tiles_match_serial},{"reduce_noise_matches_filter",reduce_noise_matches_filter},{"reduce_noise_scaled_views",reduce_noise_scaled_views},{"reduce_noise_edges",reduce_noise_edges},{"reduce_noise_structure",reduce_noise_structure},{"reduce_noise_deferred",reduce_noise_deferred},{"reduce_noise_cancel_budget",reduce_noise_cancel_budget},{"reduce_noise_concurrent_compute_joins",reduce_noise_concurrent_compute_joins}};try{if(argc!=2||!tests.contains(argv[1]))throw std::runtime_error("Specify cache test");tests.at(argv[1])();std::cout<<"PASS "<<argv[1]<<"\n";return 0;}catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<"\n";return 1;}}
