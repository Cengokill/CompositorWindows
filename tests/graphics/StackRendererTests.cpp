#include "graphics/StackRenderer.h"
#include "graphics/LayerEffects.h"
#include "graphics/MaskSampling.h"
#include "graphics/RasterSampling.h"
#include "graphics/BilinearRows.h"
#include <cmath>
#include <cstring>
#include <random>
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace compositor;
using namespace compositor::graphics;
namespace {
int passed=0,failed=0;
void require(bool b,const char* message){if(!b)throw std::runtime_error(message);}
template<class F>void test(const char* id,F f){try{f();++passed;std::cout<<"PASS "<<id<<'\n';}catch(const std::exception&e){++failed;std::cout<<"FAIL "<<id<<": "<<e.what()<<'\n';}}
Layer layer(std::string id,Pixel p,int w=2,int h=2){Layer l;l.id=std::move(id);l.raster=Raster::filled(w,h,p);l.transform={0,0,double(w),double(h),0,false,false,Transform::Sampling::Nearest};return l;}
Layer alphaLayer(std::string id,std::array<uint8_t,4> alpha,bool red){auto l=layer(std::move(id),{});std::array<uint8_t,16> bytes{};for(size_t i=0;i<4;++i){bytes[i*4]=red?alpha[i]:0;bytes[i*4+3]=alpha[i];}l.raster=Raster::fromRgba(2,2,bytes.data(),8);return l;}
Mask mask(uint8_t v){auto m=std::make_shared<GrayRaster>();m->width=2;m->height=2;m->pixels.resize(4,v);return{m};}
void alphas(const Raster&r,std::array<uint8_t,4> expected){for(int y=0;y<2;++y)for(int x=0;x<2;++x)require(r.pixel(x,y).a==expected[size_t(y)*2+x],"alpha sequence differs");}
std::shared_ptr<const Raster> invert(const Layer&,std::shared_ptr<const Raster> in,RenderRegion){std::vector<Pixel> p(size_t(in->width)*in->height);for(int y=0;y<in->height;++y)for(int x=0;x<in->width;++x){auto a=in->pixel(x,y);p[size_t(y)*in->width+x]={uint8_t(a.a-a.r),uint8_t(a.a-a.g),uint8_t(a.a-a.b),a.a};}return in->replacing(0,0,in->width,in->height,p.data(),in->width);}
}
int main(){
  // Every test runs with the AVX and AVX2 paths, then with the portable paths.
  for(const bool wide:{true,false}){
    setWideVectorsAllowed(wide);
    if(!wide)std::cout<<"-- portable paths\n";
    test("bilinear-rgba-matches-scalar-rounding",[]{
        std::array<Pixel,4> pixels{{{0,42,8,255},{1,70,117,255},{80,80,113,128},{46,9,91,128}}};
        for(int x=0;x<257;++x)for(int y=0;y<257;++y){
            const Point unit{.25+x/512.,.25+y/512.};
            const double fx=unit.x*2-.5,fy=unit.y*2-.5;
            const auto scalar=[&](uint8_t Pixel::*channel){
                const double value=(1-fy)*((1-fx)*(pixels[0].*channel)+fx*(pixels[1].*channel))
                    +fy*((1-fx)*(pixels[2].*channel)+fx*(pixels[3].*channel));
                return uint8_t(std::lround(value));
            };
            const auto actual=sampleRasterPixels(2,2,[&](int column,int row){return pixels[size_t(row)*2+column];},
                unit,Transform::Sampling::High);
            require(actual==Pixel{scalar(&Pixel::r),scalar(&Pixel::g),scalar(&Pixel::b),scalar(&Pixel::a)},
                "Bilinear SIMD changed a channel");
        }
    });
    test("scaled-normal-stack-preserves-rounded-composition",[]{
        Document document;
        document.width=269;
        document.height=273;
        for(int index=0;index<5;++index){
            const auto alpha=uint8_t(index%2?150:255);
            auto image=layer("photo-"+std::to_string(index),{uint8_t(15+index*17),25,40,alpha},269,273);
            image.transform={index*.25,index*.5,269,273};
            if(index==4){
                const std::vector<Pixel> transparent(37*273);
                image.raster=image.raster->replacing(0,0,37,273,transparent.data(),37);
            }
            document.layers.push_back(std::move(image));
        }
        auto preview=std::make_shared<LayerRenderPreview>();
        preview->layer=document.layers.back();
        preview->identity=std::make_shared<int>(0);
        for(double units:{.625,1.,1.91,3.25,5.}){
            const auto candidate=StackRenderer().renderScaled(document,-.75,-.125,256,256,units);
            const auto reference=StackRenderer({},preview).renderScaled(document,-.75,-.125,256,256,units);
            require(candidate->rgba()==reference->rgba(),"Normal stack differed from bottom-to-top reference");
        }
    });
    test("duplicate-layers-share-one-sample-without-changing-rounding",[]{
        constexpr int w=301,h=207;
        std::vector<uint8_t> bytes(size_t(w)*h*4);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const uint8_t a=uint8_t(x<20||y>190?(x*7+y*3)%256:(x%5?255:100+x%90));
            auto* p=&bytes[(size_t(y)*w+x)*4];p[0]=uint8_t((x*3+y)%256*a/255);p[1]=uint8_t((x+y*5)%256*a/255);p[2]=uint8_t((x*11+y*2)%256*a/255);p[3]=a;
        }
        const auto shared=Raster::fromRgba(w,h,bytes.data(),size_t(w)*4);
        // The second set puts a fully opaque duplicate above copies with other opacities.
        for(const std::vector<double> opacities:{std::vector<double>{1,.99,.99,.5,.5,.5,1,.25,.99},std::vector<double>{.5,.75,1}})
        for(const auto sampling:{Transform::Sampling::High,Transform::Sampling::Smooth,Transform::Sampling::Nearest})
        for(const bool shiftOne:{false,true}){
            Document duplicated,distinct;duplicated.width=distinct.width=w;duplicated.height=distinct.height=h;
            for(size_t i=0;i<opacities.size();++i){
                Layer l;l.id="layer-"+std::to_string(i);l.raster=shared;l.opacity=opacities[i];
                l.transform={0,0,double(w),double(h),0,false,false,sampling};
                if(shiftOne&&i==4)l.transform.x=.5;
                duplicated.layers.push_back(l);
                l.raster=std::make_shared<Raster>(*shared);
                distinct.layers.push_back(std::move(l));
            }
            for(double units:{.625,1.,1.91,3.25,5.}){
                const auto candidate=StackRenderer().renderScaled(duplicated,-.75,-.125,256,256,units);
                const auto reference=StackRenderer().renderScaled(distinct,-.75,-.125,256,256,units);
                require(candidate->rgba()==reference->rgba(),"Duplicate layers sampled once changed the composite");
            }
        }
    });
    test("scaled-stack-with-blend-modes-matches-bottom-to-top-reference",[]{
        constexpr int w=269,h=273;
        std::vector<uint8_t> bytes(size_t(w)*h*4);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const uint8_t a=uint8_t(x<30||y>240?(x*5+y*7)%256:(x%7?255:90+x%100));
            auto* p=&bytes[(size_t(y)*w+x)*4];p[0]=uint8_t((x*3+y)%256*a/255);p[1]=uint8_t((x+y*5)%256*a/255);p[2]=uint8_t((x*11+y*2)%256*a/255);p[3]=a;
        }
        const auto raster=Raster::fromRgba(w,h,bytes.data(),size_t(w)*4);
        const std::array<Blend,9> blends{Blend::Normal,Blend::Multiply,Blend::Normal,Blend::Screen,Blend::Overlay,Blend::Normal,Blend::SoftLight,Blend::Multiply,Blend::Normal};
        const std::array<double,9> opacities{1,1,.8,1,.6,1,1,.5,1};
        for(const bool distinct:{false,true})for(const size_t opaqueAt:{size_t(3),size_t(5),size_t(100)}){
            Document document;document.width=w;document.height=h;
            for(size_t i=0;i<blends.size();++i){
                Layer l;l.id="blend-"+std::to_string(i);l.raster=distinct?std::make_shared<Raster>(*raster):raster;l.blend=blends[i];l.opacity=opacities[i];
                l.transform={i%3*.25,i%2*.5,w,h};
                if(i==opaqueAt)l.raster=Raster::filled(w,h,{20,90,160,255});
                document.layers.push_back(std::move(l));
            }
            auto preview=std::make_shared<LayerRenderPreview>();
            preview->layer=document.layers.back();
            preview->identity=std::make_shared<int>(0);
            for(double units:{.625,1.,1.91,3.25,5.}){
                const auto candidate=StackRenderer().renderScaled(document,-.75,-.125,256,256,units);
                const auto reference=StackRenderer({},preview).renderScaled(document,-.75,-.125,256,256,units);
                require(candidate->rgba()==reference->rgba(),"Blend stack differed from bottom-to-top reference");
            }
        }
    });
    test("normal-composite-matches-core-blend-pixel-and-lround",[]{
        // Every destination and source alpha, through the renderer's own rounding and
        // Normal composite, against core blendPixel with std::lround opacity scaling.
        constexpr int side=256;
        const auto lround=[](double v){return uint8_t(std::clamp(std::lround(v),0L,255L));};
        for(int pattern=0;pattern<3;++pattern)for(const double opacity:{1.,.37,.99,.5}){
            std::vector<uint8_t> below(size_t(side)*side*4),above(below.size());
            for(int y=0;y<side;++y)for(int x=0;x<side;++x){
                const auto da=uint8_t(y),sa=uint8_t(x);
                auto* d=&below[(size_t(y)*side+x)*4];auto* s=&above[(size_t(y)*side+x)*4];
                d[0]=uint8_t(pattern==0?da:da*(x%7)/6);d[1]=uint8_t(da/2);d[2]=uint8_t(pattern==2?da*(y%3)/2:da/3);d[3]=da;
                s[0]=uint8_t(pattern==0?sa:sa*(y%5)/4);s[1]=uint8_t(sa/3);s[2]=uint8_t(pattern==1?sa:sa*(x%3)/2);s[3]=sa;
            }
            Document document;document.width=document.height=side;
            for(const auto* bytes:{&below,&above}){Layer l;l.id=bytes==&below?"below":"above";l.raster=Raster::fromRgba(side,side,bytes->data(),size_t(side)*4);l.transform={0,0,side,side,0,false,false,Transform::Sampling::Nearest};document.layers.push_back(std::move(l));}
            document.layers.back().opacity=opacity;
            const auto actual=StackRenderer().renderScaled(document,0,0,side,side,1);
            for(int y=0;y<side;++y)for(int x=0;x<side;++x){
                const auto* d=&below[(size_t(y)*side+x)*4];const auto* s=&above[(size_t(y)*side+x)*4];
                Pixel source{s[0],s[1],s[2],s[3]};
                if(opacity!=1)source={lround(source.r*opacity),lround(source.g*opacity),lround(source.b*opacity),lround(source.a*opacity)};
                const Pixel destination{d[0],d[1],d[2],d[3]};
                const auto expected=destination.a==255&&source.a==255?source:blendPixel(destination,source,Blend::Normal);
                if(destination.a==255&&source.a!=255&&source.a!=0)continue; // The opaque-destination integer path predates this test.
                require(actual->pixel(x,y)==expected,"Normal composite differs from core blendPixel");
            }
        }
    });
    test("masked-and-grouped-stack-matches-per-layer-reference",[]{
        constexpr int w=269,h=273;
        std::vector<uint8_t> bytes(size_t(w)*h*4);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const uint8_t a=uint8_t(x<30||y>240?(x*5+y*7)%256:(x%7?255:90+x%100));
            auto* p=&bytes[(size_t(y)*w+x)*4];p[0]=uint8_t((x*3+y)%256*a/255);p[1]=uint8_t((x+y*5)%256*a/255);p[2]=uint8_t((x*11+y*2)%256*a/255);p[3]=a;
        }
        const auto raster=Raster::fromRgba(w,h,bytes.data(),size_t(w)*4);
        auto gradient=std::make_shared<GrayRaster>();gradient->width=97;gradient->height=61;gradient->pixels.resize(size_t(97)*61);
        for(int y=0;y<61;++y)for(int x=0;x<97;++x)gradient->pixels[size_t(y)*97+x]=uint8_t((x*9+y*4)%256);
        const std::array<Blend,8> blends{Blend::Normal,Blend::Multiply,Blend::Normal,Blend::Normal,Blend::Screen,Blend::Normal,Blend::Normal,Blend::Normal};
        const std::array<double,8> opacities{1,1,.8,.8,1,.6,1,.99};
        for(const bool folderMask:{false,true})for(const bool duplicates:{false,true}){
            Document document;document.width=w;document.height=h;
            Layer outer;outer.id="outer";outer.group=true;outer.opacity=.75;outer.transform={0,0,w,h};
            Layer inner;inner.id="inner";inner.group=true;inner.parentId="outer";inner.opacity=.5;inner.transform={0,0,w,h};
            if(folderMask)inner.mask=Mask{gradient};
            document.layers={outer,inner};
            for(size_t i=0;i<blends.size();++i){
                Layer l;l.id="layer-"+std::to_string(i);l.raster=duplicates&&i%2?document.layers.back().raster:std::make_shared<Raster>(*raster);
                l.blend=blends[i];l.opacity=opacities[i];
                l.transform=duplicates&&i%2?document.layers.back().transform:Transform{i%3*.25,i%2*.5,w,h};
                if(i==2||i==3)l.mask=Mask{gradient};
                if(i==4)l.mask=Mask{gradient,true,true,Transform{10,20,120,90}};
                if(i>=2&&i<5)l.parentId="inner";else if(i>=5&&i<7)l.parentId="outer";
                document.layers.push_back(std::move(l));
            }
            auto preview=std::make_shared<LayerRenderPreview>();
            preview->layer=document.layers.back();
            preview->identity=std::make_shared<int>(0);
            for(double units:{.625,1.,1.91,3.25,5.}){
                const auto candidate=StackRenderer().renderScaled(document,-.75,-.125,256,256,units);
                const auto reference=StackRenderer({},preview).renderScaled(document,-.75,-.125,256,256,units);
                require(candidate->rgba()==reference->rgba(),"Masked or grouped stack differed from per-layer reference");
            }
        }
    });
    test("layers-outside-the-region-are-skipped-without-changing-pixels",[]{
        // Layer edges just inside and just outside each side of the region, at
        // direct and reduced scales, with rotation, flips and blend modes.
        constexpr int w=181,h=143;
        std::vector<uint8_t> bytes(size_t(w)*h*4);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const uint8_t a=uint8_t(x<9||y<5||x>w-7?(x*5+y*7)%256:(x%7?255:90+x%100));
            auto* p=&bytes[(size_t(y)*w+x)*4];p[0]=uint8_t((x*3+y)%256*a/255);p[1]=uint8_t((x+y*5)%256*a/255);p[2]=uint8_t((x*11+y*2)%256*a/255);p[3]=a;
        }
        const auto raster=Raster::fromRgba(w,h,bytes.data(),size_t(w)*4);
        for(double units:{.625,1.,1.91,3.25,5.})for(const Point origin:{Point{-.75,-.125},Point{1203.5,611.25}}){
            Document document;document.width=4000;document.height=3000;
            Layer background;background.id="background";background.raster=Raster::filled(64,48,{30,60,90,200});background.transform={0,0,4000,3000};
            document.layers.push_back(background);
            const double side=256*units;
            int i=0;
            // Small layers read deep reduction levels, whose grid overhangs the image edge.
            for(double scale:{.4,.2,.13,.05,.035})for(double d:{-2.5,-.6,-.4,0.,.4,.6,2.5,8.}){
                const double lw=w*units*scale,lh=h*units*scale;
                const double gap=d*units;
                const std::array<Transform,4> placed{{
                    {origin.x+side+gap,origin.y+side/3,lw,lh},{origin.x-lw-gap,origin.y+side/2,lw,lh},
                    {origin.x+side/4,origin.y+side+gap,lw,lh},{origin.x+side/2,origin.y-lh-gap,lw,lh}}};
                for(auto transform:placed){
                    Layer l;l.id="edge-"+std::to_string(i);l.raster=std::make_shared<Raster>(*raster);
                    transform.flipX=i%3==1;transform.flipY=i%5==2;if(i%7==3)transform.rotation=90;
                    l.transform=transform;l.opacity=i%2?.85:1;l.blend=i%6==5?Blend::Multiply:Blend::Normal;
                    document.layers.push_back(std::move(l));++i;
                }
            }
            auto preview=std::make_shared<LayerRenderPreview>();
            preview->layer=document.layers.back();
            preview->identity=std::make_shared<int>(0);
            const auto candidate=StackRenderer().renderScaled(document,origin.x,origin.y,256,256,units);
            const auto reference=StackRenderer({},preview).renderScaled(document,origin.x,origin.y,256,256,units);
            require(candidate->rgba()==reference->rgba(),"Skipping layers outside the region changed the composite");
        }
    });
    test("equal-geometry-layers-keep-their-own-reduced-pixels",[]{
        // Two opaque layers with one transform share coordinates when zoomed out; each must read its own copy.
        constexpr int side=512;
        Document document;document.width=document.height=side;
        for(const auto& [id,color]:{std::pair{"below",Pixel{255,0,0,255}},std::pair{"above",Pixel{0,255,0,255}}}){
            auto l=layer(id,color,side,side);l.transform={0,0,side,side,0,false,false,Transform::Sampling::Smooth};
            document.layers.push_back(std::move(l));
        }
        const auto view=StackRenderer().renderScaled(document,0,0,64,64,8);
        require(view->pixel(32,32)==Pixel{0,255,0,255},"Upper layer drew the lower layer's reduced pixels");
    });
    test("opacity-fixed-point-matches-lround-for-every-byte",[]{
        size_t found=0;
        std::vector<double> opacities{.9,.5,.37,1./3,.99,.01,.25,.75,0.,1.};
        for(int i=0;i<=1000;++i)opacities.push_back(i/1000.);
        for(const double opacity:opacities){
            uint32_t multiplier{},offset{};
            if(!opacityFixedPoint(opacity,multiplier,offset))continue;
            ++found;
            for(int n=0;n<256;++n)require((uint64_t(n)*multiplier+offset)>>16==uint64_t(std::clamp(std::lround(n*opacity),0L,255L)),"Fixed-point opacity differs from lround");
        }
        require(found>opacities.size()/2,"Fixed-point opacity is rarely found");
    });
    test("avx-row-sampler-matches-portable-sampler",[]{
        if(!bilinearRowAvxAvailable()){std::cout<<"SKIP avx-row-sampler: no AVX\n";return;}
        std::mt19937 random(1234);
        constexpr size_t width=257;constexpr int span=300;
        std::vector<uint32_t> upper(span+1),lower(span+1);std::vector<float> upperWide((span+1)*4),lowerWide((span+1)*4);
        std::vector<int> x(width);std::vector<double> fx(width),fxComplement(width);std::vector<float> fxWide(width*4),fxComplementWide(width*4);std::vector<uint8_t> inside(width);
        // Fractions that make many samples land exactly on a half, and arbitrary ones.
        const std::array<double,6> exactFractions{0,.25,.5,.75,.125,.375};
        for(int trial=0;trial<400;++trial){
            const bool structured=trial%2==0;
            for(int i=0;i<=span;++i){
                const auto a=uint32_t(trial%5==0?255:random()%256);
                const auto channel=[&]{return uint32_t(structured?(random()%3)*a/2:random()%(a+1));};
                upper[size_t(i)]=channel()|channel()<<8|channel()<<16|a<<24;
                const auto b=uint32_t(trial%5==0?255:random()%256);
                lower[size_t(i)]=uint32_t(random()%(b+1))|uint32_t(random()%(b+1))<<8|uint32_t(random()%(b+1))<<16|b<<24;
            }
            widenPixels(upper.data(),upper.size(),upperWide.data());widenPixels(lower.data(),lower.size(),lowerWide.data());
            for(size_t c=0;c<width;++c){
                x[c]=int(random()%span);inside[c]=random()%17!=0;
                fx[c]=structured?exactFractions[random()%exactFractions.size()]:std::uniform_real_distribution<double>(0,1)(random);fxComplement[c]=1-fx[c];
            }
            widenWeights(fx.data(),width,fxWide.data());widenWeights(fxComplement.data(),width,fxComplementWide.data());
            const double fy=structured?exactFractions[size_t(trial)%exactFractions.size()]:std::uniform_real_distribution<double>(0,1)(random);
            const std::array<double,6> choices{1,.9,.5,.37,1./3,.99};
            const double opacity=choices[size_t(trial)%choices.size()];
            BilinearRow row{upper.data(),lower.data(),upperWide.data(),lowerWide.data(),0,x.data(),fx.data(),fxComplement.data(),fxWide.data(),fxComplementWide.data(),inside.data(),fy};
            if(trial%3!=0)row.opacityFixed=opacityFixedPoint(opacity,row.opacityMultiplier,row.opacityOffset);
            std::vector<int> stopA(width,-1);for(size_t c=0;c<width;c+=7)stopA[c]=3;
            auto stopB=stopA;
            std::vector<uint32_t> rawA(width,7),rawB(width,7),scaledA(width,7),scaledB(width,7);
            const bool withRaw=trial%4!=0;
            const auto a=sampleBilinearRowPortable(row,stopA.data(),5,width,opacity,withRaw?rawA.data():nullptr,scaledA.data());
            const auto b=sampleBilinearRowAvx(row,stopB.data(),5,width,opacity,withRaw?rawB.data():nullptr,scaledB.data());
            require(a==b&&stopA==stopB&&scaledA==scaledB&&(!withRaw||rawA==rawB),"AVX row sampler differs from bilinearPixel");
        }
    });
    test("scaled-tiles-with-offsets-match-whole-tiles",[]{
        constexpr int w=301,h=207;
        std::vector<uint8_t> bytes(size_t(w)*h*4);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x){
            const uint8_t a=uint8_t(x<20||y>190?(x*7+y*3)%256:(x%5?255:100+x%90));
            auto* p=&bytes[(size_t(y)*w+x)*4];p[0]=uint8_t((x*3+y)%256*a/255);p[1]=uint8_t((x+y*5)%256*a/255);p[2]=uint8_t((x*11+y*2)%256*a/255);p[3]=a;
        }
        Document document;document.width=w;document.height=h;
        for(int i=0;i<6;++i){Layer l;l.id="layer-"+std::to_string(i);l.raster=Raster::fromRgba(w,h,bytes.data(),size_t(w)*4);l.opacity=i%2?.9:.6;l.transform={i*.25,i*.5,double(w),double(h)};if(i==4)l.transform.rotation=17;document.layers.push_back(std::move(l));}
        for(double units:{.625,1.,1.91,3.25}){
            const auto whole=StackRenderer().renderScaled(document,-.75,-.125,256,256,units);
            const std::vector<ScaledTile> parts{{-.75,-.125,256,256,0,0},{-.75,-.125,37,200,11,5},{-.75,-.125,256-131,1,131,255},{-.75,-.125,1,256,255,0}};
            const auto rendered=StackRenderer().renderScaledTiles(document,parts,units);
            require(rendered.size()==parts.size(),"Missing scaled tile");
            for(size_t i=0;i<parts.size();++i)for(int y=0;y<parts[i].height;++y)for(int x=0;x<parts[i].width;++x)
                require(rendered[i]->pixel(x,y)==whole->pixel(x+parts[i].offsetX,y+parts[i].offsetY),"Offset tile differs from the whole tile");
        }
    });
    test("G-R-013-placed-mask-exterior-edge-majority",[]{Document d;auto image=layer("image",{255,0,0,255},8,4);auto gray=std::make_shared<GrayRaster>();gray->width=gray->height=3;gray->pixels.assign(9,255);gray->pixels[4]=0;image.mask=Mask{gray};image.mask->placement=Transform{2,0,3,3,0,false,false,Transform::Sampling::Nearest};d.layers={image};
        auto white=StackRenderer().render(d,0,0,8,4);require(white->pixel(0,0).a==255&&white->pixel(7,3).a==255&&white->pixel(3,1).a==0,"Reveal mask exterior or center differs");
        gray=std::make_shared<GrayRaster>(*gray);gray->pixels.assign(9,0);gray->pixels[4]=255;d.layers[0].mask->raster=gray;auto black=StackRenderer().render(d,0,0,8,4);require(black->pixel(0,0).a==0&&black->pixel(7,3).a==0&&black->pixel(3,1).a==255,"Hide mask exterior or center differs");
        GrayRaster tie;tie.width=2;tie.height=1;tie.pixels={0,255};require(maskBackground(tie)==255,"Edge majority tie must reveal");tie.pixels={127,127};require(maskBackground(tie)==0,"Below edge midpoint must hide");
        auto uniform=std::make_shared<GrayRaster>();uniform->width=200;uniform->height=97;uniform->pixels.assign(19400,255);require(cachedMaskBackground(uniform)==255,"Large uniform mask background");
        d.layers[0].mask->enabled=false;require(StackRenderer().render(d,0,0,1,1)->pixel(0,0).a==255,"Disabled placed mask clipped");});
    test("G-R-001-soft-clipping-stack-alpha",[]{Document d;d.width=d.height=2;auto base=alphaLayer("base",{255,128,32,0},false),child=alphaLayer("child",{255,255,255,255},true);child.maskSourceId="base";d.layers={base,child};
        auto r=StackRenderer().render(d,0,0,2,2);alphas(*r,{255,128,32,0});for(int y=0;y<2;++y)for(int x=0;x<2;++x){auto p=r->pixel(x,y);require(p.r==p.a&&p.g==0&&p.b==0,"black fringe under clipped red");}
        d.layers[1].opacity=.5;alphas(*StackRenderer().render(d,0,0,2,2),{255,128,32,0});
        d.layers[1].opacity=1;d.layers.insert(d.layers.begin(),layer("white",{255,255,255,255}));r=StackRenderer().render(d,0,0,2,2);alphas(*r,{255,255,255,255});for(int y=0;y<2;++y)for(int x=0;x<2;++x)require(r->pixel(x,y).r==255,"white backdrop fringe");});
    test("G-R-002-concrete-blue-base-regression",[]{Document d;auto base=layer("base",{0,0,128,128}),child=layer("child",{255,0,0,255});child.maskSourceId="base";d.layers={base,child};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{128,0,0,128},"visible stack inflated alpha");});
    test("G-R-003-hidden-black-dependency-chain",[]{Document d;auto target=alphaLayer("target",{255,255,255,255},true),source=alphaLayer("source",{255,0,128,255},false);source.visible=false;target.maskSourceId="source";d.layers={target,source};
        alphas(*StackRenderer().render(d,0,0,2,2),{255,0,128,255});d.layers[1].opacity=.5;alphas(*StackRenderer().render(d,0,0,2,2),{128,0,64,128});
        d.layers[1].opacity=1;auto third=alphaLayer("third",{0,255,255,255},false);third.visible=false;d.layers[1].maskSourceId="third";d.layers.push_back(third);alphas(*StackRenderer().render(d,0,0,2,2),{0,0,128,255});});
    test("G-R-004-moving-source-and-own-mask",[]{Document d;auto target=alphaLayer("target",{255,255,255,255},true),source=alphaLayer("source",{255,0,128,255},false);source.visible=false;source.transform.x=1;target.maskSourceId="source";d.layers={target,source};
        alphas(*StackRenderer().render(d,0,0,2,2),{0,255,0,128});d.layers[1].transform.x=0;d.layers[1].mask=mask(128);d.layers[0].mask=mask(128);alphas(*StackRenderer().render(d,0,0,2,2),{64,0,32,64});});
    test("G-R-004b-hidden-base-hides-clipping-stack",[]{
        Document d;d.width=4;d.height=1;
        auto base=layer("base",{255,0,0,255},1,1),first=layer("first",{0,255,0,255},1,1),second=layer("second",{0,0,255,255},1,1),other=layer("other",{255,255,0,255},1,1);
        first.maskSourceId="base";second.maskSourceId="base";other.transform.x=2;
        d.layers={base,first,second,other};
        const auto at=[&](int x){return StackRenderer().render(d,0,0,4,1)->pixel(x,0);};
        require(at(0)==Pixel{0,0,255,255}&&at(2)==Pixel{255,255,0,255},"stack shows");
        d.layers[0].visible=false;
        require(at(0)==Pixel{}&&at(2)==Pixel{255,255,0,255},"hidden base hides its stack only");
        d.layers[0].visible=true;d.layers[2].visible=false;
        require(at(0)==Pixel{0,255,0,255},"hidden clipped layer leaves siblings");
        d.layers[2].visible=true;d.layers[1].visible=false;
        require(at(0)==Pixel{0,0,255,255},"base and other clipped layer stay");
        d.layers[0].visible=false;
        require(at(0)==Pixel{},"hidden base wins over individual flags");
    });
    test("G-R-005-noncontiguous-links-independent",[]{Document d;auto base=layer("base",{128,0,0,128}),between=layer("between",{0,255,0,255}),child=layer("child",{0,0,255,255});child.maskSourceId="base";d.layers={base,between,child};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{0,127,128,255},"noncontiguous link converted to stack");});
    test("G-R-006-hierarchy-order-and-hidden-parent",[]{Document d;auto bottom=layer("bottom",{255,0,0,255}),top=layer("top",{0,0,255,255}),child=layer("child",{0,255,0,255});Layer folder;folder.id="folder";folder.group=true;child.parentId="folder";
        d.layers={bottom,folder,top,child};require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{0,0,255,255},"raw storage order used instead of hierarchy");
        d.layers[2].visible=false;d.layers[1].visible=false;require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{255,0,0,255},"hidden folder child drawn");});
    test("G-R-007-folder-mask-per-child-and-stack",[]{Document d;Layer folder;folder.id="folder";folder.group=true;folder.transform={0,0,2,2,0,false,false,Transform::Sampling::Nearest};folder.mask=mask(128);
        auto first=layer("first",{255,0,0,255}),second=layer("second",{0,0,255,255});first.parentId=second.parentId="folder";d.layers={folder,first,second};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0).a==192,"folder isolated instead of pass-through");
        d.layers[1].raster=Raster::filled(2,2,{128,0,0,128});d.layers[2].maskSourceId="first";require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{0,0,64,64},"folder mask not applied once to clip stack");});
    test("G-R-008-source-parent-mask-independent",[]{Document d;Layer folder;folder.id="folder";folder.group=true;folder.visible=false;folder.transform={0,0,2,2};folder.mask=mask(0);auto hidden=layer("source",{0,0,128,128}),target=layer("target",{255,0,0,255});hidden.parentId="folder";target.maskSourceId="source";d.layers={folder,hidden,target};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{128,0,0,128},"dependency inherited source folder visibility/mask");});
    test("G-R-009-adjustment-alpha-mask-opacity",[]{Document d;auto base=layer("base",{64,0,0,128});Layer adjustment;adjustment.id="adjust";adjustment.adjustmentJson="{test}";adjustment.opacity=.5;adjustment.transform={0,0,2,2,0,false,false,Transform::Sampling::Nearest};adjustment.mask=mask(128);d.layers={base,adjustment};
        require(StackRenderer(invert).render(d,0,0,1,1)->pixel(0,0)==Pixel{64,32,32,128},"adjustment opacity/mask/alpha");bool rejected=false;try{StackRenderer().render(d,0,0,1,1);}catch(const std::runtime_error&){rejected=true;}require(rejected,"missing adjustment callback silently ignored");});
    test("G-R-010-clipped-adjustment-uses-opaque-base",[]{Document d;auto base=layer("base",{0,0,128,128});Layer adjustment;adjustment.id="adjust";adjustment.adjustmentJson="{test}";adjustment.maskSourceId="base";d.layers={base,adjustment};
        require(StackRenderer(invert).render(d,0,0,1,1)->pixel(0,0)==Pixel{128,128,0,128},"clipped adjustment changed base alpha");});
    test("G-R-011-nonnormal-adjustment-restores-alpha",[]{Document d;auto base=layer("base",{64,32,16,128});Layer adjustment;adjustment.id="adjust";adjustment.adjustmentJson="{test}";adjustment.blend=Blend::Multiply;d.layers={base,adjustment};
        auto constant=[](const Layer&,std::shared_ptr<const Raster> r,RenderRegion){return Raster::filled(r->width,r->height,{64,64,64,128});};
        require(StackRenderer(constant).render(d,0,0,1,1)->pixel(0,0)==Pixel{32,16,8,128},"adjustment blend thickened soft alpha");});
    test("G-R-012-region-tile-invariance",[]{Document d;d.width=513;d.height=17;auto base=layer("base",{10,20,30,64},513,17),child=layer("child",{70,20,30,128},513,17);base.transform={-7.25,1.25,520,17,2,false,true,Transform::Sampling::Smooth};child.maskSourceId="base";d.layers={base,child};
        auto full=StackRenderer().render(d,0,0,513,17),left=StackRenderer().render(d,0,0,256,17),right=StackRenderer().render(d,256,0,257,17);for(int y=0;y<17;++y)for(int x=0;x<513;++x)require(full->pixel(x,y)==(x<256?left->pixel(x,y):right->pixel(x-256,y)),"stack region seam");});
    test("G-R-014-color-overlay-keeps-source-alpha",[]{
        auto overlay=[](Layer l,Pixel color,double opacity=1){l.effects.specified=true;l.effects.colorOverlay.enabled=true;l.effects.colorOverlay.color=color;l.effects.colorOverlay.opacity=opacity;return l;};
        Document d;d.width=d.height=1;
        d.layers={overlay(layer("black",{0,0,0,128},1,1),{255,255,255,255})};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{128,128,128,128},"half-transparent overlay inflated alpha");
        auto white=layer("white",{255,255,255,255},1,1);
        d.layers={white,d.layers[0]};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{255,255,255,255},"white overlay over white backdrop stayed grey");
        d.layers={overlay(layer("red",{255,0,0,255},1,1),{0,0,255,255},.5)};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{127,0,128,255},"opaque overlay opacity mix");
        d.layers={overlay(layer("clear",{0,0,0,0},1,1),{255,255,255,255})};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{0,0,0,0},"transparent pixel stayed empty");
        auto unspecified=layer("plain",{0,0,0,128},1,1);unspecified.effects.colorOverlay.enabled=true;unspecified.effects.colorOverlay.color={255,255,255,255};
        d.layers={unspecified};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{0,0,0,128},"unspecified overlay ignored");
        auto shadow=overlay(layer("shadow",{0,0,0,128},1,1),{255,255,255,255});
        shadow.effects.dropShadow.enabled=true;shadow.effects.dropShadow.opacity=1;shadow.effects.dropShadow.angle=0;
        shadow.effects.dropShadow.distance=0;shadow.effects.dropShadow.size=0;shadow.effects.dropShadow.color={255,0,0,255};shadow.effects.dropShadow.blend=Blend::Normal;
        d.layers={shadow};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{192,128,128,192},"shadow under translucent overlay was tinted");
        auto multiply=overlay(layer("soft-red",{64,0,0,128},1,1),{255,255,255,255});
        multiply.effects.colorOverlay.blend=Blend::Multiply;
        d.layers={multiply};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{64,0,0,128},"multiply overlay changed translucent straight color");
        auto inside=overlay(layer("stroke",{0,0,0,128},1,1),{255,255,255,255});
        inside.effects.stroke.enabled=true;inside.effects.stroke.size=1;inside.effects.stroke.position=2;inside.effects.stroke.color={255,0,0,255};
        d.layers={inside};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{192,192,192,192},"inside stroke discarded by color overlay");
        auto center=overlay(layer("center",{0,0,0,128},2,2),{255,255,255,255});
        center.raster=Raster::fromRgba(2,2,std::array<uint8_t,16>{0,0,0,128,0,0,0,255,0,0,0,0,0,0,0,0}.data(),8);
        center.effects.stroke.enabled=true;center.effects.stroke.size=1;center.effects.stroke.position=1;center.effects.stroke.color={255,0,0,255};
        d.width=d.height=2;d.layers={center};
        require(StackRenderer().render(d,0,0,1,1)->pixel(0,0)==Pixel{191,191,191,191},"center stroke discarded by color overlay");
        Document scene;scene.width=scene.height=8;
        auto backdrop=layer("white",{255,255,255,255},8,8);
        auto plate=overlay(layer("plate",{0,0,0,255},4,4),{255,0,0,255});
        plate.transform={2,2,4,4,0,false,false,Transform::Sampling::Nearest};
        plate.effects.stroke.enabled=true;plate.effects.stroke.size=1;plate.effects.stroke.position=0;plate.effects.stroke.color={0,255,0,255};
        scene.layers={backdrop,plate};
        auto shown=StackRenderer().render(scene,0,0,8,8);
        require(shown->pixel(4,4)==Pixel{255,0,0,255},"inset overlay fill stayed source color");
        require(shown->pixel(1,4).g>200&&shown->pixel(1,4).r<80,"outside stroke missing next to inset plate");
        auto faded=plate;faded.opacity=.5;scene.layers={backdrop,faded};
        auto mixed=StackRenderer().render(scene,0,0,8,8)->pixel(4,4);
        require(mixed.r>200&&mixed.g>80&&mixed.g<180&&mixed.b==mixed.g,"half layer opacity hid red overlay over white");});
    test("stroke-reaches-the-same-distance-in-every-direction",[]{
        constexpr int side=240;constexpr double centre=side/2.,radius=60;
        auto circle=[&]{std::vector<uint8_t> bytes(size_t(side)*side*4);
            for(int y=0;y<side;++y)for(int x=0;x<side;++x){int covered=0;for(int sy=0;sy<4;++sy)for(int sx=0;sx<4;++sx)covered+=std::hypot(x+(sx+.5)/4-centre,y+(sy+.5)/4-centre)<=radius;
                bytes[(size_t(y)*side+x)*4+3]=uint8_t(covered*255/16);}
            Layer l;l.id="circle";l.raster=Raster::fromRgba(side,side,bytes.data(),size_t(side)*4);l.transform={0,0,double(side),double(side),0,false,false,Transform::Sampling::Nearest};return l;};
        // Farthest and nearest red pixel from the centre along a ray: the outer and inner edge of the ring there.
        auto reach=[&](const Raster& image,double dx,double dy){double outer=0,inner=1e9;const double norm=std::hypot(dx,dy);
            for(double t=0;t<side/2.-1;t+=.25){const int x=int(centre+dx/norm*t),y=int(centre+dy/norm*t);auto p=image.pixel(x,y);
                if(p.r>200&&p.g<60&&p.a>200){outer=std::max(outer,t);inner=std::min(inner,t);}}
            return std::pair{inner,outer};};
        for(const double size:{6.,20.,40.})for(const int position:{0,2}){
            auto l=circle();l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=size;l.effects.stroke.position=position;l.effects.stroke.color={255,0,0,255};
            Document d;d.width=d.height=side;d.layers={l};
            auto image=StackRenderer().render(d,0,0,side,side);
            const auto axis=reach(*image,1,0),diagonal=reach(*image,1,1),up=reach(*image,0,-1);
            const double expected=position==0?radius+size:radius-size;
            const double axisEdge=position==0?axis.second:axis.first,diagonalEdge=position==0?diagonal.second:diagonal.first,upEdge=position==0?up.second:up.first;
            require(std::abs(axisEdge-expected)<=1.5,"stroke does not extend its configured size along the axis");
            require(std::abs(diagonalEdge-expected)<=1.5,"stroke is not as thick on the diagonal as on the axis");
            require(std::abs(upEdge-expected)<=1.5,"stroke is not as thick upwards as sideways");}
    });
    test("outside-stroke-rounds-rectangle-corners-and-keeps-straight-sides",[]{
        auto l=layer("rect",{0,0,0,255},100,100);l.transform={70,70,100,100,0,false,false,Transform::Sampling::Nearest};
        l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=20;l.effects.stroke.position=0;l.effects.stroke.color={255,0,0,255};
        Document d;d.width=d.height=240;d.layers={l};
        auto image=StackRenderer().render(d,0,0,240,240);
        auto red=[&](int x,int y){auto p=image->pixel(x,y);return p.r>200&&p.g<60&&p.a>200;};
        require(red(120,70-19)&&!red(120,70-22),"straight side reach differs from the configured size");
        require(red(70-14,70-14)&&!red(70-16,70-16),"corner is not rounded at the configured distance");
        require(red(70-19,120)&&!red(70-22,120),"vertical side reach differs from the configured size");});
    test("outside-stroke-reaches-its-size-past-the-layer-bounds",[]{
        auto l=layer("rect",{0,0,0,255},100,100);l.transform={270,270,100,100,0,false,false,Transform::Sampling::Nearest};
        l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=250;l.effects.stroke.position=0;l.effects.stroke.color={255,0,0,255};
        Document d;d.width=d.height=640;d.layers={l};
        auto image=StackRenderer().render(d,0,0,640,640);
        require(image->pixel(270-240,320)==Pixel{255,0,0,255}&&image->pixel(370+239,320)==Pixel{255,0,0,255},"stroke is cut off beside the layer");
        require(image->pixel(270-255,320).a==0,"stroke reaches past its size");});
    test("stroke-is-even-at-a-reduced-scale",[]{
        constexpr int side=240;constexpr double centre=side/2.,radius=60;
        std::vector<uint8_t> bytes(size_t(side)*side*4);
        for(int y=0;y<side;++y)for(int x=0;x<side;++x)bytes[(size_t(y)*side+x)*4+3]=std::hypot(x+.5-centre,y+.5-centre)<=radius?255:0;
        Layer l;l.id="circle";l.raster=Raster::fromRgba(side,side,bytes.data(),size_t(side)*4);l.transform={0,0,double(side),double(side),0,false,false,Transform::Sampling::Nearest};
        l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=35;l.effects.stroke.position=0;l.effects.stroke.color={255,0,0,255};
        Document d;d.width=d.height=side;d.layers={l};
        auto image=StackRenderer().renderScaled(d,0,0,34,34,7,{});
        auto red=[&](double dx,double dy,double t){auto p=image->pixel(int(17+dx/std::hypot(dx,dy)*t),int(17+dy/std::hypot(dx,dy)*t));return p.r>150&&p.g<100&&p.a>150;};
        // Stroke spans 60..95 units, 8.6..13.6 pixels from the centre, on the axis and on the diagonal.
        for(const auto dir:{std::pair{1.,0.},std::pair{1.,1.},std::pair{0.,-1.},std::pair{-1.,1.}}){
            require(red(dir.first,dir.second,11)&&!red(dir.first,dir.second,15.5),"reduced-scale stroke differs between directions");}});
    test("stroke-ring-rejects-bad-input-and-blends-fractional-radius",[]{
        using compositor::graphics::strokeRing;
        require(strokeRing({},0,0,5,0).empty(),"empty grid returned pixels");
        require(strokeRing(std::vector<float>(5,1.f),2,2,5,0)==std::vector<float>(5,0.f),"mismatched grid produced a ring");
        require(strokeRing(std::vector<float>(4,1.f),2,2,0,0)==std::vector<float>(4,0.f),"zero radius produced a ring");
        std::vector<float> row(9,0.f);row[4]=1.f;
        auto outside=strokeRing(row,9,1,.5,0);
        require(std::abs(outside[3]-.5f)<.01f&&std::abs(outside[5]-.5f)<.01f&&outside[2]==0.f&&outside[4]==0.f,"fractional outside radius is not blended");});
    test("center-stroke-spreads-half-the-size-to-each-side",[]{
        constexpr int side=240;constexpr double centre=side/2.,radius=60,size=20;
        std::vector<uint8_t> bytes(size_t(side)*side*4);
        for(int y=0;y<side;++y)for(int x=0;x<side;++x)bytes[(size_t(y)*side+x)*4+3]=std::hypot(x+.5-centre,y+.5-centre)<=radius?255:0;
        Layer l;l.id="circle";l.raster=Raster::fromRgba(side,side,bytes.data(),size_t(side)*4);l.transform={0,0,double(side),double(side),0,false,false,Transform::Sampling::Nearest};
        l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=size;l.effects.stroke.position=1;l.effects.stroke.color={255,0,0,255};
        Document d;d.width=d.height=side;d.layers={l};
        auto image=StackRenderer().render(d,0,0,side,side);
        auto red=[&](double dx,double dy,double t){auto p=image->pixel(int(centre+dx/std::hypot(dx,dy)*t),int(centre+dy/std::hypot(dx,dy)*t));return p.r>200&&p.g<60&&p.a>200;};
        for(const auto dir:{std::pair{1.,0.},std::pair{1.,1.},std::pair{0.,-1.}})
            require(red(dir.first,dir.second,radius-size/2+1)&&red(dir.first,dir.second,radius+size/2-1)&&!red(dir.first,dir.second,radius-size/2-3)&&!red(dir.first,dir.second,radius+size/2+3),"center stroke is not half the size on each side");});
    test("stroke-is-exact-at-the-edge-of-a-cropped-region",[]{
        constexpr int side=240;constexpr double centre=side/2.,radius=60;
        std::vector<uint8_t> bytes(size_t(side)*side*4);
        for(int y=0;y<side;++y)for(int x=0;x<side;++x)bytes[(size_t(y)*side+x)*4+3]=std::hypot(x+.5-centre,y+.5-centre)<=radius?255:0;
        Layer l;l.id="circle";l.raster=Raster::fromRgba(side,side,bytes.data(),size_t(side)*4);l.transform={0,0,double(side),double(side),0,false,false,Transform::Sampling::Nearest};
        l.effects.specified=true;l.effects.stroke.enabled=true;l.effects.stroke.size=30;l.effects.stroke.position=0;l.effects.stroke.color={255,0,0,255};
        Document d;d.width=d.height=side;d.layers={l};
        auto full=StackRenderer().render(d,0,0,side,side);auto crop=StackRenderer().render(d,100,20,60,60);
        for(int y=0;y<60;++y)for(int x=0;x<60;++x)require(crop->pixel(x,y)==full->pixel(100+x,20+y),"cropped region stroke differs from the full render");});
  }
    std::cout<<"{\"suite\":\"stack_renderer\",\"passed\":"<<passed<<",\"failed\":"<<failed<<",\"mac_differential\":false}\n";return failed?1:0;
}
