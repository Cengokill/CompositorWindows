#include "filters/PixelFilters.h"
#include "filters/BlurGpu.h"
#include "filters/RimLight.h"
#include "graphics/PixelAlgorithms.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <chrono>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif
using namespace compositor;
using namespace compositor::filters;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void fails(const std::function<void()>& action,const char* message){try{action();}catch(const std::exception&){return;}throw std::runtime_error(message);}
bool nearlyEqual(double a,double b){return std::abs(a-b)<1e-8;}
std::shared_ptr<const Raster> image(int w,int h,const std::function<Pixel(int,int)>& get){
    std::vector<std::uint8_t> p(std::size_t(w)*h*4);for(int y=0;y<h;++y)for(int x=0;x<w;++x){auto q=get(x,y);auto i=(std::size_t(y)*w+x)*4;p[i]=q.r;p[i+1]=q.g;p[i+2]=q.b;p[i+3]=q.a;}return Raster::fromRgba(w,h,p.data(),std::size_t(w)*4);
}
std::shared_ptr<const GrayRaster> mask(int w,int h,const std::function<std::uint8_t(int,int)>& get){auto p=std::make_shared<GrayRaster>();p->width=w;p->height=h;p->pixels.resize(std::size_t(w)*h);for(int y=0;y<h;++y)for(int x=0;x<w;++x)p->pixels[std::size_t(y)*w+x]=get(x,y);return p;}
Request request(Kind k,std::shared_ptr<const Raster> source){Request q;q.kind=k;q.source=std::move(source);q.transform={10,20,double(q.source->width),double(q.source->height)};return q;}
graphics::Rgba8View view(std::vector<std::uint8_t>& p,int w,int h){return {p,std::uint32_t(w),std::uint32_t(h),std::size_t(w)*4};}
void testRimLightKernel(){
    auto src=image(96,96,[](int,int){return Pixel{80,80,80,255};});
    auto subject=mask(96,96,[](int x,int y){return std::uint8_t(x>=24&&x<72&&y>=20&&y<76?255:0);});
    RimLightSettings s;s.glow=0;s.lights[0].angle=0;s.lights[0].color={1,0,0};s.lights[0].strength=100;s.lights[0].width=100;
    auto right=renderRimLight(*src,*subject,s,4000000000ULL);require(right->pixel(70,48).r>right->pixel(25,48).r,"rim light direction");require(right->pixel(70,48).g==80,"rim light color");require(right->pixel(4,4)==src->pixel(4,4),"rim leaves distant background alone");
    s.glow=100;auto glow=renderRimLight(*src,*subject,s,4000000000ULL);require(glow->pixel(73,48).r>right->pixel(73,48).r,"rim glow reaches background");s.glow=0;
    s.count=2;s.lights[1].angle=180;s.lights[1].strength=100;s.lights[1].width=100;s.lights[1].color={0,0,1};auto two=renderRimLight(*src,*subject,s,4000000000ULL);require(two->pixel(25,48).b>two->pixel(25,48).r&&two->pixel(70,48).r>two->pixel(70,48).b,"independent colored lights");s.count=1;
    auto fineMask=mask(96,96,[](int x,int y){return std::uint8_t(x==72&&y>=24&&y<72?150:x>=24&&x<72&&y>=20&&y<76?255:0);});
    auto hair=image(96,96,[](int x,int y){return x==72&&y>=24&&y<72?Pixel{160,160,160,255}:Pixel{80,80,80,255};});auto litHair=renderRimLight(*hair,*fineMask,s,4000000000ULL);require(litHair->pixel(72,48).r>hair->pixel(72,48).r,"fine strand catches light");
    auto busy=image(96,96,[](int x,int y){const auto v=std::uint8_t(x>=72?((x+y)%2?135:25):80);return Pixel{v,v,v,255};});auto litBusy=renderRimLight(*busy,*subject,s,4000000000ULL);int backgroundChange=0;for(int y=25;y<70;++y)for(int x=74;x<80;++x)backgroundChange+=int(litBusy->pixel(x,y).r)-busy->pixel(x,y).r;require(backgroundChange==0,"busy background is not mistaken for strands");
    auto busyHair=image(96,96,[](int x,int y){const auto v=std::uint8_t(x==72&&y>=24&&y<72?200:x>=72?((x+y)%2?135:25):80);return Pixel{v,v,v,255};});auto litBusyHair=renderRimLight(*busyHair,*fineMask,s,4000000000ULL);require(litBusyHair->pixel(72,48).r>busyHair->pixel(72,48).r,"covered strand catches light against busy background");
    auto transparent=image(96,96,[](int x,int){return x<48?Pixel{30,40,50,100}:Pixel{};});auto alpha=renderRimLight(*transparent,*subject,s,4000000000ULL);for(int y=0;y<96;++y)for(int x=0;x<96;++x){auto p=alpha->pixel(x,y);require(p.a==transparent->pixel(x,y).a&&p.r<=p.a&&p.g<=p.a&&p.b<=p.a,"rim preserves premultiplied transparency");}
    s.lights[0].angle=180;auto left=renderRimLight(*src,*subject,s,4000000000ULL);require(left->pixel(25,48).r>left->pixel(70,48).r,"opposite light direction");
    s.lights[0].strength=0;require(renderRimLight(*src,*subject,s,4000000000ULL)->rgba()==src->rgba(),"rim identity");
    s.lights[0].strength=100;fails([&]{renderRimLight(*src,*subject,s,1);},"rim memory budget");fails([&]{renderRimLight(*src,*subject,s,4000000000ULL,[]{return true;});},"rim cancellation");
    auto bad=*subject;bad.pixels.pop_back();fails([&]{renderRimLight(*src,bad,s,4000000000ULL);},"rim malformed mask");
    auto job=request(Kind::RimLight,src);job.settings.rimLight=s;job.subjectMask=subject;job.selection=SourceSelection{mask(96,96,[](int x,int){return std::uint8_t(x<48?255:0);})};
    auto applied=apply(job);job.preview=true;auto draft=apply(job);require(applied.raster->rgba()==draft.raster->rgba(),"rim preview matches apply");
    for(int y=0;y<96;++y)for(int x=48;x<96;++x)require(applied.raster->pixel(x,y)==src->pixel(x,y),"rim respects selection");
    job.subjectMask.reset();fails([&]{apply(job);},"rim requires subject mask");
}
void testVolumetricLight(){
    const std::uint64_t budget=4000000000ULL;
    VolumetricLightSettings raw;raw.center=Point{std::nan(""),3};raw.haze=400;raw.intensity=-5;raw.color={2,-1,std::nan("")};
    const auto normal=raw.normalized();require(!normal.center&&normal.haze==100&&normal.intensity==0&&normal.color==std::array<double,3>{1,0,1},"volumetric normalization");
    VolumetricLightSettings none;none.haze=0;none.intensity=0;require(none.isIdentity()&&!VolumetricLightSettings{}.isIdentity(),"volumetric identity rule");
    auto gray=image(64,48,[](int,int){return Pixel{90,90,90,255};});
    const VolumetricLightInputs empty;
    require(renderVolumetricLight(*gray,empty,{32,8},none,budget)->rgba()==gray->rgba(),"volumetric identity leaves pixels");
    // A wide bright area wins over a smaller, hotter patch.
    auto scene=image(128,96,[](int x,int y){if(x>=8&&x<56&&y>=8&&y<40)return Pixel{220,220,220,255};if(x>=100&&x<108&&y>=70&&y<78)return Pixel{255,255,255,255};return Pixel{20,20,20,255};});
    const auto start=volumetricBrightestPoint(*scene);require(start.x>=8&&start.x<56&&start.y>=8&&start.y<40,"light starts in the largest bright area");
    require(volumetricBrightestPoint(*image(10,10,[](int,int){return Pixel{0,0,0,255};})).x==5,"black image starts at its center");
    // A bar of subject between the light and the lower half casts a shadow through the beams.
    VolumetricLightSettings beams;beams.haze=0;beams.intensity=100;beams.length=100;beams.size=10;
    VolumetricLightInputs bar;bar.subject=mask(96,96,[](int x,int y){return std::uint8_t(x>=20&&x<44&&y>=44&&y<52?255:0);});
    auto dark=image(96,96,[](int,int){return Pixel{40,40,40,255};});
    auto lit=renderVolumetricLight(*dark,bar,{48,20},beams,budget),open=renderVolumetricLight(*dark,empty,{48,20},beams,budget);
    require(lit->pixel(28,80).r<open->pixel(28,80).r&&lit->pixel(68,80).r==open->pixel(68,80).r,"subject casts a shadow in the beams");
    require(open->pixel(48,24).r>open->pixel(48,90).r&&open->pixel(48,24).r>dark->pixel(48,24).r,"beams brightest near the light");
    // Near depth is hazed less than far depth.
    VolumetricLightSettings fog;fog.intensity=0;fog.haze=100;fog.distance=0;
    auto depth=std::make_shared<DepthMap>();depth->width=32;depth->height=32;depth->values.resize(32*32);for(int y=0;y<32;++y)for(int x=0;x<32;++x)depth->values[size_t(y)*32+x]=x<16?1.f:0.f;
    VolumetricLightInputs deep;deep.depth=depth;
    auto colored=image(96,96,[](int,int){return Pixel{20,120,200,255};});auto hazed=renderVolumetricLight(*colored,deep,{48,48},fog,budget);
    auto change=[&](int x,int y){auto a=hazed->pixel(x,y),b=colored->pixel(x,y);return std::abs(a.r-b.r)+std::abs(a.g-b.g)+std::abs(a.b-b.b);};
    require(change(10,48)<change(86,48)&&change(10,48)>0,"near depth is hazed less than far");
    // Composed depth: the model's own map without a subject; held near with Keep Subject Clear, at its own depth without.
    auto farMap=std::make_shared<DepthMap>();farMap->width=48;farMap->height=48;farMap->values.assign(48*48,.1f);
    const auto plain=composedDepth(*farMap,nullptr,96,96,true);require(std::abs(plain[size_t(48)*96+48]-.1f)<1e-4f,"composed depth without subject");
    auto figure=mask(96,96,[](int x,int y){return std::uint8_t(x>=36&&x<60&&y>=24&&y<84?255:0);});
    const auto clear=composedDepth(*farMap,figure.get(),96,96,true),own=composedDepth(*farMap,figure.get(),96,96,false);
    require(clear[size_t(50)*96+48]>=.89f&&own[size_t(50)*96+48]<.3f&&std::abs(clear[size_t(5)*96+5]-.1f)<.02f,"subject depth follows Keep Subject Clear");
    // Equalized depths keep their order and spread out.
    DepthMap bunch{4,1,{.5f,.52f,.51f,.53f}};const auto spread=bunch.equalized(1);
    require(spread.values[0]<spread.values[2]&&spread.values[2]<spread.values[1]&&spread.values[1]<spread.values[3]&&std::abs(spread.values[3]-1)<1e-6f,"equalized keeps order");
    require(bunch.equalized(0).values==bunch.values,"zero depth contrast keeps depth");
    const auto guess=volumetricRamp(50,{});require(std::abs(guess.first-.3f)<1e-6f&&std::abs(guess.second-.8f)<1e-6f,"ramp without depth");
    // Same output every run and for any number of workers.
    VolumetricLightSettings all;all.length=60;all.shafts=70;all.depthContrast=40;
    VolumetricLightInputs full;full.depth=depth;full.subject=figure;full.outline=figure;
    auto once=renderVolumetricLight(*colored,full,{20,10},all,budget,{},nullptr,{},1),again=renderVolumetricLight(*colored,full,{20,10},all,budget,{},nullptr,{},0);
    require(once->rgba()==again->rgba()&&once->rgba()==renderVolumetricLight(*colored,full,{20,10},all,budget)->rgba(),"volumetric deterministic across workers");
    auto clearBack=image(96,96,[](int x,int){return x<48?Pixel{30,40,50,100}:Pixel{};});auto alpha=renderVolumetricLight(*clearBack,full,{20,10},all,budget);
    for(int y=0;y<96;++y)for(int x=0;x<96;++x){auto p=alpha->pixel(x,y);require(p.a==clearBack->pixel(x,y).a&&p.r<=p.a&&p.g<=p.a&&p.b<=p.a,"volumetric preserves premultiplied transparency");}
    fails([&]{renderVolumetricLight(*colored,full,{20,10},all,1);},"volumetric memory budget");
    fails([&]{renderVolumetricLight(*colored,full,{20,10},all,budget,[]{return true;});},"volumetric cancellation");
    auto broken=std::make_shared<GrayRaster>(*figure);broken->pixels.pop_back();VolumetricLightInputs bad;bad.subject=broken;
    fails([&]{renderVolumetricLight(*colored,bad,{20,10},all,budget);},"volumetric malformed mask");
    // The cache reuses each level and gives the same pixels as a fresh render.
    VolumetricLightCache cache;const std::shared_ptr<const void> key=colored;
    auto cached=renderVolumetricLight(*colored,full,{20,10},all,budget,{},&cache,key);require(cached->rgba()==once->rgba(),"cached render matches");
    auto hazier=all;hazier.haze=90;hazier.intensity=70;hazier.color={.5,.7,1};renderVolumetricLight(*colored,full,{20,10},hazier,budget,{},&cache,key);
    require(cache.sceneBuilds==1&&cache.depthBuilds==1&&cache.beamBuilds==1,"haze, intensity and color reuse the cache");
    auto bigger=hazier;bigger.size=60;require(renderVolumetricLight(*colored,full,{20,10},bigger,budget,{},&cache,key)->rgba()==renderVolumetricLight(*colored,full,{20,10},bigger,budget)->rgba(),"rebuilt beams match");
    require(cache.beamBuilds==2&&cache.sceneBuilds==1,"size rebuilds only the beams");
    renderVolumetricLight(*colored,full,{40,10},bigger,budget,{},&cache,key);require(cache.beamBuilds==3,"moving the light rebuilds the beams");
    bigger.depthContrast=0;renderVolumetricLight(*colored,full,{40,10},bigger,budget,{},&cache,key);require(cache.depthBuilds==2&&cache.beamBuilds==3,"depth contrast rebuilds only the depth");
    const std::shared_ptr<const void> other=gray;renderVolumetricLight(*colored,full,{40,10},bigger,budget,{},&cache,other);require(cache.sceneBuilds==2&&cache.depthBuilds==3,"another image empties the cache");
    // Through the filter boundary: preview equals Apply on a small image, and the selection limits changed pixels.
    auto job=request(Kind::VolumetricLight,colored);job.settings.volumetric=all;job.settings.volumetric.center=Point{30,30};job.volumetric=std::make_shared<VolumetricLightInputs>(full);
    job.selection=SourceSelection{mask(96,96,[](int x,int){return std::uint8_t(x<48?255:0);})};
    auto applied=apply(job);job.preview=true;job.previewMaxEdge=1024;job.volumetricCache=std::make_shared<VolumetricLightCache>();auto draft=apply(job);
    require(applied.changed&&applied.raster->rgba()==draft.raster->rgba(),"volumetric preview matches apply");
    for(int y=0;y<96;++y)for(int x=48;x<96;++x)require(applied.raster->pixel(x,y)==colored->pixel(x,y),"volumetric respects selection");
    job.previewMaxEdge=48;auto reduced=apply(job);require(reduced.raster->width==48&&reduced.previewScale==.5,"volumetric reduced preview");
    job.volumetric.reset();fails([&]{apply(job);},"volumetric requires prepared inputs");
    require(!supportsHdr(Kind::VolumetricLight),"volumetric is SDR only");
}
void testMotionWorkingTail(){
    // A destructive Motion Blur must pad its working area past its kernel reach (about 0.87 * distance),
    // or the tail is cut at the padding edge while the layer is away from the canvas edges.
    auto q=request(Kind::MotionBlur,image(40,20,[](int,int){return Pixel{255,255,255,255};}));
    q.settings.distance=120;q.settings.angle=0;q.canvasWidth=400;q.canvasHeight=200;q.preview=true;
    const auto result=apply(q);const auto& raster=*result.raster;
    for(int y=0;y<raster.height;++y)require(raster.pixel(0,y).a<=2&&raster.pixel(raster.width-1,y).a<=2,"motion blur tail is cut at the working-area edge");
}
void testSettings(){
    LensEffectSettings lens;lens.threshold=std::numeric_limits<double>::quiet_NaN();lens.starPoints=7;lens.prismCopies=12;lens.bokehRadius=-1;
    auto normalizedLens=lens.normalized();require(normalizedLens.threshold==90&&normalizedLens.starPoints==6&&normalizedLens.prismCopies==8&&normalizedLens.bokehRadius==.5,"lens effect settings normalization");
    lens.effect=LensEffect::Prism;lens.prismAmount=0;require(lens.isIdentity(),"zero prism amount is identity");
    lens.effect=LensEffect::Bokeh;require(!lens.isIdentity(),"bokeh remains active");
    Settings s;s.radius=std::numeric_limits<double>::quiet_NaN();s.angle=200;s.distance=-2;s.amount=std::numeric_limits<double>::infinity();s.distortion=-120;
    auto n=s.normalized();require(n.radius==1&&n.angle==90&&n.distance==1&&n.amount==10&&n.distortion==-100,"source settings normalization");
    s.radius=300;s.amount=-4;s.distance=3000;n=s.normalized();require(n.radius==250&&n.amount==.1&&n.distance==2000,"source setting limits");
    s.radius=3;s.distance=16;require(blurMargin(Kind::GaussianBlur,s)==11&&blurMargin(Kind::MotionBlur,s)==18,"source blur margins");
}
void testSharpen(){
    auto source=image(40,20,[](int x,int){auto v=uint8_t(x<20?80:160);return Pixel{v,v,v,255};});
    auto q=request(Kind::Sharpen,source);q.settings.sharpenRadius=2;q.settings.sharpenAmount=100;
    auto result=apply(q);require(result.changed,"sharpen changes edge");
    require(result.raster->pixel(19,10).r<80&&result.raster->pixel(20,10).r>160,"sharpen increases edge contrast");
    require(result.raster->pixel(2,10)==source->pixel(2,10),"sharpen retains flat area");
    q.settings.sharpenAmount=0;require(!apply(q).changed,"zero sharpen is identity");
    q.settings.sharpenAmount=100;q.selection=SourceSelection{mask(40,20,[](int x,int){return uint8_t(x<20?255:0);})};
    result=apply(q);require(result.raster->pixel(20,10)==source->pixel(20,10),"sharpen respects selection");
    q.limits.cancelled=[] {return true;};fails([&]{apply(q);},"sharpen cancellation ignored");
    int checks=0;q.limits.cancelled=[&]{return ++checks>20;};fails([&]{apply(q);},"sharpen mid-render cancellation ignored");
    q.limits.cancelled={};q.limits.maxWorkingBytes=1;fails([&]{apply(q);},"sharpen budget ignored");
    auto transparent=image(40,20,[](int x,int){return x<20?Pixel{40,20,10,128}:Pixel{};});
    q=request(Kind::Sharpen,transparent);result=apply(q);
    for(int x=0;x<40;++x){auto p=result.raster->pixel(x,10);require(p.a==transparent->pixel(x,10).a&&p.r<=p.a&&p.g<=p.a&&p.b<=p.a,"sharpen preserves alpha and premultiplication");}
    auto deep=makeDeep(40,20,DeepImage::Format::Unorm16);
    for(int y=0;y<20;++y)for(int x=0;x<40;++x){float v=x<20?.3f:.6f;deep->setPixel(x,y,{v,v,v,1});}
    q=request(Kind::Sharpen,rasterFromDeep(*deep));q.deepSource=deep;q.settings.sharpenRadius=2;
    auto deepResult=apply(q);require(deepResult.deep&&deepResult.deep->pixel(19,10)[0]<.3f&&deepResult.deep->pixel(20,10)[0]>.6f,"sharpen preserves and processes 16-bit pixels");
    auto hdr=makeDeep(40,20,DeepImage::Format::HalfFloat);
    for(int y=0;y<20;++y)for(int x=0;x<40;++x){float v=x<20?-1.f:2.f;hdr->setPixel(x,y,{v,v,v,1});}
    q=request(Kind::Sharpen,rasterFromDeep(*hdr));q.deepSource=hdr;q.settings.sharpenRadius=2;
    deepResult=apply(q);require(deepResult.deep&&deepResult.deep->pixel(19,10)[0]<-1.f&&deepResult.deep->pixel(20,10)[0]>2.f,"sharpen retains HDR range");
}
// Grain on brightness (`grain`) and on color alone (`speckle`, brightness kept), from a fixed generator.
std::shared_ptr<const Raster> speckled(int w,int h,int grain,int speckle,bool edge=false){
    std::uint32_t state=0x9E3779B9u;
    auto next=[&state](int span){state=state*1664525u+1013904223u;return span?int((state>>16)%std::uint32_t(2*span+1))-span:0;};
    return image(w,h,[&](int x,int){
        const int base=(edge?(x<w/2?70:190):128)+next(grain);
        const int red=next(speckle),blue=next(speckle);
        const int green=int(std::lround(-(.2126*red+.0722*blue)/.7152));
        return Pixel{std::uint8_t(base+red),std::uint8_t(base+green),std::uint8_t(base+blue),255};
    });
}
double luma(const Pixel& p){return .2126*p.r+.7152*p.g+.0722*p.b;}
double spread(const Raster& r,int left,int right,const std::function<double(const Pixel&)>& value){
    double sum=0,square=0;int n=0;
    for(int y=0;y<r.height;++y)for(int x=left;x<right;++x){const double v=value(r.pixel(x,y));sum+=v;square+=v*v;++n;}
    return std::sqrt(std::max(0.,square/n-(sum/n)*(sum/n)));
}
double level(const Raster& r,int x){double sum=0;for(int y=0;y<r.height;++y)sum+=r.pixel(x,y).g;return sum/r.height;}
void testReduceNoise(){
    const Settings defaults;
    require(defaults.reduceNoiseStrength==50&&defaults.reduceNoiseDetail==50&&defaults.reduceNoiseColor==50,"reduce noise defaults");
    Settings bad;bad.reduceNoiseStrength=-3;bad.reduceNoiseDetail=400;bad.reduceNoiseColor=std::nan("");
    const auto fixed=bad.normalized();require(fixed.reduceNoiseStrength==0&&fixed.reduceNoiseDetail==100&&fixed.reduceNoiseColor==50,"reduce noise ranges");
    require(!supportsHdr(Kind::ReduceNoise),"reduce noise is SDR only");

    // Taller than one parallel band.
    const auto flat=speckled(96,160,24,0);
    auto job=request(Kind::ReduceNoise,flat);job.settings.reduceNoiseColor=0;
    auto at=[&](double strength,double detail){job.settings.reduceNoiseStrength=strength;job.settings.reduceNoiseDetail=detail;return apply(job).raster;};
    const double before=spread(*flat,0,96,luma);
    const double light=spread(*at(20,50),0,96,luma),strong=spread(*at(100,50),0,96,luma);
    require(light<before&&strong<light&&strong<before*.35,"strength smooths luminance grain");
    require(spread(*at(60,100),0,96,luma)>spread(*at(60,0),0,96,luma)*1.1,"preserve details keeps more texture");
    require(at(100,50)->rgba()==at(100,50)->rgba(),"reduce noise is deterministic across bands");

    const auto step=speckled(96,96,24,0,true);
    job.source=step;job.transform={0,0,96,96};
    const auto stepped=at(100,50);
    require(level(*stepped,48)-level(*stepped,47)>100,"a strong edge stays a step");
    require(spread(*stepped,0,44,luma)<spread(*step,0,44,luma)*.35,"grain beside the edge is smoothed");
    require(spread(*at(100,100),48,96,luma)<spread(*step,48,96,luma),"extreme settings still smooth");

    const auto colored=speckled(96,96,0,30);
    auto red=[](const Pixel& p){return p.r-luma(p);};
    auto blue=[](const Pixel& p){return p.b-luma(p);};
    job=request(Kind::ReduceNoise,colored);job.settings.reduceNoiseStrength=0;job.settings.reduceNoiseColor=100;
    const auto calm=apply(job).raster;
    require(spread(*calm,0,96,red)<spread(*colored,0,96,red)*.35&&spread(*calm,0,96,blue)<spread(*colored,0,96,blue)*.35,"color noise removes hue speckle");
    for(int y=0;y<96;++y)for(int x=0;x<96;++x)require(std::abs(luma(calm->pixel(x,y))-luma(colored->pixel(x,y)))<=1.5,"color noise keeps brightness");

    // Saturated colors against black and white: smoothed color must fit each pixel's brightness.
    for(const auto& [left,right]:{std::pair{Pixel{0,0,0,255},Pixel{255,0,0,255}},std::pair{Pixel{255,255,255,255},Pixel{255,0,0,255}},
                                  std::pair{Pixel{0,0,0,255},Pixel{0,0,255,255}},std::pair{Pixel{0,0,0,255},Pixel{255,255,0,255}}}){
        const auto edge=image(96,32,[left,right](int x,int){return x<48?left:right;});
        job.source=edge;job.transform={0,0,96,32};
        const auto kept=apply(job).raster;
        for(int x=0;x<96;++x)require(std::abs(luma(kept->pixel(x,16))-luma(edge->pixel(x,16)))<=1.5,"color noise keeps brightness at saturated edges");
    }

    // A clean fine texture cut into discs: the clear surroundings must not count as noise.
    auto inDisc=[](int x,int y){const int dx=x%28-14,dy=y%28-14;return dx*dx+dy*dy<=144;};
    const auto cut=image(196,196,[inDisc](int x,int y){if(!inDisc(x,y))return Pixel{};const auto v=std::uint8_t(std::lround(170+5*std::sin(x*1.1)*std::sin(y*.9)));return Pixel{v,v,v,255};});
    job=request(Kind::ReduceNoise,cut);job.settings.reduceNoiseColor=0;
    const auto cutResult=apply(job).raster;
    double moved=0;int interior=0;
    for(int y=0;y<196;++y)for(int x=0;x<196;++x){
        const int dx=x%28-14,dy=y%28-14;
        if(dx*dx+dy*dy>64)continue;
        moved+=std::abs(luma(cutResult->pixel(x,y))-luma(cut->pixel(x,y)));++interior;
    }
    require(moved/interior<.3,"transparent edges are not measured as noise");

    auto clear=image(96,96,[](int x,int y){const int v=40+((x*37+y*11)%50);return x<48?Pixel{std::uint8_t(v),std::uint8_t(v/2),std::uint8_t(v),std::uint8_t(100+(y%3)*40)}:Pixel{};});
    job=request(Kind::ReduceNoise,clear);job.settings.reduceNoiseStrength=100;job.settings.reduceNoiseColor=100;
    const auto translucent=apply(job).raster;
    for(int y=0;y<96;++y)for(int x=0;x<96;++x){
        const auto p=translucent->pixel(x,y);require(p.a==clear->pixel(x,y).a&&p.r<=p.a&&p.g<=p.a&&p.b<=p.a,"reduce noise keeps alpha and premultiplication");
        if(!p.a)require(p==Pixel{},"clear pixels stay clear");
    }

    const auto both=speckled(96,96,20,20);
    job=request(Kind::ReduceNoise,both);
    const auto whole=apply(job).raster;
    job.selection=SourceSelection{mask(96,96,[](int x,int){return std::uint8_t(x<48?255:0);})};
    const auto limited=apply(job).raster;
    for(int y=0;y<96;++y)for(int x=0;x<96;++x)require(limited->pixel(x,y)==(x<48?whole:both)->pixel(x,y),"selection confines reduce noise");
    job.preview=true;require(apply(job).raster->rgba()==limited->rgba(),"preview matches apply at full resolution");
    job.preview=false;job.selection.reset();

    job.settings.reduceNoiseStrength=0;job.settings.reduceNoiseColor=0;
    auto identity=apply(job);require(!identity.changed&&identity.raster==both,"zero strength and color are identity");
    job.settings={};job.settings.reduceNoiseStrength=0;require(apply(job).changed,"color noise alone changes pixels");
    job.settings={};job.settings.reduceNoiseColor=0;require(apply(job).changed,"strength alone changes pixels");
    job.settings={};
    for(double value:{0.,100.})for(double detail:{0.,100.}){job.settings.reduceNoiseStrength=100-value;job.settings.reduceNoiseColor=value;job.settings.reduceNoiseDetail=detail;require(bool(apply(job).raster),"reduce noise extremes");}
    const auto tiny=image(1,1,[](int,int){return Pixel{10,20,30,255};});
    require(apply(request(Kind::ReduceNoise,tiny)).raster->pixel(0,0).a==255,"reduce noise accepts a single pixel");

    job.settings={};job.limits.maxWorkingBytes=1;fails([&]{apply(job);},"reduce noise budget ignored");
    job.limits={};

    auto deep=makeDeep(40,20,DeepImage::Format::Unorm16);
    for(int y=0;y<20;++y)for(int x=0;x<40;++x){float v=x<20?.3f:.6f;deep->setPixel(x,y,{v,v,v,1});}
    auto deepJob=request(Kind::ReduceNoise,rasterFromDeep(*deep));deepJob.deepSource=deep;
    fails([&]{apply(deepJob);},"16-bit reduce noise must require conversion");
    deepJob.preview=true;require(!apply(deepJob).deep,"16-bit preview must not claim 16-bit precision");
    fails([&]{runDeepPixels(Kind::ReduceNoise,*deep,Settings{},1,0);},"deep kernel path must refuse reduce noise");
    auto hdr=makeDeep(40,20,DeepImage::Format::HalfFloat);
    fails([&]{runDeepPixels(Kind::ReduceNoise,*hdr,Settings{},1,0);},"HDR reduce noise must be refused");
}
void testLensEffects(){
    auto detail=image(128,64,[](int x,int){const uint8_t v=x%2?40:100;return Pixel{v,v,v,255};});
    auto previewJob=request(Kind::LensEffects,detail);previewJob.preview=true;previewJob.previewMaxEdge=32;
    auto preview=apply(previewJob);require(preview.raster->width==128&&preview.raster->height==64,"lens preview must retain source resolution");
    require(preview.raster->pixel(10,10).r!=preview.raster->pixel(11,10).r,"lens preview lost fine image detail");
    auto coverage=mask(128,64,[](int x,int){return uint8_t(x<64?255:0);});previewJob.selection=SourceSelection{coverage};
    auto maskedPreview=apply(previewJob);for(int x=64;x<128;++x)require(maskedPreview.raster->pixel(x,20)==detail->pixel(x,20),"lens preview changed unselected pixels");
    auto source=image(48,32,[](int x,int y){auto v=std::uint8_t(x>=20&&x<25&&y>=12&&y<17?255:10);return Pixel{v,v,v,255};});
    auto lowAlpha=image(64,64,[](int x,int y){return x>=24&&x<40&&y>=24&&y<40?Pixel{4,4,4,4}:Pixel{0,0,0,255};});
    auto opaque=image(64,64,[](int x,int y){return x>=24&&x<40&&y>=24&&y<40?Pixel{255,255,255,255}:Pixel{0,0,0,255};});
    for(auto effect:{LensEffect::AnamorphicFlare,LensEffect::Starburst,LensEffect::Mist,LensEffect::Prism,LensEffect::Bokeh}){
        Settings settings;settings.lens.effect=effect;settings.lens.bokehRadius=6;
        auto lowJob=request(Kind::LensEffects,lowAlpha);lowJob.settings=settings;auto low=apply(lowJob);
        auto opaqueJob=request(Kind::LensEffects,opaque);opaqueJob.settings=settings;auto full=apply(opaqueJob);
        int lowPeak=0,fullPeak=0;
        for(int y=0;y<64;++y)for(int x=0;x<64;++x)if(x<24||x>=40||y<24||y>=40){lowPeak=std::max(lowPeak,int(low.raster->pixel(x,y).r));fullPeak=std::max(fullPeak,int(full.raster->pixel(x,y).r));}
        require(fullPeak>10&&lowPeak*3<fullPeak*2,"lens spatial light must account for source alpha");
    }
    for(auto effect:{LensEffect::AnamorphicFlare,LensEffect::Starburst,LensEffect::Mist,LensEffect::Prism,LensEffect::Bokeh}){
        Settings s;s.lens.effect=effect;s.lens.bokehRadius=6;
        auto q=request(Kind::LensEffects,source);q.settings=s;
        auto out=apply(q);require(out.changed&&out.transform==q.transform,"lens output and placement");require(out.raster->rgba()!=source->rgba(),"lens mode changes pixels");
        auto selected=mask(48,32,[](int x,int){return std::uint8_t(x<24?255:0);});q.selection=SourceSelection{selected};auto covered=apply(q);
        for(int y=0;y<32;++y)for(int x=24;x<48;++x)require(covered.raster->pixel(x,y)==source->pixel(x,y),"lens preserves unselected pixels");
        auto transparent=image(48,32,[](int x,int){return x<24?Pixel{64,32,16,128}:Pixel{};});q=request(Kind::LensEffects,transparent);q.settings=s;auto alpha=apply(q);
        for(int y=0;y<32;++y)for(int x=0;x<48;++x){auto pixel=alpha.raster->pixel(x,y);require(pixel.a==transparent->pixel(x,y).a&&pixel.r<=pixel.a&&pixel.g<=pixel.a&&pixel.b<=pixel.a,"lens retains premultiplied alpha");}
        q.limits.cancelled=[] {return true;};fails([&]{apply(q);},"lens cancellation ignored");q.limits.cancelled={};q.limits.maxWorkingBytes=1;fails([&]{apply(q);},"lens budget ignored");
    }
    for(auto shape:{BokehShape::Round,BokehShape::Hexagon,BokehShape::Oval,BokehShape::CatsEye}){
        auto q=request(Kind::LensEffects,source);q.settings.lens.effect=LensEffect::Bokeh;q.settings.lens.bokehShape=shape;q.settings.lens.bokehRadius=6;q.settings.lens.bokehRing=100;q.settings.lens.bokehBrightness=100;require(apply(q).raster->pixel(22,14).a==255,"bokeh shape maximum output");
    }
    auto deep=makeDeep(48,32,DeepImage::Format::Unorm16);for(int y=0;y<32;++y)for(int x=0;x<48;++x)deep->setPixel(x,y,{.3f,.2f,.1f,.5f});
    auto deepJob=request(Kind::LensEffects,rasterFromDeep(*deep));deepJob.deepSource=deep;deepJob.settings.lens.effect=LensEffect::Mist;auto deepResult=apply(deepJob);require(deepResult.deep&&deepResult.deep->format==DeepImage::Format::Unorm16&&deepResult.deep->pixel(0,0)[3]==deep->pixel(0,0)[3],"lens retains 16-bit storage and alpha");
    auto extreme=request(Kind::LensEffects,source);extreme.settings.lens.threshold=100;extreme.settings.lens.flareLength=100;require(apply(extreme).changed,"lens maximum threshold");int probes=0;extreme.limits.cancelled=[&]{return ++probes>12;};fails([&]{apply(extreme);},"lens mid-render cancellation ignored");
    Settings prism;prism.lens.effect=LensEffect::Prism;prism.lens.prismCopies=1;prism.lens.prismOffset=25;prism.lens.prismAngle=0;prism.lens.prismAmount=100;
    auto out=runPixels(Kind::LensEffects,*source,prism,1,0);require(out->pixel(34,14).g>200&&out->pixel(10,14).g==10,"prism copies go right");
    prism.lens.prismBothWays=true;out=runPixels(Kind::LensEffects,*source,prism,1,0);require(out->pixel(10,14).g>200,"prism both ways");
    prism.lens.prismAmount=0;auto q=request(Kind::LensEffects,source);q.settings=prism;require(!apply(q).changed,"lens identity has no edit");
}
void testDither(){
    auto white=image(8,8,[](int,int){return Pixel{255,255,255,255};});Settings s;s.ditherLevels=4;s.ditherStyle=0;
    auto result=runPixels(Kind::Dither,*white,s,1,1);require(result->pixel(0,0).r>200&&result->pixel(0,0).a==255,"opaque white dither stays bright");
    auto gray=image(8,8,[](int,int){return Pixel{128,128,128,255};});auto mid=runPixels(Kind::Dither,*gray,s,1,1);require(mid->pixel(0,0).r>0&&mid->pixel(0,0).r!=mid->pixel(1,0).r,"mid gray dither is not a black field");
}
void testMotion(){
    auto dot=image(41,41,[](int x,int y){return x==20&&y==20?Pixel{255,255,255,255}:Pixel{};});Settings s;s.distance=16;
    auto horizontal=runPixels(Kind::MotionBlur,*dot,s,1,0);require(horizontal->pixel(24,20).a>0&&horizontal->pixel(16,20).a>0&&horizontal->pixel(20,24).a==0,"source horizontal motion assertion");
    s.angle=90;auto vertical=runPixels(Kind::MotionBlur,*dot,s,1,0);require(vertical->pixel(20,24).a>0&&vertical->pixel(20,16).a>0&&vertical->pixel(24,20).a==0,"source vertical motion assertion");
    s.angle=45;auto diagonal=runPixels(Kind::MotionBlur,*dot,s,1,0);require(diagonal->pixel(23,17).a>0&&diagonal->pixel(17,23).a>0&&diagonal->pixel(17,17).a==0,"source CCW motion assertion");
    // Measured impulse variance freezes the source distance/sqrt(12) interpretation.
    double mass=0,variance=0;for(int x=0;x<41;++x){double a=horizontal->pixel(x,20).a;mass+=a;variance+=a*(x-20)*(x-20);}variance/=mass;require(std::abs(std::sqrt(variance)-16/std::sqrt(12.))<.3,"motion distance conversion");
}
// Premultiplied: irregular transparent edges, and saturated colors beside black and white.
std::shared_ptr<const Raster> motionTestImage(int w,int h){
    return image(w,h,[w,h](int x,int y){
        const int edge=std::min({x,y,w-1-x,h-1-y});const int alpha=edge<3+(x*7+y*3)%5?(x*37+y*11)%256:255;
        const std::array<std::array<int,3>,4> colors{{{255,0,0},{0,0,0},{255,255,255},{0,255,255}}};const auto& c=colors[std::size_t((x/6+y/5)%4)];
        auto premultiplied=[alpha](int v){return std::uint8_t((v*alpha+127)/255);};
        return Pixel{premultiplied(c[0]),premultiplied(c[1]),premultiplied(c[2]),std::uint8_t(alpha)};});
}
// The kernel as defined by its taps: Gaussian weights along the line, each tap sampled bilinearly.
std::array<double,4> motionReference(const Raster& source,int x,int y,double distance,double angle,LayerSides sides){
    const double sigma=distance/std::sqrt(12.);const int r=std::max(1,int(std::ceil(sigma*3)));
    std::vector<double> weights(std::size_t(2*r+1));double total=0;
    for(int t=-r;t<=r;++t)total+=(weights[std::size_t(t+r)]=std::exp(-double(t*t)/(2*sigma*sigma)));
    const double a=angle*std::numbers::pi/180,dx=std::cos(a),dy=-std::sin(a);
    auto get=[&](int xx,int yy,int c)->double{
        if(xx<0){if(!sides.left)return 0;xx=0;}else if(xx>=source.width){if(!sides.right)return 0;xx=source.width-1;}
        if(yy<0){if(!sides.top)return 0;yy=0;}else if(yy>=source.height){if(!sides.bottom)return 0;yy=source.height-1;}
        const Pixel p=source.pixel(xx,yy);return c==0?p.r:c==1?p.g:c==2?p.b:p.a;};
    std::array<double,4> sum{};
    for(int k=-r;k<=r;++k){const double px=x+k*dx,py=y+k*dy;const int ix=int(std::floor(px)),iy=int(std::floor(py));const double fx=px-ix,fy=py-iy,weight=weights[std::size_t(k+r)]/total;
        for(int c=0;c<4;++c)sum[std::size_t(c)]+=weight*((get(ix,iy,c)*(1-fx)+get(ix+1,iy,c)*fx)*(1-fy)+(get(ix,iy+1,c)*(1-fx)+get(ix+1,iy+1,c)*fx)*fy);}
    return sum;
}
void testMotionMatchesTapReference(){
    // The merged cells, computed row by row in parallel, must reproduce the per-tap kernel within one level.
    auto source=motionTestImage(61,37);
    for(const double angle:{0.,37.,90.,-63.})for(const LayerSides sides:{LayerSides{},LayerSides{true,false,true,false},LayerSides{true,true,true,true}}){
        Settings s;s.distance=11;s.angle=angle;auto out=runPixels(Kind::MotionBlur,*source,s,1,0,nullptr,{},sides);
        for(int y=0;y<source->height;++y)for(int x=0;x<source->width;++x){
            const auto expected=motionReference(*source,x,y,11,angle,sides);const Pixel got=out->pixel(x,y);const std::array<double,4> g{double(got.r),double(got.g),double(got.b),double(got.a)};
            for(std::size_t c=0;c<4;++c)require(std::abs(g[c]-expected[c])<=1.,"motion cells differ from the per-tap reference");}
    }
}
// Set when a GPU comparison found no usable hardware GPU; main reports it as a skip instead of a silent pass.
bool gpuSkipped=false;
void testMotionGpuMatchesCpu(){
    // The GPU rounds the same sums as the CPU kernel. Without a usable GPU it declines and the comparison is skipped.
    auto source=motionTestImage(203,117);const auto rgba=source->rgba();
    for(const double angle:{0.,37.})for(const LayerSides sides:{LayerSides{},LayerSides{true,false,true,false},LayerSides{true,true,true,true}}){
        Settings s;s.distance=40;s.angle=angle;const auto cpu=runPixels(Kind::MotionBlur,*source,s,1,0,nullptr,{},sides)->rgba();
        const auto cells=motionCells(40/std::sqrt(12.),angle);
        const auto gpu=motionBlurGpu(rgba,source->width,source->height,cells,{sides.left,sides.right,sides.top,sides.bottom},{});
        if(!gpu){gpuSkipped=true;return;}
        for(std::size_t i=0;i<cpu.size();++i)require(std::abs(int(cpu[i])-int((*gpu)[i]))<=1,"GPU motion blur differs from the CPU kernel");
        fails([&]{motionBlurGpu(rgba,source->width,source->height,cells,{},[]{return true;});},"GPU motion blur ignored cancellation");
    }
}
std::vector<double> gaussianTaps(double sigma){
    const int r=std::max(1,int(std::ceil(sigma*3)));std::vector<double> taps(std::size_t(2*r+1));double total=0;
    for(int k=-r;k<=r;++k)total+=(taps[std::size_t(k+r)]=std::exp(-double(k*k)/(2*sigma*sigma)));for(auto& tap:taps)tap/=total;return taps;
}
// The Gaussian Blur as defined: a horizontal pass of taps, then a vertical pass, in double precision.
std::vector<std::array<double,4>> gaussianReference(const Raster& source,double sigma,LayerSides sides){
    const auto taps=gaussianTaps(sigma);const int r=int(taps.size()/2),w=source.width,h=source.height;
    auto at=[](int p,int n,bool low,bool high){return p<0?(low?0:-1):p>=n?(high?n-1:-1):p;};
    std::vector<std::array<double,4>> rows(std::size_t(w)*h),out(std::size_t(w)*h);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int k=-r;k<=r;++k){const int xx=at(x+k,w,sides.left,sides.right);if(xx<0)continue;const Pixel p=source.pixel(xx,y);
        const std::array<double,4> v{double(p.r),double(p.g),double(p.b),double(p.a)};for(std::size_t c=0;c<4;++c)rows[std::size_t(y)*w+x][c]+=taps[std::size_t(k+r)]*v[c];}
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int k=-r;k<=r;++k){const int yy=at(y+k,h,sides.top,sides.bottom);if(yy<0)continue;
        for(std::size_t c=0;c<4;++c)out[std::size_t(y)*w+x][c]+=taps[std::size_t(k+r)]*rows[std::size_t(yy)*w+x][c];}
    return out;
}
void testGaussianMatchesReference(){
    // Within one level of the definition, with transparent, partly clamped and clamped edges, over the whole
    // image and over a needed region (adjustment tiles), whose outside stays zero.
    auto source=motionTestImage(61,37);
    for(const LayerSides sides:{LayerSides{},LayerSides{true,false,true,false},LayerSides{true,true,true,true}}){
        const auto expected=gaussianReference(*source,6,sides);
        for(const bool region:{false,true}){
            Settings s;s.radius=6;Limits limits;if(region)limits.needed=Limits::Rect{9,4,47,30};
            const auto out=runPixels(Kind::GaussianBlur,*source,s,1,0,nullptr,limits,sides);
            for(int y=0;y<source->height;++y)for(int x=0;x<source->width;++x){const Pixel got=out->pixel(x,y);const std::array<double,4> g{double(got.r),double(got.g),double(got.b),double(got.a)};
                const bool kept=!region||(x>=9&&x<47&&y>=4&&y<30);
                for(std::size_t c=0;c<4;++c)require(kept?std::abs(g[c]-expected[std::size_t(y)*source->width+x][c])<=1.:g[c]==0,"gaussian blur differs from its definition");}
        }
    }
}
// The same definition as gaussianReference, on stored 16-bit deep samples, in double precision.
std::vector<std::array<double,4>> gaussianDeepReference(const DeepImage& source,double sigma,LayerSides sides){
    const auto taps=gaussianTaps(sigma);const int r=int(taps.size()/2),w=source.width,h=source.height;
    auto at=[](int p,int n,bool low,bool high){return p<0?(low?0:-1):p>=n?(high?n-1:-1):p;};
    std::vector<std::array<double,4>> rows(std::size_t(w)*h),out(std::size_t(w)*h);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int k=-r;k<=r;++k){const int xx=at(x+k,w,sides.left,sides.right);if(xx<0)continue;const auto p=source.pixel(xx,y);
        for(std::size_t c=0;c<4;++c)rows[std::size_t(y)*w+x][c]+=taps[std::size_t(k+r)]*double(p[c]);}
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)for(int k=-r;k<=r;++k){const int yy=at(y+k,h,sides.top,sides.bottom);if(yy<0)continue;
        for(std::size_t c=0;c<4;++c)out[std::size_t(y)*w+x][c]+=taps[std::size_t(k+r)]*rows[std::size_t(yy)*w+x][c];}
    return out;
}
void testGaussianDeepMatchesReference(){
    // The 16-bit path sums in float; its output must stay within two 16-bit levels of the double-precision definition.
    auto deep=makeDeep(61,37,DeepImage::Format::Unorm16);
    for(int y=0;y<37;++y)for(int x=0;x<61;++x){std::array<float,4> v{};for(int c=0;c<4;++c)v[c]=float((x*131+y*71+c*977)%65536)/65535.f;deep->setPixel(x,y,v);}
    const LayerSides sides{true,true,true,true};
    const auto expected=gaussianDeepReference(*deep,6,sides);
    auto q=request(Kind::GaussianBlur,rasterFromDeep(*deep));q.deepSource=deep;q.settings.radius=6;
    q.canvasWidth=61;q.canvasHeight=37;q.transform={0,0,61,37};
    const auto result=apply(q);require(result.deep&&result.deep->format==DeepImage::Format::Unorm16,"deep gaussian keeps 16-bit storage");
    for(int y=0;y<37;++y)for(int x=0;x<61;++x){const auto got=result.deep->pixel(x,y);
        for(std::size_t c=0;c<4;++c)require(std::abs(double(got[c])*65535-expected[std::size_t(y)*61+x][c]*65535)<=2.,"deep gaussian differs from its definition");}
}
void testGaussianGpuMatchesCpu(){
    // The GPU rounds the same sums as the CPU kernel. Without a usable GPU it declines and the CPU kernel runs.
    auto source=motionTestImage(203,117);const auto rgba=source->rgba();
    const auto taps=gaussianTaps(20);std::vector<float> weights(taps.size());std::transform(taps.begin(),taps.end(),weights.begin(),[](double tap){return float(tap);});
    for(const LayerSides sides:{LayerSides{},LayerSides{true,false,true,false},LayerSides{true,true,true,true}})for(const bool region:{false,true}){
        Settings s;s.radius=20;Limits limits;if(region)limits.needed=Limits::Rect{31,17,150,96};
        const auto cpu=runPixels(Kind::GaussianBlur,*source,s,1,0,nullptr,limits,sides)->rgba();
        const BlurRegion kept=region?BlurRegion{31,17,150,96}:BlurRegion{0,0,source->width,source->height};
        const auto gpu=gaussianBlurGpu(rgba,source->width,source->height,weights,kept,{sides.left,sides.right,sides.top,sides.bottom},{});
        if(!gpu){gpuSkipped=true;return;}
        for(std::size_t i=0;i<cpu.size();++i)require(std::abs(int(cpu[i])-int((*gpu)[i]))<=1,"GPU gaussian blur differs from the CPU kernel");
        fails([&]{gaussianBlurGpu(rgba,source->width,source->height,weights,kept,{},[]{return true;});},"GPU gaussian blur ignored cancellation");
    }
}
void testMotionCancelsInsideRows(){
    // The cancellation check also runs inside the parallel row workers; its error must reach the caller.
    auto source=image(97,41,[](int,int){return Pixel{255,255,255,255};});
    Settings s;s.distance=9;s.angle=0;
    auto calls=std::make_shared<std::atomic_int>(0);
    Limits limits;limits.cancelled=[calls]{return calls->fetch_add(1)>=20;};
    fails([&]{runPixels(Kind::MotionBlur,*source,s,1,0,nullptr,limits);},"motion did not stop when cancelled inside the row workers");
}
void testMotionRetainedMargin(){
    // The preview keeps the largest margin seen so far (distance + 2, up to 2002 for distance 2000); it must not be rejected.
    auto q=request(Kind::MotionBlur,image(40,20,[](int,int){return Pixel{255,255,255,255};}));
    q.transform={0,0,40,20};q.canvasWidth=40;q.canvasHeight=20;
    q.settings.distance=1500;q.settings.angle=0;q.preview=true;
    q.retainedBlurMargin=blurMargin(Kind::MotionBlur,q.settings);
    apply(q);
}
void testProgressive(){
    auto stripes=image(96,96,[](int x,int){const auto v=std::uint8_t((x/2)%2?255:0);return Pixel{v,v,v,255};});
    Settings s;s.progressiveTo=5;s.progressiveStart=Point{48,16};s.progressiveEnd=Point{48,80};
    auto contrast=[](const Raster& r,int y){return std::abs(int(r.pixel(48,y).r)-int(r.pixel(50,y).r));};
    auto linear=runPixels(Kind::ProgressiveBlur,*stripes,s,1,0);
    require(contrast(*linear,10)>200&&contrast(*linear,85)<60,"linear progressive blur transition");
    s.progressiveTo=20.1;s.progressiveEnd=Point{48,48};
    auto beyond=runPixels(Kind::ProgressiveBlur,*stripes,s,1,0);
    require(contrast(*beyond,10)>200&&contrast(*beyond,80)<30,"non-integer To blurs pixels past the guide end");
    auto scaled=runPixels(Kind::ProgressiveBlur,*stripes,s,.25,0);
    require(contrast(*scaled,10)>200&&contrast(*scaled,80)<40,"scaled progressive amount still covers the strongest end");
    auto wide=image(160,160,[](int x,int){const auto v=std::uint8_t((x/8)%2?255:0);return Pixel{v,v,v,255};});
    auto fractional=request(Kind::ProgressiveBlur,wide);fractional.settings.progressiveTo=20.1;fractional.settings.progressiveStart=fractional.transform.fromUnit({.5,.1});fractional.settings.progressiveEnd=fractional.transform.fromUnit({.5,.5});
    fractional.preview=true;fractional.previewMaxEdge=80;
    auto reduced=apply(fractional);
    require(reduced.previewScale<1&&reduced.raster->width<160,"reduced progressive preview downsamples");
    auto rowRange=[&](double oy){const int w=reduced.raster->width,h=reduced.raster->height,bw=reduced.sourceBounds.width,bh=reduced.sourceBounds.height;const int y=std::clamp(int(std::floor((oy+.5-reduced.sourceBounds.y)*h/bh)),0,h-1);const int x0=std::clamp(int(std::ceil((0.5-reduced.sourceBounds.x)*w/bw)),0,w-1);const int x1=std::clamp(int(std::floor((159.5-reduced.sourceBounds.x)*w/bw)),x0,w-1);int lo=255,hi=0;for(int x=x0;x<=x1;++x){const int r=reduced.raster->pixel(x,y).r;lo=std::min(lo,r);hi=std::max(hi,r);}return hi-lo;};
    require(rowRange(16)>200&&rowRange(140)<120,"reduced preview keeps strongest blur past the guide end");
    s.progressiveTo=5;s.progressiveEnd=Point{48,80};
    s.progressiveInverted=true;auto inverted=runPixels(Kind::ProgressiveBlur,*stripes,s,1,0);
    require(contrast(*inverted,10)<60&&contrast(*inverted,85)>200,"progressive inversion");
    s.progressiveInverted=false;s.progressiveRadial=true;s.progressiveStart=Point{48,48};s.progressiveEnd=Point{72,48};
    auto radial=runPixels(Kind::ProgressiveBlur,*stripes,s,1,0);
    require(contrast(*radial,48)>200&&contrast(*radial,10)<60,"radial progressive blur transition");
    auto selection=mask(96,96,[](int,int y){return std::uint8_t(y<48?0:255);});
    auto selected=runPixels(Kind::ProgressiveBlur,*stripes,s,1,0,selection.get());
    require(selected->pixel(48,10)==stripes->pixel(48,10)&&selected->pixel(48,85)==radial->pixel(48,85),"progressive selection coverage");
    auto q=request(Kind::ProgressiveBlur,stripes);q.settings=s;q.settings.progressiveTo=0;q.settings.progressiveFrom=0;
    require(!apply(q).changed,"zero progressive blur is identity");
    q.settings.progressiveTo=5;q.settings.progressiveStart=Point{58,68};q.settings.progressiveEnd=Point{82,68};
    auto result=apply(q);require(result.changed&&result.sourceBounds.width>96&&result.sourceBounds.height>96,"progressive blur grows bounds");
    auto canvas=request(Kind::ProgressiveBlur,image(48,32,[](int,int){return Pixel{40,80,120,255};}));
    canvas.settings.progressiveTo=8;canvas.canvasWidth=48;canvas.canvasHeight=32;canvas.transform={0,0,48,32};
    auto clamped=apply(canvas);
    require(clamped.sourceBounds==PixelRect{0,0,48,32}&&clamped.raster->pixel(0,0).a==255&&clamped.raster->pixel(47,31).a==255,"canvas-filling layer keeps edge pixels without padding");
    auto leftEdge=request(Kind::ProgressiveBlur,image(32,24,[](int,int){return Pixel{40,80,120,255};}));
    leftEdge.settings.progressiveTo=8;leftEdge.canvasWidth=64;leftEdge.canvasHeight=48;leftEdge.transform={0,12,32,24};
    auto sided=apply(leftEdge);
    require(canvasTouchingSides(leftEdge.transform,32,24,64,48).left&&sided.sourceBounds.x==0&&sided.sourceBounds.width>32,"only the canvas-touching side stays unpadded");
    require(sided.raster->pixel(0,0).a==255,"left canvas edge stays opaque");
    auto translated=q;translated.transform={40,70,96,96,37,true,false};
    const auto start=translated.transform.fromUnit({.5,.5}),end=translated.transform.fromUnit({.75,.5});
    translated.settings.progressiveStart=start;translated.settings.progressiveEnd=end;
    auto identity=q;identity.transform={0,0,96,96};identity.settings.progressiveStart=Point{48,48};identity.settings.progressiveEnd=Point{72,48};
    require(apply(translated).raster->rgba()==apply(identity).raster->rgba(),"rotated flipped progressive mapping retains layer-space transition");
    q.deepSource=makeDeep(96,96,DeepImage::Format::Unorm16);auto mutableDeep=std::const_pointer_cast<DeepImage>(q.deepSource);
    for(int y=0;y<96;++y)for(int x=0;x<96;++x)mutableDeep->setPixel(x,y,{.1234f,.1234f,.1234f,1});
    result=apply(q);require(result.deep&&result.deep->format==DeepImage::Format::Unorm16,"progressive blur retains 16-bit source");
    int polls=0;q.limits.cancelled=[&]{return ++polls>12;};fails([&]{apply(q);},"progressive blur cancellation");
}
void testNoise(){
    auto gray=image(32,8,[](int x,int){return x<16?Pixel{128,128,128,255}:Pixel{};});Settings s;s.amount=10;auto color=runPixels(Kind::AddNoise,*gray,s,1,7),again=runPixels(Kind::AddNoise,*gray,s,1,7);require(color->rgba()==again->rgba(),"source stable seed");
    std::set<int> values;bool different=false;for(int y=0;y<8;++y)for(int x=0;x<32;++x){auto p=color->pixel(x,y);if(x<16){require(p.a==255&&p.r>=112&&p.r<=144,"source uniform range and alpha");values.insert(p.r);different|=p.r!=p.g;}else require(p==Pixel{},"source transparent noise");}require(values.size()>5&&different,"source color noise channels");
    s.gaussian=s.monochromatic=true;auto mono=runPixels(Kind::AddNoise,*gray,s,1,7);for(int y=0;y<8;++y)for(int x=0;x<16;++x){auto p=mono->pixel(x,y);require(p.r==p.g&&p.g==p.b&&p.a==255,"source monochrome Gaussian noise");}
    auto original=gray->rgba();graphics::addNoise(view(original,32,8),10,true,true,7);require(original==mono->rgba(),"noise equals upstream C bytes");
    require(runPixels(Kind::AddNoise,*gray,s,1,8)->rgba()!=mono->rgba(),"different seed changes pattern");
}
void testDeepBlur(){
    auto deep=makeDeep(32,16,DeepImage::Format::Unorm16);
    for(int y=0;y<16;++y)for(int x=0;x<32;++x){auto p=deep->at(x,y);p[0]=uint16_t(x<16?10001:10031);p[1]=20003;p[2]=30007;p[3]=65535;}
    auto original=deep->samples;
    for(auto kind:{Kind::GaussianBlur,Kind::MotionBlur}){
        auto q=request(kind,rasterFromDeep(*deep));q.deepSource=deep;q.settings.radius=2;q.settings.distance=8;
        q.canvasWidth=32;q.canvasHeight=16;q.transform={0,0,32,16};
        auto result=apply(q);require(result.changed&&result.deep&&result.deep->format==DeepImage::Format::Unorm16,"blur retains 16-bit pixels");
        const auto value=result.deep->at(16,8)[0];require(value>10001&&value<10031,"blur uses original sub-byte detail");
        require(deep->samples==original,"blur changed source pixels");
    }
    auto lens=request(Kind::LensCorrection,rasterFromDeep(*deep));lens.deepSource=deep;lens.settings.distortion=-40;
    fails([&]{apply(lens);},"16-bit lens apply must require conversion");
    lens.preview=true;require(apply(lens).changed&&!apply(lens).deep,"16-bit lens preview must not claim deep precision");
}
void testLens(){
    auto source=image(40,30,[](int x,int y){int quadrant=(x>=20)+(y>=15)*2;return Pixel{std::uint8_t(quadrant*85),128,std::uint8_t(255-quadrant*85),255};});Settings s;auto neutral=runPixels(Kind::LensCorrection,*source,s,1,0);require(neutral->rgba()==source->rgba(),"lens zero exact identity");
    s.distortion=100;auto barrel=runPixels(Kind::LensCorrection,*source,s,1,0);require(barrel->pixel(0,0).a==255&&barrel->pixel(39,29).a==255,"source barrel corners");
    s.distortion=-100;auto pincushion=runPixels(Kind::LensCorrection,*source,s,1,0);require(pincushion->pixel(0,0).a==0&&pincushion->pixel(39,29).a==0&&pincushion->pixel(20,15)==source->pixel(20,15),"source pincushion corners and center");
    auto from=source->rgba(),dest=from;graphics::lensDistort(graphics::readOnly(view(from,40,30)),view(dest,40,30),-.35);require(dest==pincushion->rgba(),"lens equals upstream C bytes");
}
void testFill(){
    auto selected=mask(64,48,[](int x,int y){return std::uint8_t(x>=20&&x<32&&y>=16&&y<26?255:0);});auto source=image(64,48,[&](int x,int y){return selected->pixel(x,y)?Pixel{255,0,0,255}:Pixel{51,153,204,255};});
    auto q=request(Kind::ContentAwareFill,source);q.selection=SourceSelection{selected};auto result=apply(q);for(int y=0;y<48;++y)for(int x=0;x<64;++x){auto p=result.raster->pixel(x,y);require(std::abs(int(p.r)-51)<=1&&std::abs(int(p.g)-153)<=1&&std::abs(int(p.b)-204)<=1&&p.a==255,"source solid background fill");}require(source->pixel(20,16)==Pixel{255,0,0,255},"fill source immutable");
    auto stripesMask=mask(80,64,[](int x,int y){return std::uint8_t(x>=32&&x<44&&y>=26&&y<36?255:0);});auto stripes=image(80,64,[&](int x,int y){auto b=std::uint8_t((x/4)%2==0?51:204);return stripesMask->pixel(x,y)?Pixel{255,0,0,255}:Pixel{b,b,b,255};});q=request(Kind::ContentAwareFill,stripes);q.selection=SourceSelection{stripesMask};result=apply(q);int matching=0;for(int y=26;y<36;++y)for(int x=32;x<44;++x)matching+=std::abs(int(result.raster->pixel(x,y).r)-((x/4)%2==0?51:204))<=1;std::cout<<"fill stripes matched "<<matching<<" of 120\n";require(matching>=114,"source repeating texture threshold");
    q.selection=SourceSelection{mask(80,64,[](int,int){return std::uint8_t(255);})};fails([&]{apply(q);},"fill with no donor must fail");q.selection.reset();fails([&]{apply(q);},"fill with absent selection must fail");
    // Coverage outside the original source expands the layer grid while preserving placement.
    q=request(Kind::ContentAwareFill,Raster::filled(8,8,{51,153,204,255}));q.selection=SourceSelection{mask(4,4,[](int,int){return std::uint8_t(255);}),-2,2};result=apply(q);require(result.sourceBounds==PixelRect{-2,0,10,8}&&nearlyEqual(result.transform.x,8)&&result.raster->pixel(0,3).a==255,"fill extends into selected exterior");
}
void testCoverageAndPlacement(){
    auto src=image(19,15,[](int x,int y){return Pixel{std::uint8_t(40+x),std::uint8_t(50+y),60,128};});Settings s;s.amount=200;auto changed=runPixels(Kind::AddNoise,*src,s,1,99);auto coverage=mask(19,15,[](int x,int){return std::uint8_t(x<5?0:x<10?128:255);});auto blended=runPixels(Kind::AddNoise,*src,s,1,99,coverage.get());
    for(int y=0;y<15;++y)for(int x=0;x<19;++x){auto a=src->pixel(x,y),b=changed->pixel(x,y),p=blended->pixel(x,y);unsigned c=coverage->pixel(x,y);require(p.r==(b.r*c+a.r*(255-c)+127)/255&&p.a==128,"coverage endpoints and half blend");require(p.r<=p.a&&p.g<=p.a&&p.b<=p.a,"premultiplied filter result");}
    Transform placed{25.25,-13.5,87.3,21.4,37,true,false,Transform::Sampling::Nearest};PixelRect bounds{-7,-9,43,36};auto grown=placedGrid(placed,19,15,bounds);require(grown.rotation==placed.rotation&&grown.flipX&&grown.sampling==placed.sampling,"metadata preserved");
    for(Point pixel: {Point{0,0},Point{.5,.5},Point{8.75,11.1},Point{19,15}}){auto before=placed.fromUnit({pixel.x/19,pixel.y/15});auto after=grown.fromUnit({(pixel.x-bounds.x)/bounds.width,(pixel.y-bounds.y)/bounds.height});require(nearlyEqual(before.x,after.x)&&nearlyEqual(before.y,after.y),"rotated flipped placement preserves source pixels");}
    auto q=request(Kind::GaussianBlur,Raster::filled(10,6,{255,255,255,255}));q.settings.radius=2;q.transform=placed;q.preview=true;q.retainedBlurMargin=20;auto preview=apply(q);require(preview.sourceBounds==PixelRect{-20,-20,50,46},"retained preview blur margin");q.preview=false;auto commit=apply(q);require(commit.raster->width<preview.raster->width&&commit.raster->height<preview.raster->height,"commit removes empty blur padding");
    bool lowAlpha=false;for(int y=0;y<commit.raster->height;++y)lowAlpha|=commit.raster->pixel(0,y).a>0&&commit.raster->pixel(0,y).a<255;require(lowAlpha,"unclamped blur spreads through border");
    for(Point pixel:{Point{0,0},Point{10,6}}){auto before=placed.fromUnit({pixel.x/10,pixel.y/6});auto after=commit.transform.fromUnit({(pixel.x-commit.sourceBounds.x)/commit.sourceBounds.width,(pixel.y-commit.sourceBounds.y)/commit.sourceBounds.height});require(nearlyEqual(before.x,after.x)&&nearlyEqual(before.y,after.y),"trim keeps original pixel placement");}
}
void testRgbSplit(){
    const auto impulse=image(65,65,[](int x,int y){return x==32&&y==32?Pixel{255,255,255,255}:Pixel{};});
    Settings direction;
    const auto horizontal=runPixels(Kind::RgbSplit,*impulse,direction,1,0);
    require(horizontal->pixel(38,32).r>horizontal->pixel(38,32).b&&
            horizontal->pixel(26,32).b>horizontal->pixel(26,32).r&&horizontal->pixel(32,26).a==0,
            "RGB Split angle zero puts red right and blue left");
    direction.rgbSplitAngle=90;
    const auto vertical=runPixels(Kind::RgbSplit,*impulse,direction,1,0);
    require(vertical->pixel(32,26).r>vertical->pixel(32,26).b&&
            vertical->pixel(32,38).b>vertical->pixel(32,38).r&&vertical->pixel(38,32).a==0,
            "RGB Split angle 90 puts red above and blue below");
    direction.rgbSplitAngle=0;direction.rgbSplitDistance=0;direction.rgbSplitBlur=24;
    const auto streak=runPixels(Kind::RgbSplit,*impulse,direction,1,0);
    require(streak->pixel(24,32).a>0&&streak->pixel(40,32).a>0&&
            streak->pixel(16,32).a==0&&streak->pixel(48,32).a==0,"RGB Split blur streak is centered on the impulse");
    double mass=0,moment=0;
    for(int x=0;x<65;++x){const auto a=streak->pixel(x,32).a;mass+=a;moment+=(x-32)*a;}
    require(std::abs(moment/mass)<1,"RGB Split blur does not shift the impulse");

    auto source=image(64,32,[](int x,int){return x<32?Pixel{200,80,40,255}:Pixel{40,80,200,255};});
    Settings s;s.rgbSplitDistance=0;s.rgbSplitBlur=0;
    require(runPixels(Kind::RgbSplit,*source,s,1,0)->rgba()==source->rgba(),"zero RGB Split is identity");
    s.rgbSplitDistance=12;s.rgbSplitAngle=0;s.rgbSplitCenter=Point{32,16};
    auto linear=runPixels(Kind::RgbSplit,*source,s,1,0);
    require(linear->pixel(31,16)!=source->pixel(31,16)||linear->pixel(32,16)!=source->pixel(32,16),"linear RGB Split changes pixels");
    require(linear->pixel(31,16).r!=linear->pixel(31,16).b,"linear RGB Split separates channels");
    s.rgbSplitRadial=true;s.rgbSplitReach=24;
    auto radial=runPixels(Kind::RgbSplit,*source,s,1,0);
    require(radial->rgba()!=linear->rgba(),"radial RGB Split differs from linear");
    auto coverage=mask(64,32,[](int,int y){return std::uint8_t(y<16?0:255);});
    auto selected=runPixels(Kind::RgbSplit,*source,s,1,0,coverage.get());
    require(selected->pixel(16,4)==source->pixel(16,4)&&selected->pixel(16,24)==radial->pixel(16,24),"RGB Split selection coverage");
    auto q=request(Kind::RgbSplit,source);q.settings=s;
    fails([&]{apply(q);},"radial RGB Split without canvas bounds must fail instead of clipping");
    q.canvasWidth=160;q.canvasHeight=80;
    const auto radialBounds=filterWorkingBounds(q);
    require(radialBounds.x<=-10&&radialBounds.x+radialBounds.width>=150&&radialBounds.y<=-20&&radialBounds.y+radialBounds.height>=60,"radial working bounds cover the canvas");
    auto grown=apply(q);require(grown.changed&&grown.sourceBounds.width>64,"RGB Split grows bounds");
    q.settings.rgbSplitDistance=0;q.settings.rgbSplitBlur=0;require(!apply(q).changed,"neutral RGB Split apply is identity");
    q.settings.rgbSplitDistance=12;int polls=0;q.limits.cancelled=[&]{return ++polls>8;};fails([&]{apply(q);},"RGB Split cancellation");
    q.limits={};q.deepSource=makeDeep(64,32);fails([&]{apply(q);},"HDR RGB Split must fail");
    auto maximum=request(Kind::RgbSplit,source);
    maximum.transform={0,0,64,32};maximum.canvasWidth=64;maximum.canvasHeight=32;
    maximum.settings.rgbSplitRadial=true;maximum.settings.rgbSplitDistance=200;maximum.settings.rgbSplitBlur=400;
    maximum.retainedBlurMargin=blurMargin(Kind::RgbSplit,maximum.settings);
    require(apply(maximum).changed,"maximum radial RGB Split accepts the panel's retained margin");
    maximum.settings.rgbSplitRadial=false;
    require(apply(maximum).changed,"returning to Linear accepts the previously retained radial margin");
    maximum.retainedBlurMargin+=1;
    fails([&]{apply(maximum);},"RGB Split still rejects a margin above its maximum");

    const auto channels=image(2,1,[](int x,int){return x==0?Pixel{64,32,96,128}:Pixel{};});
    const auto planes=splitChannels(*channels);
    const std::array<std::uint8_t,4> intensities{128,64,191,128};
    for(std::size_t i=0;i<planes.size();++i){
        const auto v=intensities[i];
        require(planes[i]->pixel(0,0)==Pixel{v,v,v,255}&&planes[i]->pixel(1,0)==Pixel{0,0,0,255},
                "split channels store opaque straight grayscale and handle transparent pixels");
    }
    Limits splitLimit;splitLimit.maxWorkingBytes=4*sizeof(Raster::Tile);
    fails([&]{splitChannels(*channels,splitLimit);},"split budget includes four tiled outputs and the temporary plane");
    int splitPolls=0;splitLimit={};splitLimit.cancelled=[&]{return ++splitPolls>3;};
    fails([&]{splitChannels(*channels,splitLimit);},"channel extraction checks cancellation after producing the first plane");
    auto bright=image(32,32,[](int x,int y){return x==16&&y==16?Pixel{255,255,255,255}:Pixel{20,20,20,255};});
    Settings bloom;bloom.bloom=80;bloom.bloomThreshold=.5;
    auto filterBloom=runPixels(Kind::Bloom,*bright,bloom,1,0);
    Settings glow;glow.bloomGlow=true;glow.bloomAmount=80;glow.bloomRadius=8;
    auto glowBloom=runPixels(Kind::Bloom,*bright,glow,1,0);
    require(filterBloom->rgba()!=bright->rgba()&&glowBloom->rgba()!=bright->rgba()&&filterBloom->rgba()!=glowBloom->rgba(),"Bloom filter and Bloom / Glow kernels stay distinct");
    bloom.bloomThreshold=0;bloom.bloom=20;
    auto lowBloom=runPixels(Kind::Bloom,*bright,bloom,1,0);
    bloom.bloom=80;auto highBloom=runPixels(Kind::Bloom,*bright,bloom,1,0);
    require(lowBloom->rgba()!=highBloom->rgba(),"Bloom strength affects zero-threshold output");
    bloom.bloomThreshold=.000001;auto nearZeroBloom=runPixels(Kind::Bloom,*bright,bloom,1,0);
    require(highBloom->rgba()==nearZeroBloom->rgba(),"Bloom is continuous at zero threshold");
}
void testPreviewAndFailure(){
    auto q=request(Kind::LensCorrection,Raster::filled(3001,17,{100,100,100,255}));q.preview=true;q.settings.distortion=10;auto preview=apply(q);require(preview.raster->width==2048&&preview.raster->height==11&&nearlyEqual(preview.previewScale,2048./3001)&&preview.transform==q.transform,"2048 preview source scale");q.kind=Kind::AddNoise;preview=apply(q);require(preview.raster->width==3001&&preview.previewScale==1,"noise preview remains full resolution");
    q.kind=Kind::LensCorrection;q.settings.distortion=0;auto noop=apply(q);require(!noop.changed&&noop.raster==q.source,"neutral lens has no commit");q.kind=Kind::GaussianBlur;q.selection=SourceSelection{mask(3001,17,[](int,int){return std::uint8_t(0);})};noop=apply(q);require(!noop.changed&&noop.raster==q.source,"present empty selection has no commit");
    q.selection.reset();q.limits.maxWorkingBytes=1;fails([&]{apply(q);},"working budget must fail");q.limits={};q.limits.cancelled=[]{return true;};fails([&]{apply(q);},"pre-cancel must fail");int polls=0;q.source=Raster::filled(80,60,{255,255,255,255});q.transform={0,0,80,60};q.limits.cancelled=[&]{return ++polls>8;};fails([&]{apply(q);},"in-flight Gaussian cancellation must fail");require(polls>8&&q.source->pixel(0,0).a==255,"cancel preserves input");
    auto large=request(Kind::GaussianBlur,Raster::filled(7000,5000,{100,100,100,255}));large.preview=true;large.settings.radius=1;large.retainedBlurMargin=blurMargin(Kind::GaussianBlur,large.settings);large.limits.maxWorkingBytes=1200000000;auto largePreview=apply(large);require(largePreview.changed&&largePreview.raster->width<=2048&&largePreview.previewScale<1,"large gaussian preview downsamples before the working budget");
    // 10000×10000 (100 MP) Apply: triple-tile 1.2 GB charge failed; one tiled Raster plus linear intermediates fits the 4 GB default.
    const auto hundredMegapixel=estimatedWorkingBytes(10000,10000);
    require(hundredMegapixel>1200000000&&hundredMegapixel<=Limits{}.maxWorkingBytes,"100-megapixel Apply fits the 4 GB filter cap and exceeds the 1.2 GB import/merge cap");
    // Do not materialize 100 MP: reuse the shared count path via a 2×2 Apply under explicit budgets.
    auto tiny=request(Kind::AddNoise,Raster::filled(2,2,{100,100,100,255}));
    tiny.limits.maxWorkingBytes=estimatedWorkingBytes(2,2)-1;fails([&]{apply(tiny);},"apply fails when count exceeds the working budget");
    tiny.limits.maxWorkingBytes=estimatedWorkingBytes(2,2);require(apply(tiny).raster->width==2,"apply passes when count fits the working budget");
    q.limits={};q.kind=Kind(999);fails([&]{apply(q);},"unknown filter must fail");q.kind=Kind::AddNoise;auto malformed=std::make_shared<GrayRaster>();malformed->width=1;malformed->height=1;q.selection=SourceSelection{malformed};fails([&]{apply(q);},"malformed coverage must fail");
}
int sourceParity(){
    auto q=request(Kind::GaussianBlur,image(40,20,[](int x,int){return x<20?Pixel{255,255,255,255}:Pixel{};}));q.settings.radius=3;auto result=apply(q);
    // FilterTests.swift:28 indexes the raw committed buffer. When trimming
    // makes width < 39, x=38 crosses into the next row rather than sampling
    // transparent exterior through Raster::pixel's coordinate bounds check.
    const auto bytes=result.raster->rgba();auto alpha=[&](int x){const auto offset=(size_t(10)*result.raster->width+size_t(x))*4+3;require(offset<bytes.size(),"Upstream Gaussian raw offset exceeds committed allocation");return int(bytes[offset]);};
    std::cout<<"upstream FilterTests.swift:29-31 source Gaussian border assertions: alpha(0)="<<alpha(0)<<" expected255; alpha(20)="<<alpha(20)<<" expected20..235; alpha(38)="<<alpha(38)<<" expected0; grid="<<result.raster->width<<"x"<<result.raster->height<<"\n";
    bool passed=alpha(0)==255&&alpha(20)>20&&alpha(20)<235&&alpha(38)==0;
    std::cout<<(passed?"PASS":"FAIL")<<" source Gaussian raster assertions; upstream grow/unclamped/trim behavior conflicts with border assertion. Mac reference execution remains required.\n";return passed?0:1;
}
int benchmark(){
    auto source=image(512,512,[](int x,int y){return Pixel{std::uint8_t(x%256),std::uint8_t(y%256),128,255};});
    std::cout<<"CPU software /O2, 512x512 opaque source, apply includes growth, filter and final trim, four sequential runs; first cold, others warm\n";
    for(auto kind:{Kind::GaussianBlur,Kind::MotionBlur,Kind::AddNoise,Kind::LensCorrection}){
        auto q=request(kind,source);q.settings.radius=3;q.settings.distance=16;q.settings.distortion=-50;q.seed=7;
        for(int run=0;run<4;++run){auto start=std::chrono::steady_clock::now();auto output=apply(q);double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();std::cout<<"kind="<<int(kind)<<" run="<<run<<" elapsed_ms="<<ms<<" result="<<output.raster->width<<"x"<<output.raster->height<<"\n";}
    }return 0;
}
std::uint64_t peakProcessBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, DWORD(sizeof(counters))))
        throw std::runtime_error("Cannot measure Camera Raw process memory");
    return counters.PeakWorkingSetSize;
#else
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("Cannot measure Camera Raw process memory");
    return std::uint64_t(usage.ru_maxrss) * 1024;
#endif
}
int benchmarkRim(){
    auto source=image(1024,768,[](int x,int y){auto v=std::uint8_t(50+(x+y)%90);return Pixel{v,v,v,255};});
    auto subject=mask(1024,768,[](int x,int y){return std::uint8_t(x>200&&x<824&&y>120&&y<650?255:0);});
    RimLightSettings settings;settings.count=3;auto start=std::chrono::steady_clock::now();auto result=renderRimLight(*source,*subject,settings,4000000000ULL);require(bool(result),"rim benchmark output");
    std::cout<<"rim 1024x768 three lights ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" peak_process_mib="<<double(peakProcessBytes())/(1024*1024)<<'\n';return 0;
}
int benchmarkSharpen(){
    auto source=image(1024,768,[](int x,int y){auto v=uint8_t(40+(x*3+y*5)%160);return Pixel{v,v,v,255};});
    auto q=request(Kind::Sharpen,source);q.settings.sharpenRadius=20;
    auto start=std::chrono::steady_clock::now();auto result=apply(q);require(result.changed,"sharpen benchmark output");
    std::cout<<"sharpen 1024x768 radius=20 ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" peak_process_mib="<<double(peakProcessBytes())/(1024*1024)<<'\n';return 0;
}
int benchmarkLens(){
    auto source=image(1024,768,[](int x,int y){auto v=std::uint8_t((x%97<8&&y%83<8)?255:20);return Pixel{v,v,v,255};});
    for(auto effect:{LensEffect::AnamorphicFlare,LensEffect::Starburst,LensEffect::Mist,LensEffect::Prism,LensEffect::Bokeh}){auto q=request(Kind::LensEffects,source);q.settings.lens.effect=effect;auto start=std::chrono::steady_clock::now();auto result=apply(q);require(result.changed,"lens benchmark output");std::cout<<"lens mode="<<int(effect)<<" 1024x768 ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" peak_process_mib="<<double(peakProcessBytes())/(1024*1024)<<'\n';}return 0;
}
int benchmarkReduceNoise(){
    // Runs from the smaller size up; the peak is process-wide since launch.
    for(const auto& [width,height]:{std::pair{2048,2048},std::pair{6000,4000}}){
        auto source=image(width,height,[](int x,int y){auto v=std::uint8_t(60+(x/64+y/64)%2*90+((x*31+y*17+x*y)&31));return Pixel{v,std::uint8_t(v+((x*7+y*3)&15)),v,255};});
        auto q=request(Kind::CameraRaw,source);q.cameraRaw.detail.noiseLuminance=50;
        auto start=std::chrono::steady_clock::now();auto result=apply(q);require(result.changed,"camera raw luminance benchmark output");
        std::cout<<"camera raw luminance "<<width<<'x'<<height<<" ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" peak_process_mib="<<double(peakProcessBytes())/(1024*1024)<<std::endl;
        auto reduce=request(Kind::ReduceNoise,source);
        start=std::chrono::steady_clock::now();result=apply(reduce);require(result.changed,"reduce noise benchmark output");
        std::cout<<"reduce noise "<<width<<'x'<<height<<" ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" peak_process_mib="<<double(peakProcessBytes())/(1024*1024)<<std::endl;
        std::atomic_bool stop{false};std::chrono::steady_clock::time_point asked;
        reduce.limits.cancelled=[&]{return stop.load();};
        std::thread timer([&]{std::this_thread::sleep_for(std::chrono::milliseconds(150));asked=std::chrono::steady_clock::now();stop=true;});
        bool cancelled=false;try{apply(reduce);}catch(const std::exception&){cancelled=true;}
        const auto done=std::chrono::steady_clock::now();timer.join();
        if(cancelled)std::cout<<"reduce noise cancel latency ms="<<std::chrono::duration<double,std::milli>(done-asked).count()<<std::endl;
    }
    return 0;
}
int benchmarkCameraRaw() {
    using Clock = std::chrono::steady_clock;
    auto elapsed = [](Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    std::cout << "Camera Raw native preview, five runs per grade. Peak is process-wide since launch.\n";
    for (const auto& [width, height] : {std::pair{1024, 768}, std::pair{6000, 4000}}) {
        const auto inputStart = Clock::now();
        auto source = image(width, height, [height](int x, int y) {
            const int value = (y < height / 3 ? 145 : 16) + ((x * 31 + y * 13) & 63);
            return Pixel{std::uint8_t(value), std::uint8_t(value + 10), std::uint8_t(value + 28), 255};
        });
        std::cout << "source=" << width << 'x' << height << " rgba8_prepare_ms=" << elapsed(inputStart) << '\n';
        for (const auto* grade : {"light8", "shadows8", "light16"}) {
            auto job = request(Kind::CameraRaw, source);
            job.preview = true;
            job.cameraRawNativePreview = true;
            job.cameraRawView.scopeLimit = -1;
            job.cameraRaw.exposure = .5; job.cameraRaw.contrast = 15; job.cameraRaw.highlights = -20;
            if (std::string_view(grade) == "shadows8") job.cameraRawCache = std::make_shared<CameraRawPreviewCache>();
            if (std::string_view(grade) == "light16") {
                const auto deepStart = Clock::now();
                auto deep = makeDeep(width, height, DeepImage::Format::Unorm16);
                const auto bytes = source->rgba();
                for (std::size_t i = 0; i < bytes.size(); ++i) deep->samples[i] = promote8(bytes[i]);
                job.deepSource = std::move(deep);
                std::cout << "source=" << width << 'x' << height << " unorm16_prepare_ms=" << elapsed(deepStart) << '\n';
            }
            for (int run = 0; run < 5; ++run) {
                if (job.cameraRawCache) job.cameraRaw.shadows = 25 + run * 10;
                const auto start = Clock::now();
                const auto result = apply(job);
                const double gradeMs = elapsed(start);
                const auto scopeStart = Clock::now();
                const auto scope = result.deep ? CameraRawScope::make(*result.deep, 512, {})
                                               : CameraRawScope::make(*result.raster, 512);
                const double scopeMs = elapsed(scopeStart);
                require(result.raster->width == width && result.raster->height == height && scope.peak() > 0,
                        "benchmark requires the native grade and a valid scope");
                std::cout << "source=" << width << 'x' << height << " grade=" << grade << " run=" << run
                          << " grade_ms=" << gradeMs << " scope_ms=" << scopeMs
                          << " peak_process_mib=" << double(peakProcessBytes()) / (1024 * 1024) << '\n';
            }
        }
    }
    return 0;
}
}
int main(int argc,char** argv){try{if(argc==2&&std::string(argv[1])=="--source-parity")return sourceParity();if(argc==2&&std::string(argv[1])=="--benchmark")return benchmark();if(argc==2&&std::string(argv[1])=="--benchmark-rim")return benchmarkRim();if(argc==2&&std::string(argv[1])=="--benchmark-sharpen")return benchmarkSharpen();if(argc==2&&std::string(argv[1])=="--benchmark-lens")return benchmarkLens();if(argc==2&&std::string(argv[1])=="--benchmark-reduce-noise")return benchmarkReduceNoise();if(argc==2&&std::string(argv[1])=="--benchmark-camera-raw")return benchmarkCameraRaw();testRimLightKernel();testVolumetricLight();testSettings();testSharpen();testReduceNoise();testLensEffects();testDither();testMotion();testMotionMatchesTapReference();testMotionGpuMatchesCpu();testGaussianMatchesReference();testGaussianDeepMatchesReference();testGaussianGpuMatchesCpu();testMotionCancelsInsideRows();testMotionRetainedMargin();testMotionWorkingTail();testProgressive();testDeepBlur();testRgbSplit();testNoise();testLens();testFill();testCoverageAndPlacement();testPreviewAndFailure();if(gpuSkipped)std::cout<<"SKIP GPU parity: no usable hardware GPU\n";std::cout<<"PASS filters: volumetric light, source settings, motion geometry, RGB Split, Bloom / Glow, exact C noise/lens, fill, selection, immutable placement, preview, budgets, cancellation\n";return 0;}catch(const std::exception& error){std::cerr<<"FAIL "<<error.what()<<"\n";return 1;}}

