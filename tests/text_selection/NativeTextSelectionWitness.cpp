// The Type tool highlight inverts the displayed pixels, so it stays visible on black,
// white and colored backgrounds. Pixels outside the highlight do not change.
#include "ui/NativeCanvas.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QThread>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace compositor;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void pump(){QElapsedTimer time;time.start();while(time.elapsed()<40){QApplication::processEvents();QThread::msleep(2);}}
QColor at(const NativeCanvas& canvas,const QImage& image,double x,double y){const auto p=canvas.viewMapping().toView({x,y});const QPoint q(int(std::floor(p.x*canvas.devicePixelRatioF())),int(std::floor(p.y*canvas.devicePixelRatioF())));require(image.rect().contains(q),"Sample outside viewport");return image.pixelColor(q);}
bool matches(const QColor& color,int r,int g,int b){return std::abs(color.red()-r)<=12&&std::abs(color.green()-g)<=12&&std::abs(color.blue()-b)<=12;}
bool check(const char* name,Pixel background){
    NativeCanvas canvas(true);canvas.resize(400,300);canvas.setRaster(Raster::filled(100,80,background));canvas.setDisplayProfileOverride(std::filesystem::temp_directory_path()/"compositor-missing-profile.icc");canvas.show();pump();
    NativeCanvas::TextCaretOverlay overlay;overlay.selection.push_back({20,20,60,20,60,40,20,40});canvas.setTextOverlay(overlay);
    const auto image=canvas.captureRendered();
    const auto inside=at(canvas,image,40,30),outside=at(canvas,image,80,60);
    const bool pass=matches(inside,255-background.r,255-background.g,255-background.b)&&matches(outside,background.r,background.g,background.b);
    std::cout<<(pass?"PASS ":"FAIL ")<<name<<" inside="<<inside.red()<<','<<inside.green()<<','<<inside.blue()<<" outside="<<outside.red()<<','<<outside.green()<<','<<outside.blue()<<'\n';
    return pass;
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        int failed=0;
        failed+=!check("text_selection_on_black",{0,0,0,255});
        failed+=!check("text_selection_on_white",{255,255,255,255});
        failed+=!check("text_selection_on_red",{255,0,0,255});
        failed+=!check("text_selection_on_blue",{0,0,255,255});
        return failed?1:0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 2;}
}
