// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

import static com.ducvd89.metaphor.GuideArt.*;

/** The second screen's pages, laid out and drawn without Android's classes: GuideScreen draws them on a Canvas, the
 *  test on the computer draws them into pictures. Sizes are in units of a page 620 wide and 540 high. The design
 *  follows the game's own screens (slanted serif date over torn white strips, magenta brush strips, black ink boxes
 *  with thin white lines past their corners, fine arcs); every shape is drawn here, nothing is taken from the game. */
final class GuidePages {
    static final int HEAVY=3;              // numerals and headings: wide and heavy
    static final int SERIF=0, BOLD=1, ITALIC=2;
    /** What a page is drawn with. y of text is its base line. */
    interface Painter {
        /** The page's ground: a painter that can keeps it as a picture, made once for each key. */
        default void backdrop(String key,float height,java.util.function.Consumer<Painter> art) { art.accept(this); }
        void box(float x,float y,float w,float h,float round,int color);
        void shape(float[] xy,int color);
        void fade(float x,float y,float w,float h,int top,int bottom);
        void line(float x1,float y1,float x2,float y2,float width,int color);
        void arc(float cx,float cy,float radius,float from,float sweep,float width,int color);
        void text(String text,float x,float y,float size,int font,int color);
        float width(String text,float size,int font);
        void clip(float x,float y,float w,float h);
        void turn(float degrees,float cx,float cy);    // until unclip
        void unclip();
    }
    /** A painter that also keeps pictures, painted once and then moved about: what the moves are made of (GuideStage). */
    interface Pictures extends Painter {
        boolean has(String key);
        /** Paints a picture of w by h units, its corner at 0,0; `fine` 1: at the screen's own points. One of that key is
         *  painted over. */
        void paint(String key,float w,float h,float fine,java.util.function.Consumer<Painter> art);
        void rename(String from,String to);
        void drop(String key);
        /** Draws it with its corner at x,y, `sx` and `sy` times as large; `alpha` 0 to 1. */
        void put(String key,float x,float y,float sx,float sy,float alpha);
        /** Only its part u,v,w,h, there where it lies in a picture whose corner is at x,y. */
        void part(String key,float u,float v,float w,float h,float x,float y,float alpha);
    }
    static final int INK=0xff0b0e10, VEIL=0xd90a0d0f, WHITE=0xfff4f1e8, PALE=0xffc9c6bb, DIM=0xff8a938f,
        MAGENTA=0xffd92f52, ROSE=0xffff7d92, TEAL=0xff6fc3ad, GOLD=0xffe4c27a, DEEP=0xff1c3436, DEEPER=0xff0e191d, WINE=0xff6b2744;
    static final float WIDTH=620;

    /** Something that can be tapped. */
    static final class Hit {
        final float x,y,w,h; final String action;
        Hit(float x,float y,float w,float h,String action) { this.x=x; this.y=y; this.w=w; this.h=h; this.action=action; }
    }

    // What is shown.
    GuideBook book;
    GuideData.State state=new GuideData.State();
    Map<String,GuideData.Enemy> enemies=new LinkedHashMap<>();
    List<String> weekdays=new ArrayList<>();  // the game's words, in its order
    final Set<String> done=new HashSet<>();
    String note="";                       // what the preparing of the guide says
    boolean busy;
    int place=0;                          // the entry last looked at, where the guide opens when the date is not known
    private int browsing=-1;              // the entry looked at by hand; -1: the game's date
    private float scroll, most, fightScroll, fightMost;
    final List<Hit> hits=new ArrayList<>();   // on the day's page

    // ---------------------------------------------------------------- what moves (drawn by GuideStage over the kept page)
    /** An HP bar whose colour is drawn over the page, so that it can shrink without the page being painted again. */
    static final class Bar { float x,y,w,h; GuideData.Foe foe; }
    final List<Bar> bars=new ArrayList<>();
    /** The new stroke through a ticked task: x, y, length for each of its lines. */
    final List<float[]> strikes=new ArrayList<>();
    boolean dateless;                             // the date is still on its way to its place
    boolean apart;                                // bars and the new stroke are not drawn with the page but only noted
    float trailAt=1, strikeAt=1;                  // how far the HP trail has drawn in, and the newest stroke through a task
    String struck="";
    final Map<GuideData.Foe,Integer> trail=new java.util.IdentityHashMap<>();   // HP before the last blow
    /** The enemies of the fight, the last ones known: they stay while the page leaves. */
    List<GuideData.Foe> foes=new ArrayList<>();
    float aim=-1;                                 // where the list has to go to show the present time of day; -1: stay
    private boolean toNow=true;

    void state(GuideData.State s) {
        if (s.date!=state.date && s.date>=0) { browsing=-1; scroll=0; toNow=true; }
        else if (s.timeAt!=state.timeAt && browsing<0) toNow=true;
        trail.clear();
        if (!s.foes.isEmpty()) {
            for (int i=0;i<Math.min(s.foes.size(),foes.size());++i) {
                GuideData.Foe was=foes.get(i), is=s.foes.get(i);
                if (was.id.equals(is.id) && was.hp>Math.max(0,is.hp)) trail.put(is,was.hp);
            }
            if (foes.size()!=s.foes.size()) fightScroll=0;
            foes=s.foes;
        }
        state=s;
    }
    /** The HP the bar still shows behind what is left, sliding down to it. */
    float trailing(GuideData.Foe f) {
        Integer was=trail.get(f);
        float is=f.alive ? Math.max(0,f.hp) : 0;
        return was==null || trailAt>=1 ? is : is+(was-is)*(1-GuideArt.ease(trailAt));
    }
    /** The day follows the game; false while another one is read by hand. */
    boolean following() { return browsing<0; }
    int looked() { return browsing; }
    /** A finger drawn across the page: the day before or after. */
    String swipe(boolean forward) {
        String action=forward ? "next" : "previous";
        for (Hit h:hits) if (h.action.equals(action)) return tap(h.x+h.w/2,h.y+h.h/2);
        return null;
    }
    float scrolled() { return scroll; }
    void scrollBy(float units) { scroll=Math.max(0,Math.min(most,scroll+units)); aim=-1; }
    void scrollFight(float units) { fightScroll=Math.max(0,Math.min(fightMost,fightScroll+units)); }

    /** The action of what is at the point, or null. The pages' own actions are carried out here. */
    String tap(float x,float y) {
        for (int i=hits.size()-1;i>=0;--i) {
            Hit h=hits.get(i);
            if (x<h.x || y<h.y || x>h.x+h.w || y>h.y+h.h) continue;
            String a=h.action;
            if (a.equals("today")) { browsing=-1; scroll=0; toNow=true; }
            else if (a.equals("previous") || a.equals("next")) {
                browsing=place=at(place+(a.equals("next") ? 1 : -1));
                scroll=0; aim=-1;
            } else if (a.startsWith("tick ")) {
                String k=a.substring(5);
                if (!done.remove(k)) { done.add(k); struck=k; strikeAt=0; }
                return "ticked";
            }
            return a;
        }
        return null;
    }
    private int at(int i) { return book==null ? 0 : Math.max(0,Math.min(book.entries.size()-1,i)); }

    static String key(GuideBook.Entry e,GuideBook.Action a) { return e.key+"#"+Integer.toHexString(a.text.hashCode()); }

    static List<String> wrap(Painter p,String text,float size,int font,float width) {
        List<String> out=new ArrayList<>();
        StringBuilder line=new StringBuilder();
        for (String word:text.split(" ")) {
            String longer=line.length()==0 ? word : line+" "+word;
            if (p.width(longer,size,font)<=width) { line.setLength(0); line.append(longer); continue; }
            if (line.length()>0) out.add(line.toString());
            while (p.width(word,size,font)>width && word.length()>1) {
                int n=word.length();
                while (n>1 && p.width(word.substring(0,n),size,font)>width) --n;
                out.add(word.substring(0,n)); word=word.substring(n);
            }
            line.setLength(0); line.append(word);
        }
        if (line.length()>0) out.add(line.toString());
        return out;
    }

    /** The ground of every page, painted: teal and ink laid on with a dry broad brush, a torn piece of wine paper and
     *  one of old parchment with engraved lines, fine arcs, ink. */
    static void ground(Painter p,float height) {
        p.fade(0,0,WIDTH,height,DEEP,DEEPER);
        int[] paints={0x1a4f8a80,0x2a050809,0x143f7d76,0x30040707,0x10a9c9b8,0x22091214};
        for (int i=0;i<26;++i) {
            float x=(rough(11*i+1)+1)*WIDTH/2-150, y=(rough(11*i+2)+1)*height/2;
            dry(p,x,y,190+170*Math.abs(rough(11*i+3)),34+46*Math.abs(rough(11*i+4)),-24+rough(11*i+5)*9,paints[i%paints.length],100+i);
        }
        // torn wine paper in the lower left, its edge pale where the fibres show
        torn(p,new float[]{-8,height*0.82f, WIDTH*0.24f,height+8},0xffb8ab97,7,-8,height+8);
        torn(p,new float[]{-8,height*0.834f, WIDTH*0.228f,height+8},0xf2451a2e,7,-8,height+8);
        // a scrap of parchment in the upper right, engraved
        torn(p,new float[]{WIDTH*0.60f,-8, WIDTH+8,height*0.36f},0x24eae0c6,91,WIDTH+8,-8);
        for (int i=0;i<34;++i) p.line(WIDTH*0.66f+i*7,-4,WIDTH*0.66f+i*7+54,height*0.30f,0.6f,0x1ceae0c6);
        dry(p,-60,height*0.93f,330,30,-13,0x50040707,7);
        grain(p,height);
        blot(p,WIDTH-54,height-40,34,5,0x55000000);
        blot(p,14,76,22,23,0x40000000);
        p.line(-10,height*0.86f,WIDTH*0.7f,height*0.18f,1,0x16f4f1e8);
        p.line(WIDTH*0.6f,height+10,WIDTH+10,height*0.3f,1,0x16f4f1e8);
    }
    /** The fine compass arcs. */
    private static void arcs(Painter p,float height) {
        float cx=WIDTH-92, cy=92;
        p.arc(cx,cy,150,20,200,1,0x40f4f1e8);
        p.arc(cx,cy,164,55,95,1,0x30f4f1e8);
        p.arc(cx,cy,238,95,60,1,0x26f4f1e8);
        for (int i=0;i<24;++i) {
            double a=Math.toRadians(62+i*4);
            p.line(cx+(float)Math.cos(a)*165,cy+(float)Math.sin(a)*165,cx+(float)Math.cos(a)*(i%5==0 ? 178 : 171),cy+(float)Math.sin(a)*(i%5==0 ? 178 : 171),1,0x38f4f1e8);
        }
        p.arc(-30,height+40,190,270,90,1,0x33f4f1e8);
    }
    /** The great faded word at the edge, where no text runs. */
    private static void faded(Painter p,float height,String word) {
        p.turn(-90,WIDTH-6,height*0.52f);
        float s=100;
        p.text(word,WIDTH-6-p.width(word,s,HEAVY)/2,height*0.52f,s,HEAVY,0x10f4f1e8);
        p.unclip();
    }
    /** Text with its shadow, as the game's numbers stand. */
    static void shaded(Painter p,String t,float x,float y,float size,int font,int color) {
        p.text(t,x+size*0.04f,y+size*0.05f,size,font,0xb0000000);
        p.text(t,x,y,size,font,color);
    }
    /** An entry of a menu: the chosen one on a magenta brush stroke. */
    private float entry(Painter p,String label,float cx,float y,float size,boolean chosen,String action) {
        float w=p.width(label,size,BOLD);
        if (chosen) stroke(p,cx-w/2-28,y-size*0.95f,w+56,size*1.35f,MAGENTA,label.hashCode());
        shaded(p,label,cx-w/2,y,size,BOLD,WHITE);
        if (!chosen) p.line(cx-w/2-30,y+8,cx+w/2+30,y+8,1,0x80f4f1e8);
        hits.add(new Hit(cx-w/2-34,y-size-10,w+68,size+26,action));
        return y+size+30;
    }

    /** The date as the game's field screen has it, its right edge at `right`: month small, day great. */
    static void numerals(Painter p,float right,float top,float scale,int date) {
        String month=String.format(Locale.ROOT,"%02d.",date/100), day=String.format(Locale.ROOT,"%02d",date%100);
        float big=92*scale, small=42*scale;
        float dw=p.width(day,big,HEAVY), mw=p.width(month,small,HEAVY), y=top+big*0.84f, mx=right-dw-mw+10*scale;
        p.turn(-6,right-(dw+mw)/2,y-big*0.3f);
        shaded(p,day,right-dw,y,big,HEAVY,WHITE);
        p.text(month,mx+3*scale,y+9*scale,small,HEAVY,INK);
        p.text(month,mx,y+6*scale,small,HEAVY,WHITE);
        p.unclip();
    }
    /** The words of the day on torn strips laid across the date's foot; "" for none. */
    static void weekday(Painter p,float right,float top,float scale,String word) {
        if (!word.isEmpty()) onStrip(p,word,right-4*scale,top+(92*0.84f+6)*scale,19*scale,-3,7);
    }
    static void time(Painter p,float right,float top,float scale,String word,boolean first) {
        if (!word.isEmpty()) onStrip(p,word,right-20*scale,top+(92*0.84f+6)*scale+(first ? 0 : 19*1.4f*scale+1),24*scale,-2,31);
    }
    /** The word for a date's day of the week in the game's calendar. */
    String weekday(int date) {
        int i=GuideShow.weekday(date);
        if (i>=0 && i<weekdays.size()) return weekdays.get(i);
        return date==state.date && !state.weekday.matches("-?\\d+") ? state.weekday : "";
    }
    String time() { return state.time.matches("-?\\d+") ? "" : state.time; }
    private static float onStrip(Painter p,String word,float right,float y,float size,float turn,int seed) {
        float w=p.width(word,size,SERIF)+size*1.8f;
        p.turn(turn,right-w/2,y+size*0.7f);
        strip(p,right-w,y,w,size*1.4f,WHITE,seed);
        p.text(word,right-w+size*0.9f,y+size*1.05f,size,SERIF,INK);
        p.unclip();
        return y+size*1.4f+1;
    }

    // ---------------------------------------------------------------- the pages

    void draw(Painter p,float height,int page) {
        p.backdrop("ground",height,q -> { ground(q,height); arcs(q,height); });
        if (page==GuideShow.FIGHT) battle(p,height);
        else { hits.clear(); if (book==null) none(p,height); else day(p,height); }
    }

    /** There is no guide yet: how to get one. */
    private void none(Painter p,float height) {
        most=scroll=0; aim=-1;
        float cx=WIDTH/2;
        faded(p,height,"Memorandum");
        if (state.date>=0) { numerals(p,WIDTH-24,4,0.8f,state.date); weekday(p,WIDTH-24,4,0.8f,weekday(state.date)); }
        p.turn(-5,cx,190);
        shaded(p,"The Traveller's",cx-p.width("The Traveller's",32,HEAVY)/2-20,152,32,HEAVY,WHITE);
        shaded(p,"Memorandum",cx-p.width("Memorandum",58,HEAVY)/2,218,58,HEAVY,WHITE);
        p.unclip();
        stroke(p,cx-190,236,370,12,alpha(MAGENTA,0xee),17);
        if (busy) { float y=286; for (String l:wrap(p,note,22,SERIF,480)) p.text(l,cx-p.width(l,22,SERIF)/2,y+=32,22,SERIF,PALE); return; }
        float y=entry(p,"Prepare the guide",cx,330,31,true,"prepare");
        entry(p,"Import a guide file",cx,y+2,24,false,"import");
        float ny=y+38;
        String words=note.isEmpty() ? "The walkthrough on powerpyx.com is read once and kept on this device only. A fight's enemies show here without it." : note;
        for (String l:wrap(p,words,17,SERIF,470)) p.text(l,cx-p.width(l,17,SERIF)/2,ny+=24,17,SERIF,note.isEmpty() ? PALE : ROSE);
    }

    /** A small ink mark at the edge, to turn by hand. */
    private void mark(Painter p,String label,float right,float y,String action) {
        float w=p.width(label,17,BOLD);
        stroke(p,right-w-22,y-19,w+16,26,INK,label.hashCode());
        p.text(label,right-w-14,y,17,BOLD,WHITE);
        hits.add(new Hit(right-w-40,y-34,w+52,48,action));
    }

    /** When a part of the guide's day begins, as a place in the game's times (0 dawn to 6 midnight); -1: it does not say. */
    static int begins(String time) {
        String t=time.toLowerCase(Locale.ROOT);
        return t.contains("midnight") || t.contains("late night") ? 6 : t.contains("night") ? 5 : t.contains("evening") || t.contains("dusk") ? 4
            : t.contains("noon") && !t.contains("forenoon") || t.contains("day") ? 3 : t.contains("forenoon") || t.contains("late morning") ? 2
            : t.contains("dawn") || t.contains("early") ? 0 : t.contains("morning") ? 1 : -1;
    }
    /** The part of the day it is now in the game; -1 when the guide does not tell parts or the time is not known. */
    static int present(GuideBook.Entry e,int timeAt) {
        int now=-1, first=-1;
        boolean evening=false;
        for (GuideBook.Period q:e.periods) evening|=begins(q.time)==4;
        for (int i=0;i<e.periods.size() && timeAt>=0;++i) {
            int b=begins(e.periods.get(i).time);
            if (b<0) continue;
            if (b==5 && !evening) b=4;                 // a guide that knows only day and night: the evening is the night's
            if (first<0) first=i;
            if (b<=timeAt) now=i;
        }
        return now<0 ? first : now;
    }

    private void day(Painter p,float height) {
        int today=state.date>=0 ? book.find(state.date) : -1;
        int at=browsing>=0 ? at(browsing) : today>=0 ? today : at(place);
        place=at;
        GuideBook.Entry e=book.entries.get(at);
        boolean live=browsing<0 && today>=0, within=live && state.date>=e.from && state.date<=e.to;
        // The banner: what comes first of what is left to do.
        GuideBook.Action next=null;
        int left=0;
        for (GuideBook.Period period:e.periods) for (GuideBook.Action a:period.actions) if (!done.contains(key(e,a))) { ++left; if (next==null) next=a; }
        String head=within ? "TODAY'S TASK" : live ? "STILL TO DO" : today<0 ? "THE GUIDE" : "ANOTHER DAY";
        p.turn(-3,120,34);
        shaded(p,head,20,40,23,HEAVY,WHITE);
        p.line(12,48,20+p.width(head,23,HEAVY)+40,48,1,0xd0f4f1e8);
        String banner=next==null ? "Everything is done." : next.highlight.isEmpty() ? next.text : next.highlight.get(0).replaceAll("^\\(|\\)$","");
        List<String> lines=wrap(p,banner,22,BOLD,310);
        float by=58;
        for (int i=0;i<Math.min(2,lines.size());++i,by+=34) {
            String l=lines.get(i)+(i==1 && lines.size()>2 ? "..." : "");
            strip(p,14+i*8,by,p.width(l,22,BOLD)+34,32,live ? MAGENTA : INK,41+i);
            p.text(l,31+i*8,by+23,22,BOLD,WHITE);
        }
        // Which day this is to the game's.
        String about=browsing>=0 && today>=0 ? "the game is on "+GuideBook.shown(state.date) : today<0 ? "waiting for the game's date"
            : !within ? "nothing new since "+GuideBook.shown(e.to) : left>1 ? "and "+(left-1)+" more" : "";
        if (!about.isEmpty()) p.text(about,32,by+18,16,ITALIC,PALE);
        p.unclip();
        int shown=live ? state.date : e.from;
        String weekday=weekday(shown);
        if (!dateless) {
            numerals(p,DATE_RIGHT,DATE_TOP,1,shown);
            weekday(p,DATE_RIGHT,DATE_TOP,1,weekday);
            if (live) time(p,DATE_RIGHT,DATE_TOP,1,time(),weekday.isEmpty());
        }
        sun(p,WIDTH-44,161,11,0xd0f4f1e8);
        if (e.to!=e.from) {
            String to=live && within && state.date!=e.from ? GuideBook.shown(e.from)+" to "+GuideBook.shown(e.to) : "until "+GuideBook.shown(e.to);
            p.text(to,WIDTH-64-p.width(to,17,ITALIC),166,17,ITALIC,PALE);
        }
        // The entries, as in a memorandum: ink, hairlines, no boxes.
        float top=170, bottom=height-48;
        p.line(0,top-6,WIDTH-190,top-8,1,0x90f4f1e8);
        int present=live ? present(e,state.timeAt) : -1;
        float size=24, tall;
        while ((tall=entries(p,e,false,size,0,top,bottom,-1))>bottom-top && size>18) size-=1;
        most=Math.max(0,tall+8-(bottom-top));
        scroll=Math.min(scroll,most);
        if (toNow) {
            toNow=false;
            // The present time of day is brought to the top when it is not in sight as a whole.
            float from=present<0 ? 0 : periodAt[present], to=present<0 || present+1>=e.periods.size() ? tall : periodAt[present+1];
            aim=present<=0 || most==0 ? 0 : from-scroll>=0 && to-scroll<=bottom-top ? scroll : Math.min(most,from);
        }
        p.clip(0,top-2,WIDTH,bottom-top+2);
        entries(p,e,true,size,top+4-scroll,top,bottom,present);
        p.unclip();
        if (most>1) {                       // how far down the page is
            float room=bottom-top-20, part=room*(bottom-top)/(bottom-top+most);
            p.line(WIDTH-9,top+10,WIDTH-9,bottom-10,1,0x40f4f1e8);
            p.shape(new float[]{WIDTH-9,top+10+(room-part)*scroll/most, WIDTH-6.5f,top+10+(room-part)*scroll/most+part/2, WIDTH-9,top+10+(room-part)*scroll/most+part, WIDTH-11.5f,top+10+(room-part)*scroll/most+part/2},WHITE);
        }
        if (at>0) turner(p,"\u2039 "+GuideBook.shown(book.entries.get(at-1).from),16,height-15,false,"previous");
        if (at<book.entries.size()-1) turner(p,GuideBook.shown(book.entries.get(at+1).from)+" \u203a",WIDTH-16,height-15,true,"next");
        if (browsing>=0 && today>=0) mark(p,"Today",WIDTH/2+43,height-23,"today");
        p.text(book.author,WIDTH/2-p.width(book.author,12,ITALIC)/2,height-5,12,ITALIC,DIM);
    }
    /** Where the date stands on the day's page. */
    static final float DATE_RIGHT=WIDTH-24, DATE_TOP=4;
    /** Where the frame rate's line has its place on it: x, y, width, height. */
    static final float[] RATE={14,146,392,13};
    private float[] periodAt=new float[8];
    void scrollTo(float y) { scroll=Math.max(0,Math.min(most,y)); }
    /** The day's entries from y on; returns their height. Without `draw`, only measures. */
    private float entries(Painter p,GuideBook.Entry e,boolean draw,float size,float y,float top,float bottom,int present) {
        float from=y, row=size*1.4f, air=(size-18)*2;
        if (draw) strikes.clear();
        if (periodAt.length<e.periods.size()) periodAt=new float[e.periods.size()];
        for (int at=0;at<e.periods.size();++at) {
            GuideBook.Period period=e.periods.get(at);
            if (!draw) periodAt[at]=y;
            if (!period.time.isEmpty()) {
                if (draw) {
                    float w=p.width(period.time,size,HEAVY);
                    stroke(p,16,y+4,w+44,size+7,at==present ? MAGENTA : INK,period.time.hashCode());
                    p.text(period.time,32,y+size+5,size,HEAVY,WHITE);
                    if (at==present) {              // it is this time of day now
                        float nx=w+size+66, nw=p.width("now",size*0.8f,SERIF)+size*1.1f;
                        strip(p,nx,y+7,nw,size+1,WHITE,77);
                        p.text("now",nx+size*0.55f,y+size+1,size*0.8f,SERIF,INK);
                        p.line(nx+nw+10,y+size*0.75f,WIDTH-30,y+size*0.75f-1,1,0x90d92f52);
                    }
                }
                y+=size+20;
            }
            for (GuideBook.Action a:period.actions) {
                String key=key(e,a);
                boolean ticked=done.contains(key);
                List<String> words=wrap(p,a.text,size,SERIF,WIDTH-90);
                float h=words.size()*row+12+air;
                if (draw && y+h>top && y<bottom) {
                    diamond(p,30,y+size*0.85f,size*0.45f,ticked ? DIM : WHITE);
                    float ly=y+size+3;
                    for (int i=0;i<words.size();++i,ly+=row) {
                        String l=words.get(i);
                        write(p,l,48,ly,size,a.highlight,ticked);
                        if (ticked) {
                            boolean fresh=key.equals(struck) && strikeAt<1;
                            if (fresh && apart) { strikes.add(new float[]{45,ly-size*0.42f,p.width(l,size,SERIF)+2}); continue; }
                            float part=fresh ? Math.max(0,Math.min(1,strikeAt*words.size()-i)) : 1;
                            if (part>0) stroke(p,45,ly-size*0.42f+rough(i),(p.width(l,size,SERIF)+2)*part,2.4f,alpha(WHITE,0xd8),a.text.hashCode()+i);
                        }
                    }
                    p.line(40,y+h-1,WIDTH-30+rough(a.text.hashCode())*14,y+h-2,1,0x30f4f1e8);
                    hits.add(new Hit(10,Math.max(y,top),WIDTH-20,Math.min(h,y+h-top),"tick "+key));
                }
                y+=h+4;
            }
            y+=6+air;
        }
        return y-from;
    }
    private void turner(Painter p,String label,float x,float y,boolean fromRight,String action) {
        float w=p.width(label,21,ITALIC), left=fromRight ? x-w : x;
        shaded(p,label,left,y,21,ITALIC,WHITE);
        hits.add(new Hit(left-16,y-34,w+32,48,action));
    }

    /** A line of an entry, the highlighted words (or their parts on this line) in the game's rose. */
    private void write(Painter p,String text,float x,float y,float size,List<String> marked,boolean ticked) {
        int n=text.length();
        boolean[] lit=new boolean[n];
        for (String part:marked) {
            if (part.isEmpty()) continue;
            int i=text.indexOf(part);
            if (i>=0) { for (int k=i;k<i+part.length();++k) lit[k]=true; continue; }
            for (int cut=part.length()-1;cut>2;--cut) {     // broken over two lines
                if (text.startsWith(part.substring(part.length()-cut))) { for (int k=0;k<cut;++k) lit[k]=true; break; }
                if (text.endsWith(part.substring(0,cut))) { for (int k=n-cut;k<n;++k) lit[k]=true; break; }
            }
        }
        for (int i=0;i<n;) {
            int j=i;
            while (j<n && lit[j]==lit[i]) ++j;
            String run=text.substring(i,j);
            p.text(run,x,y,size,SERIF,ticked ? DIM : lit[i] ? ROSE : WHITE);
            x+=p.width(run,size,SERIF);
            i=j;
        }
    }

    // ---------------------------------------------------------------- the fight

    static String capital(String s) { return s.isEmpty() ? s : Character.toUpperCase(s.charAt(0))+s.substring(1).replace('_',' '); }

    /** A small sign for an element, drawn here; a diamond for one this does not know. */
    static void sign(Painter p,String element,float cx,float cy,float r,int color) {
        String e=element.toLowerCase(Locale.ROOT);
        float w=Math.max(1.4f,r*0.2f);
        if (e.startsWith("fire")) p.shape(new float[]{cx+r*0.1f,cy-r, cx+r*0.35f,cy-r*0.25f, cx+r*0.7f,cy-r*0.45f, cx+r*0.75f,cy+r*0.45f, cx,cy+r, cx-r*0.75f,cy+r*0.45f, cx-r*0.55f,cy-r*0.3f, cx-r*0.2f,cy+r*0.05f},color);
        else if (e.startsWith("ice")) for (int i=0;i<3;++i) {
            double a=Math.PI*i/3+Math.PI/2;
            float dx=(float)Math.cos(a)*r, dy=(float)Math.sin(a)*r;
            p.line(cx-dx,cy-dy,cx+dx,cy+dy,w,color);
            diamond(p,cx+dx,cy+dy,r*0.22f,color); diamond(p,cx-dx,cy-dy,r*0.22f,color);
        } else if (e.startsWith("wind")) { p.arc(cx,cy,r*0.95f,180,230,w,color); p.arc(cx+r*0.1f,cy+r*0.05f,r*0.55f,0,240,w,color); p.arc(cx,cy,r*0.18f,0,360,w,color); }
        else if (e.startsWith("elec") || e.startsWith("thunder")) p.shape(new float[]{cx+r*0.35f,cy-r, cx-r*0.55f,cy+r*0.15f, cx-r*0.02f,cy+r*0.15f, cx-r*0.35f,cy+r, cx+r*0.6f,cy-r*0.2f, cx+r*0.05f,cy-r*0.2f},color);
        else if (e.startsWith("light")) {
            float[] xy=new float[32];
            for (int i=0;i<16;++i) { double a=Math.PI*i/8; float q=i%2==0 ? (i%4==0 ? r : r*0.7f) : r*0.3f; xy[2*i]=cx+(float)Math.cos(a)*q; xy[2*i+1]=cy+(float)Math.sin(a)*q; }
            p.shape(xy,color);
        } else if (e.startsWith("dark")) {
            float[] xy=new float[36];
            for (int i=0;i<9;++i) { double a=Math.toRadians(50+i*32.5); xy[2*i]=cx+(float)Math.cos(a)*r; xy[2*i+1]=cy+(float)Math.sin(a)*r; }
            for (int i=0;i<9;++i) { double a=Math.toRadians(280-i*26); xy[18+2*i]=cx+r*0.36f+(float)Math.cos(a)*r*0.72f; xy[19+2*i]=cy+(float)Math.sin(a)*r*0.72f; }
            p.shape(xy,color);
        } else if (e.startsWith("slash")) p.shape(new float[]{cx+r,cy-r, cx+r*0.15f,cy+r*0.45f, cx-r,cy+r, cx-r*0.35f,cy-r*0.1f},color);
        else if (e.startsWith("pierce")) { p.line(cx-r,cy+r,cx+r*0.3f,cy-r*0.3f,w,color); p.shape(new float[]{cx+r,cy-r, cx+r*0.6f,cy+r*0.15f, cx-r*0.15f,cy-r*0.6f},color); }
        else if (e.startsWith("strike")) {
            float[] xy=new float[28];
            for (int i=0;i<14;++i) { double a=Math.PI*i/7; float q=i%2==0 ? r : r*0.5f; xy[2*i]=cx+(float)Math.cos(a)*q; xy[2*i+1]=cy+(float)Math.sin(a)*q; }
            p.shape(xy,color);
        } else diamond(p,cx,cy,r,color);
    }

    /** The enemies of one kind. */
    static final class Kind {
        final GuideData.Enemy enemy; final String id;
        final List<GuideData.Foe> foes=new ArrayList<>();
        Kind(String id,GuideData.Enemy enemy) { this.id=id; this.enemy=enemy; }
        String name() { return enemy!=null && !enemy.name.isEmpty() ? enemy.name : "Enemy "+id; }
        boolean alive() { for (GuideData.Foe f:foes) if (f.alive) return true; return false; }
        int level() { for (GuideData.Foe f:foes) if (f.level>=0) return f.level; return enemy!=null ? enemy.level : -1; }
        List<String> takes(String way) {
            List<String> out=new ArrayList<>();
            if (enemy!=null) for (Map.Entry<String,String> a:enemy.affinity.entrySet()) if (a.getValue().equals(way)) out.add(a.getKey());
            return out;
        }
    }

    /** Signs with their words, one after another, on as many rows as needed; returns the y below. `tags` may name each. */
    static float flow(Painter p,boolean draw,List<String> elements,List<String> tags,float x,float y,float w,float size,int font,int color) {
        float at=x;
        for (int i=0;i<elements.size();++i) {
            String word=capital(elements.get(i)), tag=tags==null ? "" : " "+tags.get(i);
            float ww=p.width(word,size,font), tw=tag.isEmpty() ? 0 : p.width(tag,size*0.72f,ITALIC), whole=size*1.15f+ww+tw+size*0.7f;
            if (at>x && at+whole-size*0.7f>x+w) { at=x; y+=size*1.3f; }
            if (draw) {
                sign(p,elements.get(i),at+size*0.45f,y+size*0.62f,size*0.46f,color);
                p.text(word,at+size*1.15f,y+size*0.95f,size,font,color);
                if (tw>0) p.text(tag,at+size*1.15f+ww,y+size*0.95f,size*0.72f,ITALIC,DIM);
            }
            at+=whole;
        }
        return y+size*1.3f;
    }

    /** One kind's panel at (x,y), w wide; returns its height. `h` 0 measures, else it is drawn that high. */
    float panel(Painter p,Kind k,float x,float y,float w,int detail,float h) {
        boolean draw=h>0, alive=k.alive(), small=detail==0;
        float pad=small ? 20 : 28, inner=w-pad*2+4, top=y, size=small ? 17 : 19;
        if (draw) inkBox(p,x,y,w,h,k.id.hashCode());
        int level=k.level();
        String right=level>=0 ? "Lv "+level : "";
        float rs=small ? 16 : 20, rw=p.width(right,rs,ITALIC), ns=small ? 22 : 30;
        String name=k.name()+(k.foes.size()>1 ? " \u00d7"+k.foes.size() : "");
        while (ns>15 && p.width(name,ns,BOLD)>inner-rw-8) ns-=1;
        while (name.length()>4 && p.width(name,ns,BOLD)>inner-rw-8) name=name.substring(0,name.length()-1);
        y+=small ? 28 : 37;
        if (draw) {
            p.text(name,x+pad,y,ns,BOLD,alive ? WHITE : DIM);
            p.text(right,x+w-pad-rw+6,y,rs,ITALIC,alive ? GOLD : DIM);
        }
        y+=7;
        for (GuideData.Foe f:k.foes) {
            if (f.maxhp<=0) continue;
            int hp=f.alive ? Math.max(0,f.hp) : 0;
            float fs=small ? 12 : 16, figures=small ? 62 : 100, room=inner-figures, bar=small ? 7 : 11;
            if (draw) {
                p.text("HP",x+pad,y+bar,fs,ITALIC,TEAL);
                float bx=x+pad+fs*1.7f, bw=(room-fs*1.7f)*Math.min(1f,hp/(float)f.maxhp);
                p.line(bx,y+bar/2,x+pad+room-4,y+bar/2,1,0x50f4f1e8);
                float was=(room-fs*1.7f)*Math.min(1f,trailing(f)/f.maxhp);
                if (apart) { Bar b=new Bar(); b.x=bx; b.y=y; b.w=room-fs*1.7f; b.h=bar; b.foe=f; bars.add(b); }
                else {
                    if (was>bw+1) stroke(p,bx,y,was,bar,ROSE,7+k.id.hashCode());
                    if (bw>2) stroke(p,bx,y,bw,bar,TEAL,f.hp+k.id.hashCode());
                }
                String t=hp+" / "+f.maxhp;
                p.text(t,x+w-pad-p.width(t,fs,ITALIC)+4,y+bar+1,fs,ITALIC,f.alive ? WHITE : DIM);
            }
            y+=bar+(small ? 4 : 7);
        }
        y+=4;
        // What to attack with: the largest thing on the panel.
        List<String> weak=k.takes("weak");
        float wide=small ? 19 : 25;
        if (weak.isEmpty()) {
            if (draw) p.text(k.enemy==null ? "Nothing is known of this one" : "No weakness",x+pad,y+wide,wide*0.85f,ITALIC,PALE);
            y+=wide*1.35f;
        } else {
            float below=flow(p,false,weak,null,x+pad+4,y+3,inner-10,wide,BOLD,WHITE);
            if (draw) {
                float wanted=16;
                for (String element:weak) wanted+=p.width(capital(element),wide,BOLD)+wide*1.85f;
                strip(p,x+pad-6,y+1,Math.min(inner-4,wanted),below-y,MAGENTA,k.id.hashCode()+1);
                p.line(x+pad-12,below+2,x+pad+Math.min(inner-4,wanted)+26,below+1,1,0xa0d92f52);
            }
            flow(p,draw,weak,null,x+pad+4,y+3,inner-10,wide,BOLD,WHITE);
            y=below+6;
        }
        List<String> avoid=new ArrayList<>(), tags=new ArrayList<>();
        for (String[] way:new String[][]{{"drain","drains"},{"repel","repels"},{"null","nulls"}})
            for (String element:k.takes(way[0])) { avoid.add(element); tags.add(way[1]); }
        if (!avoid.isEmpty()) y=flow(p,draw,avoid,tags,x+pad,y,inner,size,SERIF,GOLD);
        if (detail>0 && !k.takes("resist").isEmpty()) {
            List<String> resist=k.takes("resist"), t=new ArrayList<>();
            for (int i=0;i<resist.size();++i) t.add("resisted");
            y=flow(p,draw,resist,t,x+pad,y,inner,size,SERIF,PALE);
        }
        if (detail>1 && k.enemy!=null && !k.enemy.skills.isEmpty()) {
            y+=6;
            if (draw) { p.text("Skills",x+pad,y+17,19,ITALIC,TEAL); p.line(x+pad+56,y+12,x+w-pad,y+11,1,0x60f4f1e8); }
            y+=24;
            for (String l:wrap(p,String.join(",  ",k.enemy.skills),17,SERIF,inner)) { if (draw) p.text(l,x+pad,y+17,17,SERIF,WHITE); y+=23; }
        }
        if (draw && !alive) {
            p.box(x+6,top+4,w-18,y-top,4,0x8c0b0e10);
            stroke(p,x+pad-8,top+(small ? 17 : 23),Math.min(inner,p.width(name,ns,BOLD)+40),4,ROSE,k.id.hashCode()+7);
        }
        return y+(small ? 12 : 18)-top;
    }

    private void battle(Painter p,float height) {
        bars.clear();
        if (!foes.isEmpty()) {
            Map<String,Kind> byId=new LinkedHashMap<>();
            for (GuideData.Foe foe:foes) byId.computeIfAbsent(foe.id,id -> new Kind(id,enemies.get(id))).foes.add(foe);
            List<Kind> kinds=new ArrayList<>(byId.values());
            int columns=kinds.size()>3 ? 2 : 1;
            float w=columns==2 ? (WIDTH-18)/2 : WIDTH-20, gap=10, room=height-14;
            int detail=columns==2 ? 0 : 2;
            float whole=0;
            for (;;) {       // as much on each panel as fits without turning the page
                whole=-gap;
                for (int i=0;i<kinds.size();i+=columns) {
                    float h=0;
                    for (int c=0;c<columns && i+c<kinds.size();++c) h=Math.max(h,panel(p,kinds.get(i+c),0,0,w,detail,0));
                    whole+=h+gap;
                }
                if (whole<=room || detail==0) break;
                --detail;
            }
            float y=(whole<room ? 8+(room-whole)/3 : 8)-fightScroll;
            for (int i=0;i<kinds.size();i+=columns) {
                float h=0;
                for (int c=0;c<columns && i+c<kinds.size();++c) h=Math.max(h,panel(p,kinds.get(i+c),0,0,w,detail,0));
                for (int c=0;c<columns && i+c<kinds.size();++c) panel(p,kinds.get(i+c),(columns==2 ? 6 : 10)+c*(w+6),y,w,detail,h);
                y+=h+gap;
            }
            fightMost=Math.max(0,y+fightScroll-height);
            fightScroll=Math.min(fightScroll,fightMost);
        }
    }
}
