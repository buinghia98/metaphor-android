// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import com.ducvd89.metaphor.GuidePages.Painter;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

import static com.ducvd89.metaphor.GuideArt.*;
import static com.ducvd89.metaphor.GuidePages.*;

/** The app's one theme: a page (MtPage) drawn and worked in the manner of the game's menus, the same forms as the guide
 *  (GuideArt). A torn edge of ink slides in over the game, entries in the serif, the chosen one on a magenta brush stroke
 *  that jumps to it, values on white strips, and the chosen entry explained on a line at the bottom. It holds which row
 *  is chosen and how far the page is scrolled; MtSheetView feeds it keys and fingers. Units: a screen 540 high.
 *  No Android classes (tests/mt/menu draws it on the computer). */
final class MtLook {
    static final float HIGH=540;
    static final long SLIDE_MS=140, JUMP_MS=100;
    static final int UP=0, DOWN=1, LEFT=2, RIGHT=3;
    /** The pad's buttons in the help line, named as the Button legend setting names them in the game (ButtonNames). */
    static String confirmKey="\u00d7", backKey="\u25cb";
    static void legend(int style) {
        confirmKey=style==0 ? "\u00d7" : ButtonNames.name(style,ButtonNames.CROSS);
        backKey=style==0 ? "\u25cb" : ButtonNames.name(style,ButtonNames.CIRCLE);
    }

    private MtPage page=new MtPage(), picker;
    private int selected=-1, pickedFrom;
    private float scroll, most, width=960, stepWithin;
    private long opened=-1, jumped;
    private float brushY=-1, brushFrom=-1;
    private boolean follow=true;

    /** What was drawn where: a row (or action) and, on a choice or slider, which part of it. */
    private static final class Hit {
        final float x,y,w,h; final int item, part;
        Hit(float x,float y,float w,float h,int item,int part) { this.x=x; this.y=y; this.w=w; this.h=h; this.item=item; this.part=part; }
    }
    private final List<Hit> hits=new ArrayList<>();
    /** Wrapped lines, by the text and then by size, face and width: a long text is not keyed anew at every picture. */
    private final Map<String,Map<Long,List<String>>> wrapped=new HashMap<>();
    private float[] tops=new float[0], heights=new float[0];
    private float viewTop, viewHigh, trackX, trackW;

    // ---------------------------------------------------------------- the page and the chosen row

    /** A new opening: from the edge again, at the first row. */
    void reset() { opened=-1; selected=-1; picker=null; scroll=0; brushY=-1; follow=true; }

    /** The page as it is now; the chosen row stays the one of the same name. */
    void page(MtPage p) {
        if (p==page) return;
        if (picker==null && selected>=0) {
            MtPage.Row was=item(page,selected);
            boolean sameTitle=p.title.equals(page.title);
            page=p;
            if (!sameTitle) { selected=-1; scroll=0; brushY=-1; follow=true; }
            else if (was!=null) {
                MtPage.Row now=item(p,selected);
                if (now==null || now.kind!=was.kind || !now.label.equals(was.label)) {
                    int to=-1;
                    for (int i=0;i<count(p) && to<0;++i) if (item(p,i).kind==was.kind && item(p,i).label.equals(was.label)) to=i;
                    // The row is gone: the one the page would open at.
                    for (int i=0;i<count(p) && to<0;++i) if (item(p,i).label.equals(p.prefer) && item(p,i).enabled) to=i;
                    if (to>=0) selected=to;
                }
                selected=Math.min(selected,count(p)-1);
            }
        } else page=p;
    }
    private MtPage shown() { return picker!=null ? picker : page; }
    private static int count(MtPage p) { return p.rows.size()+p.actions.size(); }
    private static MtPage.Row item(MtPage p,int i) {
        if (i<0 || i>=count(p)) return null;
        return i<p.rows.size() ? p.rows.get(i) : p.actions.get(i-p.rows.size());
    }
    private static boolean does(MtPage.Row r) { return r.act!=null || r.slide!=null || r.options!=null; }
    /** A text longer than the page: chosen so that the pad reads it. */
    private boolean lengthy(int i) { return i>=0 && i<shown().rows.size() && i<heights.length && heights[i]>viewHigh; }
    /** Where the pad stops: what can be worked. Texts, states and greyed rows are passed by. */
    private boolean stop(int i) { MtPage.Row r=item(shown(),i); return r!=null && (does(r) && r.enabled || lengthy(i)); }
    MtPage.Row chosen() { return item(shown(),selected); }
    boolean picking() { return picker!=null; }

    private void first() {
        MtPage p=shown();
        for (int i=0;i<count(p);++i) if (item(p,i).label.equals(p.prefer) && stop(i)) { selected=i; return; }
        for (int i=0;i<p.rows.size();++i) if (lengthy(i)) { selected=i; return; }
        for (int i=0;i<count(p);++i) if (stop(i)) { selected=i; return; }
    }

    private boolean choose(int i) {
        MtPage.Row r=item(shown(),i);
        if (r==null || !does(r) && !lengthy(i)) return false;
        if (i!=selected) { selected=i; follow=true; }
        return true;
    }
    private void move(int by) {
        MtPage p=shown();
        MtPage.Row r=item(p,selected);
        // A text longer than the page is read through before the next row is chosen.
        if (r!=null && selected<p.rows.size() && selected<tops.length && heights[selected]>viewHigh) {
            float end=tops[selected]+heights[selected]-viewHigh;
            if (by>0 && scroll<end-1) { scroll=Math.min(end,scroll+stepWithin); return; }
            if (by<0 && scroll>tops[selected]+1) { scroll=Math.max(tops[selected],scroll-stepWithin); return; }
        }
        int n=Math.min(p.rows.size(),tops.length), to=by<0 && selected>=p.rows.size() ? p.rows.size()-1 : selected+by;
        while (to>=0 && to<count(p) && !stop(to)) to+=by;
        boolean found=to>=0 && to<count(p);
        // What is passed by is still read: the page never moves on by more than a step at once.
        float at=!found || to>=n ? (by>0 ? most : 0) : by>0 ? tops[to]+Math.min(heights[to],viewHigh)-viewHigh
            : lengthy(to) ? tops[to]+heights[to]-viewHigh : tops[to];   // a long text is entered at its end from below
        if (by>0 ? at-scroll>stepWithin : scroll-at>stepWithin) { scroll=Math.max(0,Math.min(most,scroll+by*stepWithin)); follow=false; return; }
        if (found) {
            choose(to);
            if (to>=n && by>0) scroll=most;
            else if (by<0 && lengthy(to)) { scroll=Math.max(0,Math.min(scroll,at)); follow=false; }
        }
        else scroll=at;
    }

    /** The d-pad. */
    void key(int key) {
        MtPage p=shown();
        if (selected<0) { first(); return; }
        boolean action=selected>=p.rows.size();
        MtPage.Row r=chosen();
        // A message longer than its window is read with up and down.
        if (p.form==MtPage.WINDOW && (key==UP || key==DOWN)) { scroll=Math.max(0,Math.min(most,scroll+(key==UP ? -stepWithin : stepWithin))); return; }
        if (key==UP) move(-1);
        else if (key==DOWN) { if (!action) move(1); else scroll=Math.min(most,scroll+stepWithin); }
        else {
            int by=key==RIGHT ? 1 : -1;
            if (action) { if (selected+by>=p.rows.size()) choose(selected+by); }
            else if (r!=null && r.enabled && r.slide!=null) r.slide.step(by);
            else if (r!=null && r.enabled && r.options!=null) cycle(r,by);
        }
    }
    private static void cycle(MtPage.Row r,int by) {
        int at=-1;
        for (int i=0;i<r.options.size();++i) if (r.options.get(i).chosen) at=i;
        for (int i=at+by;i>=0 && i<r.options.size();i+=by) if (r.options.get(i).enabled) { r.options.get(i).pick.run(); return; }
    }

    /** A, or a finger on the chosen row. */
    void activate() {
        if (selected<0) { first(); return; }
        MtPage.Row r=chosen();
        if (r==null || !r.enabled) return;
        if (r.options!=null) pick(r);
        else if (r.act!=null) r.act.run();
    }
    /** All values of a choice, as a page of their own. */
    private void pick(MtPage.Row r) {
        MtPage p=new MtPage();
        p.title=r.label; p.wide=true; p.form=page.form==MtPage.FULL ? MtPage.FULL : MtPage.SHEET;
        for (MtPage.Option o:r.options) {
            MtPage.Row row=p.add(MtPage.RADIO,o.label);
            row.on=o.chosen; row.enabled=o.enabled; row.help=o.help.isEmpty() ? r.help : o.help;
            row.act=() -> { o.pick.run(); back(); };
            if (o.chosen) p.prefer=o.label;
        }
        pickedFrom=selected; picker=p; selected=-1; scroll=0; brushY=-1; follow=true;
    }
    /** B: true when the page took it (the list of a choice closes). */
    boolean back() {
        if (picker==null) return false;
        picker=null; selected=pickedFrom; scroll=0; brushY=-1; follow=true;
        return true;
    }

    // ---------------------------------------------------------------- fingers

    private Hit at(float x,float y) {
        for (int i=hits.size()-1;i>=0;--i) {
            Hit h=hits.get(i);
            if (x>=h.x && y>=h.y && x<=h.x+h.w && y<=h.y+h.h) return h;
        }
        return null;
    }
    /** A finger tapped; false: outside the page. */
    boolean tap(float x,float y) {
        Hit h=at(x,y);
        if (h==null) return inside(x,y);
        if (h.item<0 || !choose(h.item)) return true;
        MtPage.Row r=chosen();
        if (!r.enabled) return true;
        if (r.slide!=null) r.slide.to(Math.max(0,Math.min(1,(x-trackX)/trackW)));
        else if (r.options!=null && h.part!=0) cycle(r,h.part);
        else activate();
        return true;
    }
    /** A finger dragged; on a slider's track it moves the slider, else the page scrolls. */
    void drag(float downX,float downY,float x,float y,float dy) {
        Hit h=at(downX,downY);
        if (h!=null && h.part==2 && choose(h.item) && chosen().enabled && chosen().slide!=null) {
            chosen().slide.to(Math.max(0,Math.min(1,(x-trackX)/trackW)));
            return;
        }
        scroll=Math.max(0,Math.min(most,scroll-dy)); follow=false;
    }
    private boolean inside(float x,float y) {
        MtPage p=shown();
        if (p.form==MtPage.FULL) return true;
        if (p.form==MtPage.WINDOW) return Math.abs(x-width/2)<340 && y>60 && y<HIGH-60;
        return x<=sheetWidth(p,width) || y>=HIGH-bandHigh;
    }
    float scrolled() { return scroll; }

    // ---------------------------------------------------------------- drawing

    private static float sheetWidth(MtPage p,float width) { return Math.min(width*0.7f,p.wide ? 540 : 420); }

    private float bandHigh=64;

    private List<String> lines(Painter p,String text,float size,int font,float w) {
        Long key=(long)(size*16)<<32 | (long)font<<24 | (int)w;
        Map<Long,List<String>> of=wrapped.get(text);
        List<String> out=of==null ? null : of.get(key);
        if (out==null) {
            out=new ArrayList<>();
            for (String part:text.split("\n",-1)) {
                if (part.isEmpty()) out.add(""); else out.addAll(GuidePages.wrap(p,part,size,font,w));
            }
            if (wrapped.size()>400) { wrapped.clear(); of=null; }
            if (of==null) wrapped.put(text,of=new HashMap<>());
            of.put(key,out);
        }
        return out;
    }
    /** The size at which the text is no wider than that. */
    private static float fit(Painter p,String text,float size,int font,float w) {
        float got=p.width(text,size,font);
        return got>w ? size*w/got : size;
    }
    private static void shaded(Painter p,String t,float x,float y,float size,int font,int color) {
        p.text(t,x+size*0.05f,y+size*0.06f,size,font,0xc0000000);
        p.text(t,x,y,size,font,color);
    }
    private static String upper(String s) { return s.toUpperCase(Locale.ROOT); }

    /** True while something moves. */
    boolean moving(long now) { return opened<0 || now-opened<SLIDE_MS || now-jumped<JUMP_MS; }

    void draw(Painter p,float w,long now) {
        width=w;
        if (opened<0) opened=now;
        float t=Math.min(1,(now-opened)/(float)SLIDE_MS), in=1-(1-t)*(1-t)*(1-t);
        hits.clear();
        MtPage s=shown();
        stepWithin=72;
        if (s.form==MtPage.WINDOW) window(p,s,in,now);
        else sheet(p,s,in,now);
    }

    // The grounds.

    /** Paints as in a mirror that stands in the middle of the screen. For grounds: words would be reversed. */
    private final class Mirror implements Painter {
        private final Painter p;
        Mirror(Painter p) { this.p=p; }
        @Override public void box(float x,float y,float w,float h,float round,int color) { p.box(width-x-w,y,w,h,round,color); }
        @Override public void shape(float[] xy,int color) {
            float[] m=xy.clone();
            for (int i=0;i<m.length;i+=2) m[i]=width-m[i];
            p.shape(m,color);
        }
        @Override public void fade(float x,float y,float w,float h,int top,int bottom) { p.fade(width-x-w,y,w,h,top,bottom); }
        @Override public void line(float x1,float y1,float x2,float y2,float wide,int color) { p.line(width-x1,y1,width-x2,y2,wide,color); }
        @Override public void arc(float cx,float cy,float r,float from,float sweep,float wide,int color) { p.arc(width-cx,cy,r,180-from-sweep,sweep,wide,color); }
        @Override public void text(String t,float x,float y,float size,int font,int color) { throw new UnsupportedOperationException("words in a mirror"); }
        @Override public float width(String t,float size,int font) { return p.width(t,size,font); }
        @Override public void clip(float x,float y,float w,float h) { p.clip(width-x-w,y,w,h); }
        @Override public void turn(float degrees,float cx,float cy) { p.turn(-degrees,width-cx,cy); }
        @Override public void unclip() { p.unclip(); }
    }

    /** The ink sheet at the left, its ragged slanted edge at `edge`: a thin white line beside it, the guide's ground
     *  inside. Laid out as if at the right side and painted in a mirror. */
    private void sheetGround(Painter on,float edge,String word) {
        final Painter p=new Mirror(on);
        final float x=width-edge;
        p.box(0,0,width,HIGH,0,0x2e000000);
        // A torn edge: long slow bites with small ragged ones on them, never the same tooth twice.
        final int n=110;
        float[] xy=new float[2*(n+3)];
        for (int i=0;i<=n;++i) {
            float y=HIGH*i/n, t=i/9f;
            int k=(int)t;
            float long_=rough(k+200)+(rough(k+201)-rough(k+200))*(t-k);
            xy[2*i]=x+24*y/HIGH-12+long_*7+rough(i+3)*2.6f; xy[2*i+1]=y;
        }
        xy[2*n+2]=width; xy[2*n+3]=HIGH; xy[2*n+4]=width; xy[2*n+5]=0;
        p.shape(xy,0xa8050708);
        for (int i=0;i<=n;++i) xy[2*i]+=8+rough(i+380)*3;
        p.shape(xy,0xf6142427);
        for (int i=0;i<14;++i) {       // dry hairs of the brush that left the edge
            float y=HIGH*(rough(i+500)+1)/2, at=x+24*y/HIGH-12;
            p.line(at-3-4*Math.abs(rough(i+520)),y+3,at+7,y-2,1.6f,0xa8050708);
        }
        p.shape(new float[]{x+44,HIGH*0.66f, width,HIGH*0.93f, width,HIGH, x+44,HIGH},alpha(WINE,0x48));
        for (int i=0;i<260;++i) {
            float gx=x+20+(rough(3*i+1)+1)*(width-x-20)/2, gy=(rough(3*i+2)+1)*HIGH/2, q=0.3f+0.8f*Math.abs(rough(3*i));
            p.box(gx,gy,q*2,q*1.4f,q,i%3==0 ? 0x40000000 : 0x20eae0c6);
        }
        blot(p,x+12,HIGH*0.32f,13,41,0xd0050708);
        blot(p,x+30,HIGH*0.86f,10,57,0xc0050708);
        faded(on,word,76,HIGH*0.5f);
        p.arc(width-40,30,150,70,150,1,0x34f4f1e8);
        p.arc(width-40,30,163,100,70,1,0x22f4f1e8);
        p.arc(x+20,HIGH+30,200,270,80,1,0x26f4f1e8);
        p.line(x+9,-4,x+33,HIGH+4,1.6f,0xd8f4f1e8);
        p.line(x+17,HIGH*0.1f,x+33,HIGH*0.74f,0.8f,0x60f4f1e8);
    }
    /** A great slanted word, barely there, up the side; `x`: the foot of its letters. */
    private static void faded(Painter p,String word,float x,float y) {
        float s=Math.min(96,fit(p,word,96,ITALIC,HIGH*0.9f));
        p.turn(-90,x,y);
        p.text(word,x-p.width(word,s,ITALIC)/2,y,s,ITALIC,0x12f4f1e8);
        p.unclip();
    }

    private void header(Painter p,String title,float x,float right) {
        String t=upper(title);
        float size=fit(p,t,32,HEAVY,right-x-6);
        p.turn(-3,x,56);
        strip(p,x-20,28,Math.min(right-x,p.width(t,size,HEAVY)*0.6f),30,alpha(WINE,0xee),title.hashCode());
        shaded(p,t,x,56,size,HEAVY,WHITE);
        p.line(x-24,64,Math.min(right,x+p.width(t,size,HEAVY)+46),64,1.2f,WHITE);
        p.unclip();
    }

    // Rows.

    private float labelSize(MtPage.Row r) { return r.kind==MtPage.RADIO ? 16 : 18; }

    /** The height of a row; also whether its value goes on a line of its own. */
    private float high(Painter p,MtPage.Row r,float w) {
        if (r.kind==MtPage.HEADING) return 34;
        if (r.kind==MtPage.TEXT) return lines(p,r.label,14,SERIF,w-16).size()*18+10;
        if (r.kind==MtPage.BAR) return 24;
        if (r.kind==MtPage.SLIDER) return 46;
        float h=lines(p,r.label,labelSize(r),BOLD,w-room(p,r,w)).size()*21+9;
        if (!r.value.isEmpty() && below(p,r,w)) h+=23;
        if (!r.sub.isEmpty()) h+=lines(p,r.sub,13,SERIF,w-20).size()*16+2;
        return h;
    }
    private boolean below(Painter p,MtPage.Row r,float w) { return p.width(r.label,labelSize(r),BOLD)+p.width(r.value,15,SERIF)+56>w; }
    /** What the label leaves free at the right. */
    private float room(Painter p,MtPage.Row r,float w) {
        if (r.kind==MtPage.SWITCH) return 76;
        if (r.kind==MtPage.RADIO) return 40;
        if (r.value.isEmpty() || below(p,r,w)) return 0;
        return p.width(r.value,15,SERIF)+48;
    }

    private void valueStrip(Painter p,MtPage.Row r,float right,float y,float most,boolean chosen) {
        float size=fit(p,r.value,15,SERIF,most-34), w=p.width(r.value,size,SERIF)+22;
        boolean choice=r.options!=null;
        float x=right-w-(choice ? 12 : 0);
        strip(p,x,y,w,21,r.enabled ? WHITE : 0xff6d7876,r.label.hashCode()+7);
        p.text(r.value,x+11,y+15.5f,size,SERIF,r.tone==MtPage.MARKED ? 0xff8a1030 : INK);
        if (choice && chosen && r.enabled) {
            p.shape(new float[]{x-13,y+10.5f, x-6,y+5, x-6,y+16},WHITE);
            p.shape(new float[]{right+2,y+10.5f, right-5,y+5, right-5,y+16},WHITE);
        }
    }
    /** A switch: a leaning frame of ink lines; on, it is filled with paper and ticked by a brush. */
    private static void mark(Painter p,float x,float cy,boolean on,boolean enabled) {
        int line=enabled ? WHITE : DIM;
        float[] xy={x+7,cy-8, x+36,cy-9, x+29,cy+8, x,cy+9};
        if (on) {
            p.shape(xy,line);
            p.shape(new float[]{x+8,cy-2, x+16,cy+2, x+31,cy-13, x+44,cy-15, x+18,cy+9, x+12,cy+7},INK);
            p.shape(new float[]{x+11,cy-1, x+16,cy+2, x+34,cy-13, x+40,cy-14, x+17,cy+6},MAGENTA);
        } else {
            p.shape(xy,0x66000000);
            for (int i=0;i<4;++i) p.line(xy[2*i],xy[2*i+1],xy[(2*i+2)%8],xy[(2*i+3)%8],1.4f,line);
        }
    }

    private void row(Painter p,MtPage.Row r,int index,float left,float y,float w,float h,boolean chosen) {
        int ink=!r.enabled ? DIM : WHITE;
        float right=left+w;
        if (r.kind==MtPage.HEADING) {
            String t=r.label;
            float size=fit(p,t,19,ITALIC,w);
            p.turn(-2,left,y+22);
            shaded(p,t,left-6,y+24,size,ITALIC,PALE);
            p.line(left-22,y+30,Math.min(right,left+p.width(t,size,ITALIC)+60),y+30,1,0xb0f4f1e8);
            p.unclip();
            return;
        }
        if (r.kind==MtPage.TEXT) {
            int color=r.tone==MtPage.WARN ? ROSE : r.tone==MtPage.GOOD ? TEAL : PALE;
            if (chosen) p.shape(new float[]{left-12,y+5, left-6,y+5, left-9,y+h-4, left-14,y+h-4},MAGENTA);
            float ty=y+17;
            for (String l:lines(p,r.label,14,SERIF,w-16)) {
                if (ty>viewTop-4 && ty<viewTop+viewHigh+20) p.text(l,left,ty,14,SERIF,color);
                ty+=18;
            }
            return;
        }
        if (r.kind==MtPage.BAR) {
            stroke(p,left,y+7,w-60,9,0x40f4f1e8,5);
            if (r.at>0) stroke(p,left,y+7,Math.max(8,(w-60)*r.at),9,MAGENTA,5);
            String t=r.at<0 ? "..." : Math.round(r.at*100)+" %";
            p.text(t,right-p.width(t,15,BOLD),y+17,15,BOLD,WHITE);
            return;
        }
        if (r.kind==MtPage.SLIDER) {
            shaded(p,r.label,left,y+18,fit(p,r.label,18,BOLD,w-90),BOLD,ink);
            if (!r.value.isEmpty()) valueStrip(p,r,right,y+2,90,false);
            trackX=left+4; trackW=w-20;
            stroke(p,trackX,y+29,trackW,8,0x50f4f1e8,9);
            stroke(p,trackX,y+28,Math.max(6,trackW*r.at),10,r.enabled ? (chosen ? WHITE : MAGENTA) : DIM,9);
            float kx=trackX+trackW*r.at;
            diamond(p,kx,y+33,11,INK);
            diamond(p,kx,y+33,8,ink);
            return;
        }
        float ty=y+20;
        float size=labelSize(r);
        for (String l:lines(p,r.label,size,BOLD,w-room(p,r,w))) { shaded(p,l,left,ty,size,BOLD,ink); ty+=21; }
        if (r.kind==MtPage.SWITCH) mark(p,right-44,y+15,r.on,r.enabled);
        else if (r.kind==MtPage.RADIO) { diamond(p,right-14,y+15,9,r.on ? WHITE : 0x60f4f1e8); diamond(p,right-14,y+15,r.on ? 4.5f : 6.5f,r.on ? MAGENTA : DEEPER); }
        else if (!r.value.isEmpty()) {
            if (below(p,r,w)) { valueStrip(p,r,right,ty-14,w-8,chosen); ty+=23; }
            else valueStrip(p,r,right,y+5,w*0.6f,chosen);
        }
        if (!r.sub.isEmpty()) {
            float sy=ty-7;
            for (String l:lines(p,r.sub,13,SERIF,w-20)) p.text(l,left+6,sy+=16,13,SERIF,r.tone==MtPage.WARN ? ROSE : PALE);
        }
        if (!chosen) p.line(left-8,y+h-1,right-w*0.16f,y+h-1,0.7f,0x22f4f1e8);
    }

    /** The brush behind the chosen row, on its way there from the row chosen before. */
    private float brush(float y,long now) {
        if (brushY<0) { brushY=brushFrom=y; jumped=0; }
        else if (Math.abs(y-brushY)>0.5f) {
            float t=Math.min(1,(now-jumped)/(float)JUMP_MS);
            brushFrom=brushFrom+(brushY-brushFrom)*t; brushY=y; jumped=now;
        }
        float t=Math.min(1,(now-jumped)/(float)JUMP_MS), e=1-(1-t)*(1-t);
        return brushFrom+(brushY-brushFrom)*e;
    }
    private void brushStroke(Painter p,float x,float y,float w,float h,int seed) {
        stroke(p,x+3,y+3,w,h,0x70000000,seed);
        stroke(p,x,y,w,h,MAGENTA,seed);
        diamond(p,x+8,y+h/2,6,WHITE);
    }

    // The forms.

    private void sheet(Painter p,MtPage s,float in,long now) {
        boolean full=s.form==MtPage.FULL;
        float sw=full ? Math.min(width-260,600) : sheetWidth(s,width);
        float x=full ? 0 : sw*in-sw;       // the sheet comes in from the left
        float left=full ? 58 : x+38, w=full ? sw : sw-92;

        // The help line's height first: the rows end above it.
        MtPage.Row chosen=chosen();
        String help=chosen==null ? "" : chosen.help;
        float helpWide=width-250, helpSize=15;
        List<String> helps=help.isEmpty() ? new ArrayList<>() : lines(p,help,helpSize,SERIF,helpWide);
        if (helps.size()>3) { helpSize=13; helps=lines(p,help,helpSize,SERIF,helpWide); }
        bandHigh=help.isEmpty() ? 38 : Math.max(58,helps.size()*(helpSize+4)+22);
        final float band=foot(p,s,helpSize,helpWide); // the rows' room does not change with the chosen row's help

        if (full) {
            p.fade(0,0,width,HIGH,DEEP,DEEPER);
            p.shape(new float[]{width*0.62f,0, width,0, width,HIGH, width*0.8f,HIGH},alpha(WINE,0x70));
            grain(p,HIGH*width/WIDTH>HIGH ? HIGH : HIGH);
            faded(p,"Metaphor",width-20,HIGH*0.5f);
            blot(p,width-150,HIGH-130,46,23,0x60000000);
            float cx=width-170, cy=150;
            sun(p,cx,cy,44,0x90f4f1e8);
            p.arc(cx,cy,92,0,360,1,0x40f4f1e8);
            p.arc(cx,cy,150,30,220,1,0x30f4f1e8);
            p.arc(cx,cy,166,60,90,1,0x24f4f1e8);
            p.line(width*0.55f,HIGH+10,width+10,HIGH*0.2f,1,0x20f4f1e8);
            p.line(width*0.68f,-10,width*0.9f,HIGH+10,1.4f,0x50f4f1e8);
        } else sheetGround(p,x+sw,"Metaphor");
        String title=s.title;
        if (full) {
            float size=fit(p,title,46,ITALIC,sw);
            p.turn(-3,left,60);
            strip(p,left-70,30,260,34,alpha(MAGENTA,0xe6),3);
            shaded(p,title,left-4,62,size,ITALIC,WHITE);
            p.line(left-30,72,left+p.width(title,size,ITALIC)+60,72,1.2f,WHITE);
            p.unclip();
        } else header(p,title,left-14,x+sw-44);

        float top=full ? 88 : 80;
        float actionsHigh=s.actions.isEmpty() ? 0 : actionLines(p,s,w)*34+10;
        float bottom=HIGH-band-actionsHigh;
        viewTop=top; viewHigh=bottom-top;
        int n=s.rows.size();
        tops=new float[n]; heights=new float[n];
        float total=0;
        for (int i=0;i<n;++i) { tops[i]=total; heights[i]=high(p,s.rows.get(i),w); total+=heights[i]+3; }
        most=Math.max(0,total-viewHigh);
        if (selected<0 || selected>=count(s)) first();
        else if (!does(item(s,selected)) && !lengthy(selected)) {   // it was a row to work, now it is a state
            int to=selected;
            while (to<count(s) && !stop(to)) ++to;
            if (to>=count(s)) for (to=selected;to>=0 && !stop(to);) --to;
            if (to>=0) { selected=to; follow=true; } else first();
        }
        if (follow && selected>=0 && selected<n) {
            // Bring the chosen row into view, with the heading above it.
            float from=tops[selected], to=from+heights[selected];
            if (selected>0 && s.rows.get(selected-1).kind==MtPage.HEADING) from=tops[selected-1];
            int above=selected;   // and the texts that lead to it, when there is room
            while (above>0 && !stop(above-1)) --above;
            if (to-tops[above]<=viewHigh) from=tops[above];
            if (heights[selected]>viewHigh) scroll=tops[selected];
            else if (from<scroll) scroll=from;
            else if (to>scroll+viewHigh) scroll=to-viewHigh;
        }
        follow=false;
        scroll=Math.max(0,Math.min(most,scroll));

        p.clip(full ? 0 : x,top-2,full ? width : sw-8,viewHigh+4);
        if (selected>=0 && selected<n) {
            MtPage.Row r=s.rows.get(selected);
            float by=brush(tops[selected],now)-scroll+top;
            if (r.kind!=MtPage.TEXT) {
                float bh=r.kind==MtPage.SLIDER ? 24 : Math.min(30,heights[selected]);
                brushStroke(p,left-28,by,w+38,bh,r.label.hashCode());
            }
        }
        for (int i=0;i<n;++i) {
            float y=top+tops[i]-scroll;
            if (y+heights[i]<top || y>bottom) continue;
            row(p,s.rows.get(i),i,left,y,w,heights[i],i==selected);
            if (does(s.rows.get(i)) || lengthy(i)) hits.add(new Hit(left-28,Math.max(top,y),w+38,Math.min(y+heights[i],bottom)-Math.max(top,y),i,0));
            MtPage.Row r=s.rows.get(i);
            if (r.options!=null && y>=top-4) hits.add(new Hit(left+w-64,y,74,30,i,1));
            if (r.slide!=null && y+22>=top && y+22<bottom) hits.add(new Hit(left-6,y+22,w+10,26,i,2));
        }
        p.unclip();
        if (scroll>1) p.shape(new float[]{left+w/2-8,top+1, left+w/2,top-6, left+w/2+8,top+1},PALE);
        if (most-scroll>1) p.shape(new float[]{left+w/2-8,bottom+1, left+w/2,bottom+8, left+w/2+8,bottom+1},PALE);
        if (most>0) {
            float bx=left+w+17, bh=viewHigh*viewHigh/total;
            p.line(bx,top,bx,bottom,0.8f,0x50f4f1e8);
            p.line(bx,top+(viewHigh-bh)*scroll/most,bx,top+(viewHigh-bh)*scroll/most+bh,3.5f,WHITE);
        }
        if (!s.actions.isEmpty()) actions(p,s,left,left+w,bottom+10,now);
        helpBand(p,s,helps,helpSize,in);
    }

    private final java.util.Map<String,Integer> helpLines=new java.util.HashMap<>();
    private float helpLinesAt;
    /** The room for the help line below the rows: two lines; on a page with buttons, which stand right above it, as many as the
     *  longest help of its rows takes. */
    private float foot(Painter p,MtPage s,float size,float wide) {
        int most=2;
        if (helpLinesAt!=wide || helpLines.size()>200) { helpLines.clear(); helpLinesAt=wide; }
        if (!s.actions.isEmpty()) for (MtPage.Row r:s.rows) if (!r.help.isEmpty())
            most=Math.max(most,helpLines.computeIfAbsent(r.help,h -> lines(p,h,size,SERIF,wide).size()));
        return most==2 ? 58 : most*(size+4)+22;
    }

    private float actionWidth(Painter p,MtPage.Row r,float w) { return Math.min(w,p.width(r.label,19,BOLD)+44); }
    private int actionLines(Painter p,MtPage s,float w) {
        int lines=1; float used=0;
        for (MtPage.Row r:s.actions) {
            float a=actionWidth(p,r,w);
            if (used>0 && used+a>w+8) { ++lines; used=0; }
            used+=a+8;
        }
        return lines;
    }
    /** The buttons, side by side at the foot of the sheet, the last at the right. */
    private void actions(Painter p,MtPage s,float left,float right,float y,long now) {
        float w=right-left;
        List<List<Integer>> lines=new ArrayList<>();
        List<Integer> line=new ArrayList<>(); float used=0;
        for (int i=0;i<s.actions.size();++i) {
            float a=actionWidth(p,s.actions.get(i),w);
            if (used>0 && used+a>w+8) { lines.add(line); line=new ArrayList<>(); used=0; }
            line.add(i); used+=a+8;
        }
        lines.add(line);
        p.line(left-24,y-5,right+20,y-5,0.8f,0x80f4f1e8);
        for (List<Integer> one:lines) {
            float x=right+8;
            for (int k=one.size()-1;k>=0;--k) x-=actionWidth(p,s.actions.get(one.get(k)),w)+8;
            x+=8;
            for (int i:one) {
                MtPage.Row r=s.actions.get(i);
                float a=actionWidth(p,r,w), size=fit(p,r.label,19,BOLD,a-30);
                int item=s.rows.size()+i;
                if (item==selected) brushStroke(p,x-4,y+1,a+6,28,r.label.hashCode());
                else p.line(x+10,y+27,x+a-10,y+27,1,0x80f4f1e8);
                shaded(p,r.label,x+(a-p.width(r.label,size,BOLD))/2+4,y+22,size,BOLD,r.enabled ? WHITE : DIM);
                hits.add(new Hit(x-4,y-2,a+8,34,item,0));
                x+=a+8;
            }
            y+=34;
        }
    }

    /** The game's help line: a dark band across the screen's foot with what the chosen entry is for, and the buttons. */
    private void helpBand(Painter p,MtPage s,List<String> helps,float size,float in) {
        float y=HIGH-bandHigh+(1-in)*bandHigh;
        float solid=s.form==MtPage.FULL ? width-200 : width;
        p.fade(0,y-14,width,14,0x00050708,0xd0050708);
        p.box(0,y,width,HIGH-y,0,0xee070a0c);
        p.line(-4,y+3,solid*0.72f,y+2,0.8f,0xc0f4f1e8);
        p.line(solid*0.2f,HIGH-6,width+4,HIGH-7,0.8f,0x90f4f1e8);
        float ty=y+(bandHigh-helps.size()*(size+4))/2+size;
        for (String l:helps) { p.text(l,30,ty,size,SERIF,WHITE); ty+=size+4; }
        float right=width-22;
        right=prompt(p,backKey,"Back",right,HIGH-16);
        right=prompt(p,confirmKey,"Select",right,HIGH-16);
        MtPage.Row r=chosen();
        if (r!=null && (r.options!=null || r.slide!=null)) prompt(p,"< >","Change",right,HIGH-16);
    }
    /** A button and its use, as the game's prompts at the lower right. */
    private static float prompt(Painter p,String key,String use,float right,float y) {
        float uw=p.width(use,14,SERIF), kw=Math.max(18,p.width(key,12,BOLD)+10), x=right-uw;
        p.text(use,x,y,14,SERIF,WHITE);
        x-=kw+5;
        p.box(x,y-13,kw,17,8.5f,WHITE);
        p.text(key,x+(kw-p.width(key,12,BOLD))/2,y,12,BOLD,INK);
        return x-16;
    }

    /** A message: the screen darkened, fine circles, the words in the middle, the answers side by side on brushes. */
    private void window(Painter p,MtPage s,float in,long now) {
        float cx=width/2, cy=HIGH/2;
        p.box(0,0,width,HIGH,0,alpha(0x05080a,(int)(0xd2*in)));
        p.arc(cx,cy,232,0,360,1,0x22f4f1e8);
        p.arc(cx,cy,190,20,130,1,0x28f4f1e8);
        p.arc(cx,cy,190,200,130,1,0x28f4f1e8);
        p.arc(cx,cy,262,150,70,1,0x1cf4f1e8);
        p.line(cx-250,cy+210,cx+210,cy-230,0.8f,0x22f4f1e8);
        p.line(cx-330,cy-20,cx-250,cy-20,0.8f,0x40f4f1e8);
        p.line(cx+250,cy+20,cx+340,cy+20,0.8f,0x40f4f1e8);
        blot(p,cx+262,cy+142,16,77,0x80000000);

        final float wide=580;
        String text=s.message;
        float size=19;
        List<String> body=lines(p,text,size,SERIF,wide);
        if (body.size()>10) { size=15; body=lines(p,text,size,SERIF,wide); }
        float lineHigh=size+7;
        float titleHigh=s.title.isEmpty() ? 0 : 56;
        float actionsHigh=actionLines(p,s,wide)*34;
        float room=HIGH-70-titleHigh-actionsHigh;
        float textHigh=body.size()*lineHigh, view=Math.min(textHigh,room);
        most=Math.max(0,textHigh-view);
        scroll=Math.max(0,Math.min(most,scroll));
        viewTop=0; viewHigh=view; tops=new float[0]; heights=new float[0];
        float y=cy-(titleHigh+view+34+actionsHigh)/2;
        if (!s.title.isEmpty()) {
            float ts=fit(p,s.title,30,ITALIC,wide);
            float tw=p.width(s.title,ts,ITALIC);
            p.turn(-2,cx,y+30);
            strip(p,cx-tw/2-30,y+8,tw*0.55f+30,28,alpha(WINE,0xee),s.title.hashCode());
            shaded(p,s.title,cx-tw/2,y+32,ts,ITALIC,WHITE);
            p.line(cx-tw/2-50,y+41,cx+tw/2+50,y+41,1,WHITE);
            p.unclip();
            y+=titleHigh;
        }
        p.clip(0,y,width,view+4);
        float ty=y+size-scroll;
        for (String l:body) {
            p.text(l,cx-p.width(l,size,SERIF)/2,ty,size,SERIF,WHITE);
            ty+=lineHigh;
        }
        p.unclip();
        if (most-scroll>1) p.shape(new float[]{cx-8,y+view+5, cx,y+view+12, cx+8,y+view+5},PALE);
        y+=view+34;
        if (selected<0 || selected>=count(s)) first();
        float total=-70;
        for (MtPage.Row r:s.actions) total+=actionWidth(p,r,wide)+70;
        if (total<=wide) {
            float x=cx-total/2+4;
            for (int i=0;i<s.actions.size();++i) {
                MtPage.Row r=s.actions.get(i);
                float a=actionWidth(p,r,wide);
                int item=s.rows.size()+i;
                float bw=Math.max(150,a+70);
                if (item==selected) brushStroke(p,x+a/2+4-bw/2,y,bw,30,r.label.hashCode());
                shaded(p,r.label,x+(a-p.width(r.label,19,BOLD))/2+4,y+22,19,BOLD,r.enabled ? WHITE : DIM);
                hits.add(new Hit(x-10,y-8,a+20,46,item,0));
                x+=a+70;
            }
        } else actions(p,s,cx-wide/2,cx+wide/2,y,now);
    }
}
