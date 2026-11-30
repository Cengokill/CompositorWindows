// Adapted from Compositor, copyright (c) 2026 Wonder Assembly LLC.
// Distributed under the MIT license in LICENSE in this directory.
#include "LayerDistances.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace compositor::editing_transform {
namespace {
// Smaller gaps would be labeled as zero.
constexpr double visibleGap=.5;
struct Span { double low,high; };
Span along(const Rect& rect,bool horizontal){return horizontal?Span{rect.x,rect.x+rect.width}:Span{rect.y,rect.y+rect.height};}
bool overlap(Span a,Span b){return a.low<b.high&&a.high>b.low;}
// The middle of the span the two boxes share across the line, or of `box` when they share none.
double middle(const Rect& box,const Rect& other,bool horizontal){
    const auto a=along(box,!horizontal),b=along(other,!horizontal);
    const double low=std::max(a.low,b.low),high=std::min(a.high,b.high);
    return high>low?(low+high)/2:(a.low+a.high)/2;
}
}
std::vector<DistanceLine> movingDistances(const Rect& box,std::span<const Rect> others,Point canvasSize){
    const Rect page{0,0,canvasSize.x,canvasSize.y};
    std::vector<DistanceLine> lines;
    for(const bool horizontal:{true,false}){
        const auto own=along(box,horizontal);
        double before=-std::numeric_limits<double>::infinity(),after=std::numeric_limits<double>::infinity();
        const Rect* beforeRect=nullptr;const Rect* afterRect=nullptr;
        const auto consider=[&](const Rect& rect){
            if(!overlap(along(box,!horizontal),along(rect,!horizontal)))return;
            const auto span=along(rect,horizontal);
            for(const double edge:{span.low,span.high}){
                if(edge<=own.low&&edge>before){before=edge;beforeRect=&rect;}
                if(edge>=own.high&&edge<after){after=edge;afterRect=&rect;}
            }
        };
        for(const auto& rect:others)consider(rect);
        consider(page);
        if(beforeRect&&own.low-before>=visibleGap)lines.push_back({horizontal,before,own.low,middle(box,*beforeRect,horizontal)});
        if(afterRect&&after-own.high>=visibleGap)lines.push_back({horizontal,own.high,after,middle(box,*afterRect,horizontal)});
    }
    return lines;
}
std::vector<DistanceLine> distancesBetween(const Rect& box,const Rect& other){
    std::vector<DistanceLine> gaps,insets;
    for(const bool horizontal:{true,false}){
        const auto a=along(box,horizontal),b=along(other,horizontal);
        const double across=middle(box,other,horizontal);
        // Touching boxes keep their 0 px gap, which tells them apart from overlapping ones.
        if(b.low>=a.high)gaps.push_back({horizontal,a.high,b.low,across});
        else if(b.high<=a.low)gaps.push_back({horizontal,b.high,a.low,across});
        else for(const auto side:{Span{a.low,b.low},Span{a.high,b.high}})
            if(std::abs(side.low-side.high)>=visibleGap)insets.push_back({horizontal,std::min(side.low,side.high),std::max(side.low,side.high),across});
    }
    // Insets count only when the boxes overlap on both axes.
    return gaps.empty()?insets:gaps;
}
}
