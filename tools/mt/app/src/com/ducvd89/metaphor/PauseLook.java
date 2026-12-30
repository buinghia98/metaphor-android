// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import com.ducvd89.metaphor.GuidePages.Painter;

import static com.ducvd89.metaphor.GuideArt.*;
import static com.ducvd89.metaphor.GuidePages.*;

/** What lies over the game's last picture while it is paused: the picture dimmed, one stroke of ink across it, the word,
 *  and how to go on. Drawn once, nothing moves. No Android classes (tests/mt/pause draws it on the computer). Units: a
 *  screen MtLook.HIGH high. */
final class PauseLook {
    private PauseLook() {}

    /** style: the button legend. The buttons are named as the game's own prompts name them. */
    static void draw(Painter p,float width,int style) {
        final float high=MtLook.HIGH, cx=width/2, cy=high*0.47f;
        p.box(0,0,width,high,0,0x6605080a);
        p.fade(0,high*0.62f,width,high*0.38f,0x0005080a,0xb005080a);
        // An astrolabe's thin circles behind the stroke, as behind the game's messages.
        p.arc(cx+190,cy,150,0,360,1,0x3cf4f1e8);
        p.arc(cx+190,cy,143,0,360,0.7f,0x26f4f1e8);
        p.arc(cx+190,cy,112,200,235,1,0x446fc3ad);
        p.arc(cx-250,cy+6,92,20,250,0.9f,0x34f4f1e8);
        p.turn(-4,cx,cy);
        brush(p,cx-430,cy-62,900,124,INK,0.35f,4711);
        brush(p,cx-250,cy+22,430,30,MAGENTA,0.55f,929);
        String word="Paused";
        float size=78, w=p.width(word,size,HEAVY), x=cx-w/2-8;
        p.text(word,x+3,cy+27,size,HEAVY,0xb0000000);
        p.text(word,x,cy+24,size,HEAVY,WHITE);
        // The two strokes of a pause, set off by hand.
        for (int i=0;i<2;++i) {
            float at=cx+w/2+34+i*19;
            p.shape(new float[]{at,cy-29, at+9,cy-32, at+8,cy+25, at-1,cy+28},i==0 ? TEAL : WHITE);
        }
        p.line(cx-w/2-54,cy+38,cx+w/2+92,cy+38,1,0xc0f4f1e8);
        diamond(p,cx-w/2-60,cy+38,4,TEAL);
        p.unclip();

        // How to go on, in the manner of the game's prompts.
        String a=style==0 ? "\u00d7" : ButtonNames.name(style,ButtonNames.CROSS), b=ButtonNames.name(style,ButtonNames.OPTIONS);
        String or="or", use="Continue", touch="Or touch the screen";
        float aw=chip(p,a), bw=chip(p,b), ow=p.width(or,17,SERIF), uw=p.width(use,20,BOLD), all=aw+10+ow+10+bw+12+uw, y=high*0.735f;
        x=cx-all/2;
        key(p,a,x,y,aw); x+=aw+10;
        p.text(or,x,y,17,SERIF,PALE); x+=ow+10;
        key(p,b,x,y,bw); x+=bw+12;
        p.text(use,x,y,20,BOLD,WHITE);
        p.text(touch,cx-p.width(touch,15,SERIF)/2,y+27,15,SERIF,PALE);
    }
    private static float chip(Painter p,String key) { return Math.max(26,p.width(key,16,BOLD)+18); }
    private static void key(Painter p,String key,float x,float y,float w) {
        p.box(x,y-18,w,24,12,WHITE);
        p.text(key,x+(w-p.width(key,16,BOLD))/2,y,16,BOLD,INK);
    }
}
