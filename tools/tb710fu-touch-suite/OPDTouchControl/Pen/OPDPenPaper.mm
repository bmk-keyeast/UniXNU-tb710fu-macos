// SPDX-License-Identifier: BSD-2-Clause-Patent
// An ordinary AppKit receiver in OPD. All ink stays in the window.
#import "OPDPenPaper.h"
#include "Ink.hpp"

static NSColor *rgb(unsigned n) {
    return [NSColor colorWithSRGBRed:(n>>16)/255.0 green:((n>>8)&255)/255.0 blue:(n&255)/255.0 alpha:1];
}
static void label(NSString *s,CGFloat x,CGFloat y,CGFloat size,NSColor *c,BOOL bold=NO) {
    [s drawAtPoint:NSMakePoint(x,y) withAttributes:@{NSForegroundColorAttributeName:c,
       NSFontAttributeName:[NSFont systemFontOfSize:size weight:bold?NSFontWeightSemibold:NSFontWeightRegular]}];
}

@interface OPDPenSheet : NSView <NSWindowDelegate>
- (BOOL)start;
@property(nonatomic) BOOL armed;
@end

@implementation OPDPenSheet {
    Ink ink;
    NSButton *mode,*erase,*undo;
    double pressure,peak;
    unsigned strokes;
    BOOL fine,tracking;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
- (NSRect)paper { return NSMakeRect(22,53,self.bounds.size.width-44,self.bounds.size.height-160); }
- (NSButton*)add:(NSString*)title action:(SEL)selector x:(CGFloat)x width:(CGFloat)w {
    NSButton *b=[NSButton buttonWithTitle:title target:self action:selector];
    b.frame=NSMakeRect(x,self.bounds.size.height-62,w,38);
    b.autoresizingMask=NSViewMinXMargin|NSViewMinYMargin;
    b.bezelStyle=NSBezelStyleRounded;
    [self addSubview:b];return b;
}
- (void)finishLine { tracking=NO;ink.drawing=false;pressure=0;self.needsDisplay=YES; }
- (void)toggle:(id)sender {
    [self finishLine];fine=!fine;mode.title=fine?@"换粗笔":@"换细笔";
}
- (void)clear:(id)sender {
    [self finishLine];ink.clear();peak=0;strokes=0;undo.enabled=ink.previous!=nullptr;
}
- (void)undo:(id)sender { [self finishLine];ink.restore();undo.enabled=NO; }
- (void)drawRect:(NSRect)rect {
    const double w=self.bounds.size.width,h=self.bounds.size.height;
    NSRect box=self.paper;
    [rgb(0xEFF5F4) setFill];NSRectFill(self.bounds);
    if(w>=765) label(fine?@"手写纸":@"试笔纸",26,h-61,29,rgb(0x132F39),YES);
    const CGFloat left=w>=765?164:23;
    label([NSString stringWithFormat:@"当前  %3.0f%%",pressure*100],left,h-55,20,rgb(0x00675F),YES);
    label([NSString stringWithFormat:@"峰值  %3.0f%%",peak*100],left+157,h-55,20,rgb(0x193944),YES);
    NSRect gauge=NSMakeRect(left,h-72,280,7);
    [rgb(0xD2E3DF) setFill];[[NSBezierPath bezierPathWithRoundedRect:gauge xRadius:3 yRadius:3] fill];
    gauge.size.width*=pressure;
    if(gauge.size.width>0) { [rgb(0x038579) setFill];NSRectFill(gauge); }
    [NSColor.whiteColor setFill];NSRectFill(box);
    [NSGraphicsContext saveGraphicsState];NSRectClip(box);
    if(!fine) {
        const double y=NSMinY(box)+box.size.height*.59;
        label(@"轻轻起笔",58,y+60,20,rgb(0x527477),YES);
        label(@"逐渐加重",w*.5-42,y+60,20,rgb(0x527477),YES);
        label(@"慢慢提起",w-144,y+60,20,rgb(0x527477),YES);
        NSBezierPath *line=[NSBezierPath bezierPath];
        CGFloat dash[]={10,18}; [line setLineDash:dash count:2 phase:0];
        [line moveToPoint:NSMakePoint(72,y)];[line lineToPoint:NSMakePoint(w-72,y)];
        [rgb(0xC9DCDB) setStroke];line.lineWidth=1.5;[line stroke];
        [rgb(0x209383) setFill];
        for(auto x : {58.,w-58.}) [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x-4,y-4,8,8)] fill];
    }
    CGImageRef image=CGBitmapContextCreateImage(ink.surface);
    if(image) {
        CGContextDrawImage(NSGraphicsContext.currentContext.CGContext,box,image);
        CGImageRelease(image);
    }
    [NSGraphicsContext restoreGraphicsState];
    if(self.armed) label(@"笔压已开启     可以直接落笔，轻重会改变线宽",24,17,16,rgb(0x046E61),YES);
    else label(@"笔压已暂停，请检查 OPD 中的手写笔开关和辅助功能",24,17,16,rgb(0x9C551E),YES);
    if(w>=720) label([NSString stringWithFormat:@"已写 %u 笔 · 关闭后清空",strokes],w-227,17,15,rgb(0x516B70));
}
- (void)take:(NSEvent*)e begin:(BOOL)first {
    if(e.subtype!=NSEventSubtypeTabletPoint) return;
    auto pos=[self convertPoint:e.locationInWindow fromView:nil];
    NSRect b=self.paper;
    if(!NSPointInRect(pos,b)) { ink.drawing=false;return; }
    if(first) {
        tracking=YES;++strokes;ink.checkpoint();undo.enabled=ink.previous!=nullptr;
        ink.drawing=false;
    }
    if(!tracking) return;
    const double v=e.pressure;
    pressure=v>1./16000. && v<=1?v:0;
    peak=fmax(peak,pressure);
    ink.ink(CGPointMake((pos.x-b.origin.x)*ink.w/b.size.width,(pos.y-b.origin.y)*ink.h/b.size.height),pressure,fine);
    self.needsDisplay=YES;
}
- (void)mouseDown:(NSEvent *)e { if(tracking) [self finishLine];[self take:e begin:YES]; }
- (void)mouseDragged:(NSEvent *)e { if(tracking) [self take:e begin:NO]; }
- (void)mouseUp:(NSEvent *)e { if(tracking) [self finishLine]; }
- (void)windowDidResignKey:(NSNotification*)note { [self finishLine]; }
- (BOOL)start {
    const auto size=self.paper.size;
    if(size.width<=0 || size.height<=0 || !ink.open(lround(size.width),lround(size.height))) return NO;
    const double w=self.bounds.size.width;
    mode=[self add:@"换细笔" action:@selector(toggle:) x:w-294 width:96];
    undo=[self add:@"撤销" action:@selector(undo:) x:w-196 width:83];undo.enabled=NO;
    erase=[self add:@"清空" action:@selector(clear:) x:w-111 width:83];
    return YES;
}
@end

@implementation OPDPenPaper {
    NSWindow *_window;
}
- (void)setArmed:(BOOL)armed {
    _armed=armed;
    OPDPenSheet *sheet=(OPDPenSheet *)_window.contentView;
    if(sheet) { sheet.armed=armed;sheet.needsDisplay=YES; }
}
- (BOOL)show {
    if(!_window) {
        NSScreen *screen=NSApp.keyWindow.screen ?: NSScreen.mainScreen;
        const auto mask=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|
                        NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable;
        auto size=[NSWindow contentRectForFrameRect:NSInsetRect(screen.visibleFrame,16,16) styleMask:mask].size;
        if(size.width<600 || size.height<360) return NO;
        NSRect r=NSMakeRect(0,0,size.width,size.height);
        OPDPenSheet *sheet=[[OPDPenSheet alloc] initWithFrame:r];
        if(![sheet start]) return NO;
        sheet.armed=_armed;
        _window=[[NSWindow alloc] initWithContentRect:r styleMask:mask backing:NSBackingStoreBuffered defer:NO];
        _window.releasedWhenClosed=NO;_window.restorable=NO;_window.title=@"OPD · 试笔纸";
        _window.contentMinSize=NSMakeSize(MIN(780,size.width),MIN(460,size.height));
        _window.contentView=sheet;
        _window.delegate=sheet;
        [[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(closing:)
            name:NSWindowWillCloseNotification object:_window];
        [_window center];
    }
    if(_window.miniaturized) [_window deminiaturize:nil];
    [_window makeKeyAndOrderFront:nil];
    return YES;
}
- (void)closing:(NSNotification *)note {
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowWillCloseNotification object:note.object];
    _window.delegate=nil;_window=nil;
}
@end
