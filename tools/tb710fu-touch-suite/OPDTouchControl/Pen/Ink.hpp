// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <cmath>

struct Ink {
    CGContextRef surface=nullptr;
    CGImageRef previous=nullptr;
    size_t w=0,h=0;
    CGPoint last={};
    double old=0;
    bool drawing=false;
    ~Ink() { if(previous) CGImageRelease(previous);if(surface) CGContextRelease(surface); }
    bool open(size_t width,size_t height) {
        w=width;h=height;
        auto color=CGColorSpaceCreateDeviceRGB();
        surface=CGBitmapContextCreate(nullptr,w,h,8,w*4,color,
                      kCGImageAlphaPremultipliedLast|static_cast<unsigned>(kCGBitmapByteOrder32Big));
        CGColorSpaceRelease(color);
        if(surface) {
            CGContextSetLineCap(surface,kCGLineCapRound);
            CGContextSetLineJoin(surface,kCGLineJoinRound);
            CGContextClearRect(surface,CGRectMake(0,0,w,h));
        }
        return surface!=nullptr;
    }
    void checkpoint() {
        if(previous) CGImageRelease(previous);
        previous=CGBitmapContextCreateImage(surface);
    }
    void clear() {
        drawing=false;checkpoint();CGContextClearRect(surface,CGRectMake(0,0,w,h));
    }
    void restore() {
        if(!previous) return;
        drawing=false;
        const auto frame=CGRectMake(0,0,w,h);
        CGContextClearRect(surface,frame);
        CGContextDrawImage(surface,frame,previous);
        CGImageRelease(previous);previous=nullptr;
    }
    static double width(double p,bool fine) { return fine?1.0+10.*p:2.+56.*p; }
    void ink(CGPoint here,double p,bool fine) {
        const double size=width(p,fine);
        const bool valid=p>0;
        const double r=valid?.015:.48,g=valid?.337:.54,b=valid?.355:.60;
        CGContextSetRGBFillColor(surface,r,g,b,1);
        CGContextSetRGBStrokeColor(surface,r,g,b,1);
        if(!drawing) {
            CGContextFillEllipseInRect(surface,CGRectMake(here.x-size*.5,here.y-size*.5,size,size));
        } else {
            int steps=std::clamp((int)ceil(fabs(size-old)/2.),1,32);
            CGPoint a=last;
            for(int i=1;i<=steps;++i) {
                const double f=(double)i/steps;
                CGPoint end={last.x+(here.x-last.x)*f,last.y+(here.y-last.y)*f};
                const double s=old+(size-old)*f;
                if(a.x==end.x && a.y==end.y) {
                    if(s>old) CGContextFillEllipseInRect(surface,CGRectMake(end.x-s*.5,end.y-s*.5,s,s));
                } else {
                    CGContextSetLineWidth(surface,s);
                    CGContextMoveToPoint(surface,a.x,a.y);CGContextAddLineToPoint(surface,end.x,end.y);
                    CGContextStrokePath(surface);
                }
                a=end;
            }
        }
        last=here;old=size;drawing=true;
    }
    int pixelWidth(size_t x) const {
        CGContextFlush(surface);
        const auto *p=(unsigned char*)CGBitmapContextGetData(surface);
        int n=0;
        for(size_t y=0;y<h;++y) n+=p[(y*w+x)*4+3]>=128;
        return n;
    }
};
