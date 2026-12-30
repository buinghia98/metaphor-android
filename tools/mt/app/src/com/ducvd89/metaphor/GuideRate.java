// SPDX-License-Identifier: GPL-3.0-or-later
// After p3r-android's guide/FpsLine.java (the owner's own P3R port, GPL-3.0).
package com.ducvd89.metaphor;

import java.util.Locale;

import static com.ducvd89.metaphor.GuidePages.*;

/** The frame rate's line on the day's page: pictures a second, the time of one, and the last minute as strokes against
 *  33.3 ms. It is worked out once a second from the number of pictures the app has shown of the game. */
final class GuideRate {
    private static final int N=60;
    private final float[] past=new float[N];
    private int size, next;
    private long at=-1, count;
    private String text="", time="";
    boolean made;             // pictures made in between are counted too: the number is not the game's own

    /** The app's count of shown pictures; true when the line says something new. */
    boolean count(long now,long pictures) {
        boolean had=!text.isEmpty();
        if (at<0 || pictures<count || now-at>3000) { at=now; count=pictures; text=time=""; return had; }
        if (now-at<1000) return false;
        float fps=(pictures-count)*1000f/(now-at);
        at=now; count=pictures;
        if (fps<=0) { text=time=""; return had; }
        text=String.valueOf(Math.round(fps)); time=String.format(Locale.ROOT,"%.1f",1000/fps);
        past[next]=1000/fps; next=(next+1)%N; if (size<N) ++size;
        return true;
    }
    void draw(Painter p,float x,float y,float w,float h) {
        if (text.isEmpty()) return;
        float base=y+h-1, right=x+w;
        String label=made ? "SHOWN" : "FPS";
        p.text(label,x,base,11,BOLD,TEAL); x+=p.width(label,11,BOLD)+5;
        p.text(text,x,base,16,BOLD,WHITE); x+=p.width(text,16,BOLD)+12;
        p.text(time,x,base,16,BOLD,WHITE); x+=p.width(time,16,BOLD)+4;
        p.text("MS",x,base,11,BOLD,TEAL); x+=p.width("MS",11,BOLD)+14;
        float step=(right-x)/N, most=66.7f;
        for (int i=0;i<size;++i) {
            float v=Math.min(most,past[(next-1-i+N)%N]), bx=right-(i+1)*step;
            p.line(bx,base,bx+1.5f,base-v/most*h,1.3f,v>36.5f ? GOLD : 0xb06fc3ad);
        }
        p.line(x,base-h/2,right,base-h/2-0.5f,0.7f,0x70f4f1e8);
    }
}
