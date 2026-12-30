// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.Calendar;
import java.util.Locale;

import static com.ducvd89.metaphor.GuideArt.*;
import static com.ducvd89.metaphor.GuidePages.*;
import static com.ducvd89.metaphor.GuideShow.*;

/** Draws what GuideShow says: the pages, the card before the game, the day turning over, the fight's cover. No Android
 *  classes: GuideScreen draws it on the second screen, the test into pictures. Everything broad is painted once into a
 *  picture (`prepare`) and then only moved, turned and shown in part; drawing makes no new objects while a move runs. */
final class GuideStage {
    private static final float CX=WIDTH/2;
    private static final String[] PAGE={"card","day","fight"};
    /** The great paintings lie turned by these angles, so that the bristles run along the stroke. */
    private static final float LEAN=-14, CUT=-28;
    private static final float CURTAIN_W=770, CURTAIN_H=710, COVER_W=830, COVER_H=810, ROW=5;
    private static final float BIG=2.35f, NUM_W=560, NUM_H=430, NUM_RIGHT=500, NUM_TOP=60;   // the day's picture, and where its date stands in it
    private static final float WORD_W=600, WORD_H=210;

    final GuidePages pages;
    final GuideShow show;
    final GuideRate rate=new GuideRate();
    private final boolean[] stale={true,true,true};
    private boolean dateless;            // the day's page is painted without its date
    private int follows=-1, turning=-1;
    private long born=-1, minute=-1;
    private String[] numerals=new String[0], words=new String[0];
    private int[] turned={};
    private final Calendar clock=Calendar.getInstance();
    long fixedClock;                     // tests: the clock's time

    GuideStage(GuidePages pages,GuideShow show) { this.pages=pages; this.show=show; }

    /** What a page says has changed: it is painted anew when it is next seen. */
    void changed(int page) { stale[page]=true; }
    /** Other letters: everything with words on it. */
    void letters(Pictures p) { stale[CARD]=stale[DAY]=stale[FIGHT]=true; minute=-1; turning=-1; p.drop("word"); p.drop("today"); }

    // ---------------------------------------------------------------- the paintings, each made once

    private static final String[] PAINTINGS={"curtain","cover","plate","rete","red","teal","tear","tip teal","tip red","tip ink","bar teal","bar rose","strike","under","under bone"};
    /** Paints what the moves need, one piece for each call (any thread, before it is needed); false when all is there. */
    static boolean prepare(Pictures p) {
        for (String key:PAINTINGS) if (!p.has(key)) { paint(p,key); return true; }
        return false;
    }
    static boolean prepared(Pictures p) { for (String key:PAINTINGS) if (!p.has(key)) return false; return true; }
    private static void need(Pictures p,String key) { if (!p.has(key)) paint(p,key); }
    private static void paint(Pictures p,String key) {
        switch (key) {
            case "curtain": p.paint(key,CURTAIN_W,CURTAIN_H,0.75f,GuideStage::curtain); break;
            case "cover": p.paint(key,COVER_W,COVER_H,0.75f,GuideStage::cover); break;
            case "plate": p.paint(key,440,440,0.8f,q -> plate(q,220,210,30,0xc0f4f1e8,0x70f4f1e8)); break;
            case "rete": p.paint(key,320,320,0.8f,q -> rete(q,160,150,0xb0f4f1e8,0x60f4f1e8)); break;
            case "red": p.paint(key,420,420,0.7f,q -> splash(q,210,210,205,MAGENTA,411)); break;
            case "teal": p.paint(key,420,420,0.7f,q -> splash(q,210,210,205,0xff3f8f86,77)); break;
            case "tear": p.paint(key,COVER_W,30,0.9f,GuideStage::tear); break;
            case "tip teal": p.paint(key,190,140,0.8f,q -> tip(q,190,140,0xff245b59,0xffd9d4c6,5)); break;
            case "tip red": p.paint(key,190,140,0.8f,q -> tip(q,190,140,0xffc92a4b,0xfff4f1e8,9)); break;
            case "tip ink": p.paint(key,190,140,0.8f,q -> tip(q,190,140,0xff0c1012,0xffd9d4c6,13)); break;
            case "bar teal": p.paint(key,560,16,1,q -> stroke(q,3,2,550,11,TEAL,3)); break;
            case "bar rose": p.paint(key,560,16,1,q -> stroke(q,3,2,550,11,ROSE,8)); break;
            case "strike": p.paint(key,580,8,1,q -> stroke(q,2,2.5f,560,2.6f,alpha(WHITE,0xd8),12)); break;
            case "under": p.paint(key,420,26,1,q -> { brush(q,2,6,400,13,MAGENTA,0.8f,21); brush(q,60,13,300,6,ROSE,1,23); }); break;
            case "under bone": p.paint(key,420,26,1,q -> { slash(q,0,14,414,9,7,0,1,WHITE); slash(q,40,18,330,14,2.4f,0,1,0xc0f4f1e8); }); break;
            case "word": p.paint(key,WORD_W,WORD_H,1,GuideStage::word); break;
            case "today": p.paint(key,250,74,1,q -> {
                brush(q,4,10,226,50,MAGENTA,0.6f,61);
                shaded(q,"TODAY",30,49,36,HEAVY,WHITE);
            }); break;
            default: throw new IllegalArgumentException(key);
        }
    }
    /** The day's change: ink and teal laid on with a brush as broad as a hand, bristles along the stroke. */
    private static void curtain(Painter p) {
        p.box(0,0,CURTAIN_W,CURTAIN_H,0,0xff0b1315);
        int[] tones={0xff12282b,0xff0a1012,0xff163335,0xff0b1214,0xff132a2c,0xff0a0f11,0xff18393b};
        for (int i=0;i<9;++i) brush(p,-70+rough(i+3)*30,i*84-44,CURTAIN_W+190,132,tones[i%tones.length],0.10f,1000+97*i);
        for (int i=0;i<6;++i) brush(p,rough(50+i)*220+130,40+i*118,360+140*rough(70+i),26+14*rough(90+i),i==1 || i==4 ? 0xff5c1c32 : 0xff205150,1,3000+131*i);
        for (int i=0;i<260;++i) {
            float q=0.4f+1.3f*Math.abs(rough(5*i+7)*rough(5*i+8));
            p.box((rough(5*i+1)+1)*CURTAIN_W/2,(rough(5*i+2)+1)*CURTAIN_H/2,2*q,2*q,q,i%4==0 ? 0x50eae0c6 : 0x60000000);
        }
    }
    /** The fight's ground: black ink, one broad crimson stroke right through the middle, teal beside it, both thrown about. */
    private static void cover(Painter p) {
        p.box(0,0,COVER_W,COVER_H,0,0xff090b0d);
        for (int i=0;i<15;++i) brush(p,-60,i*58-30,COVER_W+130,84,i%3==0 ? 0xff10191b : i%3==1 ? 0xff0a0c0e : 0xff14090e,0.1f,5000+61*i);
        brush(p,-40,196,COVER_W*0.80f,84,0xff1d5251,0.9f,6100);
        brush(p,170,556,COVER_W*0.84f,66,0xff236361,0.95f,6200);
        splash(p,206,318,150,0xff5e1428,37); splash(p,640,486,170,0xff5e1428,58);
        brush(p,-60,316,COVER_W+130,176,0xff741830,0.45f,6300);
        brush(p,-30,336,COVER_W+60,124,0xffc92a4b,0.7f,6400);
        for (int i=0;i<9;++i) {              // bone white, dragged along with a nearly dry brush
            float k=rough(6600+i), y=304+i*1.7f, l=500-34*Math.abs(i-4)+60*k;
            slash(p,250-20*k,y,250+l,y-3,2.8f,0,1,0xffefe9dc);
            slash(p,-20+30*k,y+184,-20+l*0.8f,y+181,2.4f,0,1,0xffe2dccd);
        }
        for (int i=0;i<4;++i) {        // hand drawn lines along the blow
            float y=250+i*96+rough(i+20)*20;
            slash(p,-20,y,COVER_W+20,y+rough(i+30)*16,2.6f,0,1,0x90f4f1e8);
        }
        for (int i=0;i<420;++i) {
            float q=0.4f+1.6f*Math.abs(rough(7*i+1)*rough(7*i+2)), spread=rough(7*i+3);
            p.box((rough(7*i+4)+1)*COVER_W/2,COVER_H/2+spread*Math.abs(spread)*COVER_H/2,2.4f*q,2*q,q,i%5==0 ? 0xa04f9a90 : i%3==0 ? 0x70f4f1e8 : 0xc0b32643);
        }
    }
    /** The pale fibres along a tear. */
    private static void tear(Painter p) {
        final int n=150;
        for (int pass=0;pass<2;++pass) {
            float[] xy=new float[4*(n+1)];
            for (int i=0;i<=n;++i) {
                float x=COVER_W*i/n, jag=rough(300+i)*2.4f+rough(520+i/5)*4;
                xy[2*i]=x; xy[2*i+1]=15+jag-(pass==0 ? 5+3*Math.abs(rough(700+i)) : 1.5f);
                int j=2*n+1-i;
                xy[2*j]=x; xy[2*j+1]=15+jag+(pass==0 ? 5+4*Math.abs(rough(900+i)) : 2.5f);
            }
            p.shape(xy,pass==0 ? 0xffb8ab97 : 0xfff4f1e8);
        }
    }
    /** The word of the cover, cut through by one blow. */
    private static void word(Painter p) {
        String w="BATTLE";
        float size=150;
        while (p.width(w,size,HEAVY)>WORD_W-70) size-=2;
        float x=(WORD_W-p.width(w,size,HEAVY))/2, y=WORD_H/2+size*0.34f;
        for (int half=0;half<2;++half) {
            p.turn(-9,WORD_W/2,WORD_H/2);
            p.clip(-60,half==0 ? -200 : WORD_H/2+1.5f,WORD_W+120,half==0 ? WORD_H/2+198.5f : 300);
            p.turn(9,WORD_W/2,WORD_H/2);
            float off=half==0 ? 6 : -6;
            p.text(w,x+off+7,y+8,size,HEAVY,0xe0090b0d);
            p.text(w,x+off+3,y+4,size,HEAVY,0xff6fc3ad);
            p.text(w,x+off,y,size,HEAVY,WHITE);
            p.unclip(); p.unclip(); p.unclip();
        }
    }

    // ---------------------------------------------------------------- the pages as pictures

    private void fresh(Pictures p,int which,float h) {
        String key=PAGE[which];
        if (!stale[which] && p.has(key)) return;
        pages.apart=true;
        dateless=pages.dateless=which==DAY && show.move==TURN;      // the great date flies to its place itself
        p.paint(key,WIDTH,h,1,q -> pages.draw(q,h,which));
        pages.apart=pages.dateless=false;
        stale[which]=false;
    }
    private void page(Pictures p,int which,float h,long now) {
        if (which==CARD) { card(p,h,now); return; }
        fresh(p,which,h);
        p.put(PAGE[which],0,0,1,1,1);
        if (which==FIGHT) bars(p); else { strikes(p); if (pages.book!=null) rate.draw(p,RATE[0],RATE[1],RATE[2],RATE[3]); }
    }
    /** Straight on the screen, without a picture: while a finger or the time of day moves the list. */
    void direct(Pictures p,float h,int which) {
        pages.draw(p,h,which); stale[which]=true;
        if (which==DAY && pages.book!=null) rate.draw(p,RATE[0],RATE[1],RATE[2],RATE[3]);
    }

    private void bars(Pictures p) {
        for (int i=0;i<pages.bars.size();++i) {
            Bar b=pages.bars.get(i);
            float is=b.foe.alive ? Math.min(1f,Math.max(0,b.foe.hp)/(float)b.foe.maxhp) : 0, was=Math.min(1f,pages.trailing(b.foe)/b.foe.maxhp);
            if (was>is) bar(p,"bar rose",b,was);
            bar(p,"bar teal",b,is);
        }
    }
    private static void bar(Pictures p,String key,Bar b,float part) {
        need(p,key);
        float w=b.w*part, end=Math.min(w,24), y=b.y+b.h/2-8;
        if (w<2) return;
        p.part(key,4,0,w-end,16,b.x-4,y,1);
        p.part(key,560-end,0,end,16,b.x+w-560,y,1);          // the stroke's own ragged end
    }
    /** A small painting shown from `a` to `b` (0 to 1) of its length, its ends ragged as a brush leaves them. */
    private static void write(Pictures p,String key,float w,float h,float x,float y,float a,float b,float alpha) {
        if (b<=a) return;
        int rows=Math.max(3,(int)(h/3.4f));
        float row=h/rows, hair=Math.min(0.12f,h*0.5f/w);
        for (int i=0;i<rows;++i) {
            float k=0.5f+0.5f*rough(1300+i), from=a<=0 ? 0 : Math.max(0,a-hair*k), to=b>=1 ? 1 : Math.min(1,b*(1+hair)-hair*k);
            if (to>from) p.part(key,w*from,i*row,w*(to-from),row+0.3f,x,y,alpha);
        }
    }
    private void strikes(Pictures p) {
        int n=pages.strikes.size();
        if (pages.strikeAt>=1 || n==0) return;
        need(p,"strike");
        for (int i=0;i<n;++i) {
            float[] s=pages.strikes.get(i);
            float part=Math.max(0,Math.min(1,pages.strikeAt*n-i));
            if (part>0) p.part("strike",0,0,s[2]*part,8,s[0]-2,s[1]-2.5f,1);
        }
    }

    // ---------------------------------------------------------------- the picture of this moment

    void draw(Pictures p,float h,long now) {
        if (born<0) born=now;
        show.settle(now);
        if (follows!=show.serial) {
            follows=show.serial;
            if (show.move==TURN || show.move==LEAF_ON || show.move==LEAF_BACK) { p.rename("day","day was"); stale[DAY]=true; }
        }
        if (show.move!=TURN && show.belowMove!=TURN && turned.length>0) forget(p);
        if (show.move!=TURN && dateless) { dateless=false; stale[DAY]=true; }
        scene(p,h,now,show.move,show.at(now),show.page);
    }
    private void forget(Pictures p) {
        for (int i=0;i<numerals.length;++i) { p.drop(numerals[i]); p.drop(words[i]); }
        p.drop("time");
        turned=new int[0];
    }
    private void scene(Pictures p,float h,long now,int move,float t,int page) {
        switch (move) {
            case CARD_GOES: card(p,h,now); paintOn(p,page,h,now,t,-8,5,"tip ink",1); break;
            case CARD_COMES: page(p,show.belowPage,h,now); paintOn(p,CARD,h,now,t,-8,5,"tip ink",-1); break;
            case TURN: turn(p,h,now,now-(show.move==TURN ? show.moveAt : show.belowAt)); break;
            case COVER: case COVER_OPENS: case COVER_GOES: covers(p,h,now,move,t); break;
            case FIGHT_COMES: page(p,DAY,h,now); paintOn(p,FIGHT,h,now,t,-12,4,"tip red",-1); break;
            case FIGHT_GOES: page(p,FIGHT,h,now); paintOn(p,DAY,h,now,t,CUT,5,"tip teal",1); break;
            case LEAF_ON: page(p,DAY,h,now); leaf(p,"day was",h,ease(t)); break;
            case LEAF_BACK:
                fresh(p,DAY,h);
                if (p.has("day was")) p.put("day was",0,0,1,1,1);
                leaf(p,"day",h,1-out(t));
                break;
            default: page(p,page,h,now);
        }
    }
    private static float out(float x) { x=1-Math.max(0,Math.min(1,x)); return 1-x*x*x; }
    private static float span(float t,float from,float to) { return Math.max(0,Math.min(1,(t-from)/(to-from))); }
    /** A little past the place and back. */
    private static float over(float x) { x=Math.max(0,Math.min(1,x))-1; return x*x*(2.6f*x+1.6f)+1; }

    /** A page turned by hand: the sheet of paper `key` lifted off to the left, `t` 0 lying, 1 gone. */
    private void leaf(Pictures p,String key,float h,float t) {
        if (t>=1 || !p.has(key)) return;
        p.turn(-7*t,CX,h*1.6f);
        p.box(-WIDTH*1.12f*t+9,7,WIDTH,h,0,(int)(0x90*(1-t))<<24);
        p.put(key,-WIDTH*1.12f*t,0,1,1,1);
        p.unclip();
    }

    /** The page painted over what is there, with `rows` strokes of a broad brush at `angle`; `side` 1 from the left. */
    private void paintOn(Pictures p,int page,float h,long now,float t,float angle,int rows,String tip,int side) {
        need(p,tip);
        double a=Math.toRadians(angle);
        float cos=(float)Math.abs(Math.cos(a)), sin=(float)Math.abs(Math.sin(a)), cy=h/2;
        float l=(WIDTH*cos+h*sin)/2+6, half=(WIDTH*sin+h*cos)/2+3, row=2*half/rows, k=row*1.28f/140, wide=190*k*1.5f;
        for (int i=0;i<rows;++i) {
            float at=ease(span(t,0.42f*i/(rows-1),0.42f*i/(rows-1)+0.58f));
            if (at<=0) continue;
            boolean left=side>0 == (i%2==0);
            float edge=(2*l+wide)*at-wide*0.45f, y=cy-half+i*row;        // how far the full paint reaches
            if (edge>0) {
                float w=Math.min(edge,2*l);
                p.turn(angle,CX,cy);
                p.clip(left ? CX-l : CX+l-w,y-0.5f,w,row+1);
                p.turn(-angle,CX,cy);
                page(p,page,h,now);
                p.unclip(); p.unclip(); p.unclip();
            }
            if (at<1) {
                p.turn(angle,CX,cy);
                if (!left) p.turn(180,CX,y+row/2);
                p.put(tip,CX-l+edge-wide*0.42f,y-row*0.14f,k*1.5f,k,1);
                if (!left) p.unclip();
                p.unclip();
            }
        }
    }

    // ---------------------------------------------------------------- the great paintings laid on and wiped off, row by row

    /** The part of a painting that a brush in `strokes` strokes has laid on (`in` 0 to 1) and not yet wiped off (`off`). */
    private static void lay(Pictures p,String key,float w,float ph,float angle,float cy,float in,float off,int strokes,boolean middle) {
        if (in<=0 || off>=1) return;
        p.turn(angle,CX,cy);
        float x=CX-w/2, y=cy-ph/2;
        if (in>=1 && off<=0) { p.put(key,x,y,1,1,1); p.unclip(); return; }
        int rows=(int)(ph/ROW);
        for (int i=0;i<rows;++i) {
            float v=i*ROW, place=(i+0.5f)/rows;
            int s=(int)(place*strokes);
            float late=middle ? Math.abs(place-0.5f)*2 : s/(float)(strokes-1), hair=0.5f+0.28f*rough(700+i/5)+0.22f*rough(900+i), from, to;
            if (off>0) { from=bristle(off,middle ? 1-late : late,hair); to=1; }         // wiped off from the left, every row
            else {
                float a=bristle(in,late,hair);
                boolean left=middle ? place>0.5f : s%2==0;
                from=left ? 0 : 1-a; to=left ? a : 1;
            }
            if (to>from) p.part(key,w*from,v,w*(to-from),ROW+0.4f,x,y,1);
        }
        p.unclip();
    }
    private static float bristle(float t,float late,float hair) {
        float q=span(t,late*0.5f,late*0.5f+0.5f);
        q=1-(1-q)*(1-q);
        return Math.max(0,Math.min(1,q*1.35f-0.35f*hair));
    }

    // ---------------------------------------------------------------- the day turns over

    private void days(Pictures p) {
        if (turning==show.turnSerial && turned==show.days) return;
        if (turning!=show.turnSerial) forget(p);
        turning=show.turnSerial; turned=show.days;
        numerals=new String[turned.length]; words=new String[turned.length];
        for (int i=0;i<turned.length;++i) { numerals[i]="numeral "+i; words[i]="weekday "+i; }
        p.drop("time");
    }
    private void day(Pictures p,int i) {
        if (p.has(numerals[i]) && p.has(words[i]) && (i<turned.length-1 || p.has("time"))) return;
        final int date=turned[i];
        final String word=pages.weekday(date);
        p.paint(numerals[i],NUM_W,NUM_H,0.9f,q -> numerals(q,NUM_RIGHT,NUM_TOP,BIG,date));
        p.paint(words[i],NUM_W,NUM_H,0.9f,q -> weekday(q,NUM_RIGHT,NUM_TOP,BIG,word));
        if (i>1) { p.drop(numerals[i-2]); p.drop(words[i-2]); }
        if (i==turned.length-1) p.paint("time",NUM_W,NUM_H,0.9f,q -> time(q,NUM_RIGHT,NUM_TOP,BIG,pages.time(),word.isEmpty()));
    }
    /** t: milliseconds since it began. */
    private void turn(Pictures p,float h,long now,long t) {
        need(p,"curtain"); need(p,"plate"); need(p,"red"); need(p,"today");
        days(p);
        int n=turned.length, last=n-1;
        long outAt=outAt(n);
        float cy=h/2, in=span(t,0,TURN_IN), off=span(t,outAt,outAt+TURN_OUT*0.86f);
        if (in<1) { if (p.has("day was")) p.put("day was",0,0,1,1,1); else page(p,DAY,h,now); }
        else if (off>0) page(p,DAY,h,now);
        else if (day0Ready(p,t)) fresh(p,DAY,h);              // the new page is painted while the ink hides it
        lay(p,"curtain",CURTAIN_W,CURTAIN_H,LEAN,cy,in,off,5,false);

        // Which day stands and how far the next is: one that comes alone has no day before it.
        int day=0; float flip=1;
        if (n==1) flip=span(t,TURN_IN*0.55f,TURN_IN*0.55f+FLIP);
        else for (int i=1;i<n;++i) if (t>=flipAt(i)) { day=i; flip=span(t,flipAt(i),flipAt(i)+FLIP); }
        boolean stands=day==0 && n>1;
        float come=out(span(t,TURN_IN*0.35f,TURN_IN*1.05f)), go=1-span(t,outAt,outAt+TURN_OUT*0.45f), fly=ease(span(t,outAt,outAt+TURN_OUT*0.92f));

        // The plate of the calendar moves on by one mark of thirty for each day.
        float shown=come*0.75f*go, mark=n==1 ? ease(flip)*24 : (day-1+ease(flip*1.1f))*12, ring=1+0.10f*(1-come)+0.25f*(1-go), rx=CX+64, ry=cy-20;
        if (shown>0) {
            p.turn(-90-mark-(1-come)*20,rx,ry);
            p.put("plate",rx-220*ring,ry-220*ring,ring,ring,shown);
            p.unclip();
            float top=ry-212*ring;
            slash(p,rx,top-26,rx,top+34,7,0,come*go,alpha(MAGENTA,(int)(255*shown)));
        }

        float right=CX+186+(DATE_RIGHT-CX-186)*fly, top=cy-134+(DATE_TOP-cy+134)*fly, s=1+(1/BIG-1)*fly;
        float x=right-NUM_RIGHT*s, y=top-NUM_TOP*s;
        if (come<=0) return;
        if (day>0 && flip<1) {                      // the old day is cut through and falls apart
            day(p,day-1);
            float cut=span(flip,0,0.28f), apart=span(flip,0.12f,0.66f), fade=1-span(flip,0.30f,0.58f), mx=CX+30, my=cy-30;
            for (int half=0;half<2 && fade>0;++half) {
                float side=half==0 ? -1 : 1, dx=side*apart*66, dy=side*apart*24+apart*apart*(half==0 ? 60 : 190);
                p.turn(-24+side*apart*7,mx+dx,my+dy);
                p.clip(mx+dx-500,half==0 ? my+dy-500 : my+dy,1000,500);
                p.turn(24,mx+dx,my+dy);
                p.put(numerals[day-1],x+dx,y+dy,s,s,fade);
                p.unclip(); p.unclip(); p.unclip();
            }
            float lift=span(flip,0.12f,0.6f);
            p.turn(9*lift,right,top+260);
            p.put(words[day-1],x+lift*lift*130,y-lift*30,s,s,1-lift);
            p.unclip();
            if (flip<0.62f) slash(p,mx-330,my+147,mx+330,my-147,9,span(flip,0.18f,0.62f),cut,WHITE);
        }
        if (!stands) {
            float splash=span(flip,0.30f,0.66f), dry=1-span(flip,0.70f,1), k=0.4f+0.8f*out(splash);
            if (splash>0 && dry>0) {
                p.turn(LEAN,CX+40,cy-30); p.put("red",CX+40-210*k*1.3f,cy-30-210*k,k*1.3f,k,0.9f*dry); p.unclip();
            }
        }
        day(p,day);
        float enter=stands ? 1 : span(flip,0.42f,0.88f), big=stands ? 1+0.12f*(1-come) : 1+0.55f*(1-over(enter));
        float alpha=stands ? come : Math.min(1,enter*2.2f), k=s*big;
        if (alpha>0) p.put(numerals[day],x-(k-s)*(NUM_RIGHT-190),y-(k-s)*(NUM_TOP+100),k,k,alpha);
        float slap=stands ? come : span(flip,0.50f,0.92f);
        if (slap>0) {
            p.turn(-8*(1-over(slap)),right,top+240*s);
            p.put(words[day],x-(1-over(slap))*90,y,s,s,Math.min(1,slap*2));
            p.unclip();
        }
        if (day!=last) return;
        float since=t-(n==1 ? TURN_IN*0.55f+FLIP : flipAt(last)+FLIP), late=span(since,20,170);
        if (late>0) {
            p.turn(6*(1-over(late)),right,top+300*s);
            p.put("time",x+(1-over(late))*70,y,s,s,Math.min(1,late*2));
            p.unclip();
        }
        float write=span(since,-40,170);
        if (write>0 && go>0) {
            p.turn(-6,120,90);
            write(p,"today",250,74,34-60*(1-go),52,0,write,go);
            p.unclip();
        }
    }
    /** After the last day has come to stand, so that the painting of the page delays no move. */
    private boolean day0Ready(Pictures p,long t) { return stale[DAY] && t>outAt(turned.length)-TURN_HOLD+220; }

    // ---------------------------------------------------------------- the fight's cover

    private void covers(Pictures p,float h,long now,int move,float open) {
        long t=now-show.coverAt;
        boolean opening=move==COVER_OPENS && now>=show.moveAt;
        float in=show.still ? 1 : span(t,30,400), cy=h/2;
        need(p,"cover"); need(p,"word"); need(p,"red"); need(p,"teal"); need(p,"rete"); need(p,"tear"); need(p,"under bone");
        if (move==COVER_GOES) page(p,DAY,h,now);
        else if (opening) page(p,FIGHT,h,now);
        else if (in<1) scene(p,h,now,show.belowMove,show.belowAt(now),show.belowPage);

        double a=Math.toRadians(CUT);
        float cos=(float)Math.cos(a), sin=(float)Math.sin(a), len=460;
        if (move==COVER_GOES) {
            lay(p,"cover",COVER_W,COVER_H,CUT,cy,1,Math.max(0.001f,open),6,true);
            word(p,h,t,0,0,1-span(open,0,0.6f));
            return;
        }
        if (!opening) {
            lay(p,"cover",COVER_W,COVER_H,CUT,cy,in,0,6,true);
            // the first blow, before the paint
            if (t<230) slash(p,CX-cos*len,cy-sin*len,CX+cos*len,cy+sin*len,15,span(t,90,230),span(t,0,80),WHITE);
            word(p,h,t,0,0,1);
            return;
        }
        // Torn in two along the blow, and the halves drawn apart.
        float ms=open*420, part=span(ms,60,420), gap=part*part*(1.6f-0.6f*part)*450, along=part*part*210;
        for (int half=0;half<2;++half) {
            float side=half==0 ? -1 : 1, dx=side*along, dy=side*gap, px=dx*cos-dy*sin, py=dx*sin+dy*cos;
            p.turn(CUT,CX,cy);
            p.part("cover",0,half==0 ? 0 : COVER_H/2,COVER_W,COVER_H/2,CX-COVER_W/2+dx,cy-COVER_H/2+dy,1);
            p.clip(CX-600,half==0 ? cy-900+dy : cy+dy,1200,900);
            p.turn(-CUT,CX,cy);
            word(p,h,t,px,py,1);
            p.unclip(); p.unclip();
            if (part>0) p.put("tear",CX-COVER_W/2+dx,cy-15+dy,1,1,1);
            p.unclip();
        }
        if (ms<150) slash(p,CX-cos*len,cy-sin*len,CX+cos*len,cy+sin*len,13,span(ms,60,150),span(ms,0,60),WHITE);
    }
    /** What stands on the cover, and what is quietly alive on it while the game loads: the star plate turns, ink runs down,
     *  the word's outline is not quite still, a stroke is written under it again and again. */
    private void word(Pictures p,float h,long t,float dx,float dy,float alpha) {
        if (alpha<=0) return;
        float cy=h/2, cx=CX+dx, y=cy+dy;
        boolean still=show.still;
        if (still) t=1200;
        float held=Math.max(0,t-COVER_IN)/1000f, burst=span(t,170,360), stamp=span(t,230,430);
        if (burst>0) {
            float r=0.25f+0.75f*out(burst);
            // thrown along the blow, so they are long that way
            p.turn(CUT,cx+150,y-104); p.put("teal",cx+150-210*r*1.35f,y-104-210*r*0.80f,r*1.35f,r*0.80f,alpha); p.unclip();
            p.turn(CUT,cx-170,y+62); p.put("red",cx-170-210*r*1.4f,y+62-210*r*0.82f,r*1.4f,r*0.82f,alpha); p.unclip();
        }
        float plate=span(t,320,700)*alpha;
        if (plate>0) {
            p.turn(14+held*9,cx,y);
            p.put("rete",cx-160*1.55f,y-160*1.55f,1.55f,1.55f,plate*0.55f);
            p.unclip();
        }
        for (int i=0;i<7 && held>0;++i) {            // ink runs down from the stroke
            float run=held*(9+7*rough(60+i))-i*2.8f, x=cx-228+i*76+rough(80+i)*22, from=y+34-(x-cx)*0.10f+rough(90+i)*18;
            if (run<=0) continue;
            run=150*(1-1/(1+run/60));
            p.line(x,from,x,from+run,2.4f,alpha(MAGENTA,(int)(230*alpha)));
            p.box(x-2.6f,from+run-3,5.2f,7,2.6f,alpha(MAGENTA,(int)(230*alpha)));
        }
        if (stamp>0) {
            int beat=held>0 && !still ? (int)(held*6) : 0;             // drawn anew six times a second
            float k=(1+0.7f*(1-over(stamp)))*0.94f, jx=beat==0 ? 0 : rough(beat*3+1)*1.5f, jy=beat==0 ? 0 : rough(beat*3+2)*1.2f;
            p.turn(-7+(beat==0 ? 0 : rough(beat*3)*0.35f),cx,y);
            p.put("word",cx-WORD_W/2*k+jx,y-WORD_H/2*k+jy,k,k,Math.min(1,stamp*1.8f)*alpha);
            float cycle=held%1.5f, a=span(cycle,0.75f,1.4f), b=still ? 1 : span(cycle,0,0.7f);
            if (held>0) write(p,"under bone",420,26,cx-200,y+84,a,b,alpha);
            p.unclip();
        }
    }

    // ---------------------------------------------------------------- the card before the game

    private static void cardGround(Painter p,float h) {
        ground(p,h);
        p.turn(-24,CX,h/2);
        brush(p,-160,h*0.30f,760,120,0xff0b1012,0.8f,811);
        brush(p,60,h*0.52f,820,104,0xff1f5452,0.95f,823);
        brush(p,-120,h*0.43f,470,34,0xff8e1b36,1,839);
        p.unclip();
        // The game's name in our own letters, its first and last one great.
        p.turn(-6,190,150);
        float x=34, y=172, whole=p.width("M",104,HEAVY)+p.width("ETAPHO",71,HEAVY)+p.width("R",104,HEAVY), k=Math.min(1.1f,(WIDTH-84)/whole);
        for (String part:new String[]{"M","ETAPHO","R"}) {
            float size=(part.length()==1 ? 104 : 71)*k;
            shaded(p,part,x,part.length()==1 ? y+9 : y,size,HEAVY,WHITE);
            x+=p.width(part,size,HEAVY)-2;
        }
        slash(p,16,y+21,x+44,y+17,3.4f,0,1,WHITE);
        strip(p,96,y+28,p.width("ReFantazio",25,SERIF)+46,34,WHITE,19);
        p.text("ReFantazio",119,y+53,25,SERIF,INK);
        p.unclip();
    }
    private float colonAt=130;
    private static final int CLOCK_W=604;   // from 8 to the page's edge
    private void readClock(Pictures p) {
        long ms=fixedClock>0 ? fixedClock : System.currentTimeMillis();
        if (ms/60000==minute && p.has("clock")) return;
        minute=ms/60000;
        clock.setTimeZone(java.util.TimeZone.getDefault()); clock.setTimeInMillis(ms);
        final String hour=String.format(Locale.ROOT,"%02d",clock.get(Calendar.HOUR_OF_DAY)), minutes=String.format(Locale.ROOT,"%02d",clock.get(Calendar.MINUTE));
        final String day=clock.getDisplayName(Calendar.DAY_OF_WEEK,Calendar.LONG,Locale.ENGLISH), date=(clock.get(Calendar.MONTH)+1)+"/"+clock.get(Calendar.DAY_OF_MONTH);
        p.paint("clock",CLOCK_W,170,1,q -> {
            q.turn(-6,120,90);
            // The game's numerals are wider than others: they give way when the weekday would not fit beside them.
            float w=q.width(day,22,SERIF)+36, room=CLOCK_W-26-14-30-4+18-w, wide=q.width(hour,104,HEAVY)+q.width(minutes,104,HEAVY);
            float size=wide>room ? 104*room/wide : 104;
            shaded(q,hour,14,118,size,HEAVY,WHITE);
            colonAt=14+q.width(hour,size,HEAVY)+15;
            shaded(q,minutes,colonAt+15,118,size,HEAVY,WHITE);
            float x=colonAt+15+q.width(minutes,size,HEAVY)+4;
            strip(q,x-18,84,w,31,WHITE,7);
            q.text(day,x,107,22,SERIF,INK);
            q.text(date,x+16,136,22,ITALIC,WHITE);
            q.unclip();
        });
    }

    private void card(Pictures p,float h,long now) {
        need(p,"plate"); need(p,"rete");
        if (stale[CARD] || !p.has("card")) { p.paint("card",WIDTH,h,1,q -> cardGround(q,h)); stale[CARD]=false; }
        readClock(p);
        p.put("card",0,0,1,1,1);
        boolean starting=show.part!=TITLE && show.part!=GAME;
        float t=show.still ? 0 : (now-born)/1000f, cx=452, cy=h*0.52f;
        // The astrolabe: its plate and its stars go round against each other, the rule with the seconds.
        p.turn(t*(starting ? 5 : 2),cx,cy); p.put("plate",cx-220*0.86f,cy-220*0.86f,0.86f,0.86f,0.75f); p.unclip();
        p.turn(-t*(starting ? 8 : 3.2f),cx,cy); p.put("rete",cx-160*0.92f,cy-160*0.92f,0.92f,0.92f,0.85f); p.unclip();
        double rule=Math.toRadians(-90+(show.still ? 0 : (now/1000.0%60)*6));
        float rx=(float)Math.cos(rule), ry=(float)Math.sin(rule);
        slash(p,cx-rx*48,cy-ry*48,cx+rx*172,cy+ry*172,6,0,1,MAGENTA);
        p.box(cx-6,cy-6,12,12,6,WHITE); p.box(cx-3,cy-3,6,6,3,INK);
        // Dust of gold and paper drifts across.
        for (int i=0;i<16;++i) {
            float speed=5+4*Math.abs(rough(200+i)), x=((rough(220+i)+1)*350+t*speed*1.7f)%700-40, y=h-((rough(240+i)+1)*h/2+t*speed)%(h+20);
            float glow=0.35f+0.3f*(float)Math.sin(t*0.9f+i*2.1f), q=0.8f+1.3f*Math.abs(rough(260+i));
            p.box(x,y,2*q,1.6f*q,q,alpha(i%3==0 ? GOLD : WHITE,(int)(255*glow)));
        }
        p.put("clock",8,h-176,1,1,1);
        float bright=show.still || now/1000%2==0 ? 1 : 0.35f;
        p.turn(-6,128,h-86);
        mark(p,8+colonAt,h-176+72,7,bright); mark(p,8+colonAt,h-176+100,7,bright);
        p.unclip();
        if (starting) {
            need(p,"under");
            p.text("Getting the game ready",44,h*0.515f,23,ITALIC,WHITE);
            float cycle=show.still ? 0.8f : t%2.4f, a=ease(span(cycle,1.3f,2.3f)), b=ease(span(cycle,0,1.1f));
            write(p,"under",420,26,34,h*0.515f+4,a*0.62f,b*0.62f,1);
        }
    }
    private final float[] diamond=new float[8];
    private void mark(Painter p,float x,float y,float r,float alpha) {
        diamond[0]=x; diamond[1]=y-r; diamond[2]=x+r*0.7f; diamond[3]=y; diamond[4]=x; diamond[5]=y+r; diamond[6]=x-r*0.7f; diamond[7]=y;
        p.shape(diamond,alpha(WHITE,(int)(255*alpha)));
    }
}
