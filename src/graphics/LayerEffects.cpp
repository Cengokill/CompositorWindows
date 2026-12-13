#include "LayerEffects.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace compositor::graphics {
namespace {
uint8_t byte(double n){return uint8_t(std::clamp(std::lround(n),0L,255L));}
bool near(const Transform& t,Point p,double pad){
    if(!(t.width>0)||!(t.height>0))return false;
    auto u=t.toUnit(p);double px=pad/t.width,py=pad/t.height;
    return u.x>=-px&&u.x<=1+px&&u.y>=-py&&u.y<=1+py;
}
Point offsetOf(double angle,double distance){double a=angle*std::numbers::pi/180;return {std::cos(a)*distance,std::sin(a)*distance};}
double blurredAlpha(const std::function<Pixel(Point)>& sample,Point p,double radius){
    int r=std::clamp(int(std::ceil(radius)),0,12);
    if(r==0)return sample(p).a/255.;
    double sum=0,weight=0;
    for(int y=-r;y<=r;++y)for(int x=-r;x<=r;++x){double d=std::hypot(double(x),double(y));if(d>r)continue;double w=1-d/(r+1.);sum+=sample({p.x+x,p.y+y}).a/255.*w;weight+=w;}
    return weight>0?sum/weight:0;
}
Pixel colored(Pixel color,double alpha){double a=std::clamp(alpha,0.,1.);return {byte(color.r*a),byte(color.g*a),byte(color.b*a),byte(255*a)};}
Pixel opaque(Pixel p){unsigned a=p.a;auto c=[&](unsigned v){return uint8_t(a?std::min(255u,(v*255+a/2)/a):0);};return{c(p.r),c(p.g),c(p.b),255};}
Pixel restore(Pixel p,uint8_t alpha){auto c=[&](unsigned v){return uint8_t((v*alpha+127)/255);};return{c(p.r),c(p.g),c(p.b),alpha};}
// Squared distance from every pixel to the nearest target, capped at (limit+1)^2: Felzenszwalb and Huttenlocher's two passes,
// so the cost does not grow with the reach. Pixels at least half covered are the shape; the targets are the shape or what is around it.
std::vector<float> squaredDistances(const std::vector<float>& levels,int width,int height,bool shapeIsTarget,int limit){
    const double cap=double(limit+1)*(limit+1);
    std::vector<float> field(levels.size());
    for(size_t i=0;i<levels.size();++i)field[i]=(levels[i]>=.5f)==shapeIsTarget?0.f:float(cap);
    std::vector<int> v(size_t(std::max(width,height)));std::vector<double> z(size_t(std::max(width,height))+1),column(size_t(std::max(width,height)));
    auto pass=[&](float* first,int count,size_t step){
        for(int q=0;q<count;++q)column[size_t(q)]=first[size_t(q)*step];
        auto crossing=[&](int q,int p){return ((column[size_t(q)]+double(q)*q)-(column[size_t(p)]+double(p)*p))/(2.*q-2.*p);};
        int k=0;v[0]=0;z[0]=-1e30;z[1]=1e30;
        for(int q=1;q<count;++q){
            double s=crossing(q,v[size_t(k)]);
            while(s<=z[size_t(k)]){--k;s=crossing(q,v[size_t(k)]);}
            ++k;v[size_t(k)]=q;z[size_t(k)]=s;z[size_t(k)+1]=1e30;
        }
        k=0;
        for(int q=0;q<count;++q){while(z[size_t(k)+1]<q)++k;const int p=v[size_t(k)];first[size_t(q)*step]=float(std::min(cap,double(q-p)*(q-p)+column[size_t(p)]));}
    };
    for(int y=0;y<height;++y)pass(field.data()+size_t(y)*width,width,1);
    for(int x=0;x<width;++x)pass(field.data()+x,height,size_t(width));
    return field;
}
// How much of the shape grown (outside) or shrunk (inside) by `radius` covers each pixel, less the shape itself. A pixel centre sits half
// a pixel past the edge of the nearest pixel counted as the shape, so the reach blends across the pixel that straddles it.
std::vector<float> oneSidedRing(const std::vector<float>& levels,int width,int height,double radius,bool inside){
    const int limit=int(std::ceil(radius))+2;
    auto squared=squaredDistances(levels,width,height,!inside,limit);
    for(size_t i=0;i<squared.size();++i){
        const double reached=std::clamp(radius+1-std::sqrt(double(squared[i])),0.,1.),level=levels[i];
        squared[i]=float(inside?std::max(0.,level-(1-reached)):std::max(0.,reached-level));
    }
    return squared;
}
}
std::vector<float> strokeRing(const std::vector<float>& levels,int width,int height,double radius,int position){
    if(width<1||height<1||levels.size()!=size_t(width)*size_t(height)||!(radius>0))return std::vector<float>(levels.size(),0.f);
    if(position!=1)return oneSidedRing(levels,width,height,radius,position==2);
    auto outer=oneSidedRing(levels,width,height,radius/2,false),inner=oneSidedRing(levels,width,height,radius/2,true);
    for(size_t i=0;i<outer.size();++i)outer[i]=std::max(outer[i],inner[i]);
    return outer;
}
EffectSample shadeLayer(const Layer& layer,Point p,Pixel content,double coverage,const std::function<Pixel(Point)>& shaped,std::optional<double> strokeEdge){
    EffectSample out;out.content=content;if(!layer.effects.active())return out;
    // A stroke can be wider than the margin the other effects stay within.
    if(!near(layer.transform,p,80)&&content.a==0&&!(strokeEdge&&*strokeEdge>0))return out;
    const auto& fx=layer.effects;coverage=std::clamp(coverage,0.,1.);
    if(fx.dropShadow.enabled){auto delta=offsetOf(fx.dropShadow.angle,fx.dropShadow.distance);double a=blurredAlpha(shaped,{p.x-delta.x,p.y-delta.y},fx.dropShadow.size)*fx.dropShadow.opacity*coverage;out.under=colored(fx.dropShadow.color,a);out.underBlend=fx.dropShadow.blend;out.hasUnder=out.under.a>0;}
    if(fx.outerGlow.enabled){double outside=1-content.a/255.;double a=blurredAlpha(shaped,p,fx.outerGlow.size)*fx.outerGlow.opacity*coverage*outside;out.glow=colored(fx.outerGlow.color,a);out.glowBlend=fx.outerGlow.blend;out.hasGlow=out.glow.a>0;}
    if(fx.stroke.enabled&&fx.stroke.size>0&&strokeEdge){
        auto stroke=colored(fx.stroke.color,std::clamp(*strokeEdge,0.,1.)*coverage);
        if(fx.stroke.position==0){out.under=blendPixel(out.under,stroke,Blend::Normal);out.hasUnder=out.under.a>0;}
        else out.content=blendPixel(out.content,stroke,Blend::Normal);
    }
    if(fx.colorOverlay.enabled&&out.content.a){
        // Recolor the current fill, including an inside or center stroke already written
        // into out.content. Overlay opacity is the fill amount; restoring that alpha avoids
        // a second over that inflates translucent pixels.
        auto tint=colored(fx.colorOverlay.color,fx.colorOverlay.opacity);
        out.content=restore(blendPixel(opaque(out.content),tint,fx.colorOverlay.blend),out.content.a);
    }
    if(fx.innerShadow.enabled&&content.a){auto delta=offsetOf(fx.innerShadow.angle,fx.innerShadow.distance);double inside=shaped(p).a/255.;double toward=blurredAlpha(shaped,{p.x-delta.x,p.y-delta.y},fx.innerShadow.size);double a=inside*(1-toward)*fx.innerShadow.opacity*coverage;out.content=blendPixel(out.content,colored(fx.innerShadow.color,a),fx.innerShadow.blend);}
    if(fx.innerGlow.enabled&&content.a){double a=(1-blurredAlpha(shaped,p,std::max(1.,fx.innerGlow.size)))*fx.innerGlow.opacity*(content.a/255.)*coverage;out.content=blendPixel(out.content,colored(fx.innerGlow.color,a),fx.innerGlow.blend);}
    return out;
}
}
