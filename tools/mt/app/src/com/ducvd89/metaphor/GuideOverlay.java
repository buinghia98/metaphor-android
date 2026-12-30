// SPDX-License-Identifier: GPL-3.0-or-later
// What it shows follows p3r-android's on-screen guide (guide/DayPanel.java, BattlePage.compact; the owner's own port).
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import static com.ducvd89.metaphor.GuideArt.*;
import static com.ducvd89.metaphor.GuidePages.*;

/** The guide over the game: only today's open tasks, or in a fight the enemies; nothing on any other screen. Drawn
 *  without Android's classes. Sizes are in units of a panel 300 wide; it takes no touches. */
final class GuideOverlay {
    /** Where the panel stands, chosen for the field and for a fight apart. Automatic: on the field below the mission at
     *  the right, above the date; in a fight the top right, past the turn marks and above the party. */
    static final String[] PLACES={"Automatic","Top left","Top right","Bottom left","Bottom right"};
    static final float W=300;

    private final GuidePages pages;       // the book, the state, the enemies and the ticks are the guide's
    GuideOverlay(GuidePages pages) { this.pages=pages; }

    /** The day's entry when the game is on a day the guide has, with something left to do; else null. */
    private GuideBook.Entry today() {
        if (pages.book==null || !pages.state.mode.equals("field") || pages.state.date<0) return null;
        GuideBook.Entry e=pages.book.entries.get(pages.book.find(pages.state.date));
        if (pages.state.date<e.from || pages.state.date>e.to) return null;
        for (GuideBook.Period p:e.periods) for (GuideBook.Action a:p.actions) if (!pages.done.contains(key(e,a))) return e;
        return null;
    }
    boolean shows() { return pages.state.mode.equals("battle") ? !pages.state.foes.isEmpty() : today()!=null; }

    /** Draws the panel on a screen of sw by sh units; returns its rectangle {x,y,w,h}, or null when nothing shows. */
    float[] draw(Painter p,float sw,float sh,int fieldPlace,int fightPlace) {
        if (!shows()) return null;
        boolean fight=pages.state.mode.equals("battle");
        int place=fight ? fightPlace : fieldPlace, columns=1;
        float margin=8, w=W, h, most=sh*(place==0 ? 0.27f : 0.42f);
        List<Kind> kinds=null;
        if (fight) {
            kinds=kinds();
            h=enemies(p,kinds,false,0,0,1);
            if (h>sh*0.78f) { columns=2; w=2*W+6; h=enemies(p,kinds,false,0,0,2); }
        } else h=tasks(p,false,0,0,most);
        float x=margin, y;
        switch (place) {
            case 1: y=margin; break;
            case 2: x=sw-w-margin; y=margin; break;
            case 3: y=sh-h-margin; break;
            case 4: x=sw-w-margin; y=sh-h-margin; break;
            default: x=sw-w-margin; y=fight ? margin : sh*0.12f;
        }
        y=Math.max(margin,Math.min(y,sh-h-margin));
        wash(p,x,y,w,h);
        if (fight) enemies(p,kinds,true,x,y,columns); else tasks(p,true,x,y,most);
        return new float[]{x,y,w,h};
    }
    /** A faint ink wash with a brush edge, so that the words read on bright streets. */
    private static void wash(Painter p,float x,float y,float w,float h) {
        p.shape(new float[]{x-4,y+3, x+w*0.5f,y-3, x+w+6,y+1, x+w-2,y+h*0.5f, x+w+2,y+h+2, x+w*0.45f,y+h+5, x-6,y+h-1, x-2,y+h*0.5f},0xb2080b0d);
        p.line(x-12,y+2,x+w*0.6f,y+1,1,0x90f4f1e8);
        p.line(x+w*0.35f,y+h+1,x+w+14,y+h,1,0x90f4f1e8);
    }

    private float tasks(Painter p,boolean draw,float x,float y,float most) {
        GuideBook.Entry e=today();
        float from=y, pad=10, size=17, inner=W-2*pad-16;
        int left=0;
        y+=4;
        for (GuideBook.Period period:e.periods) {
            String head=period.time;
            for (GuideBook.Action a:period.actions) {
                if (pages.done.contains(key(e,a))) continue;
                List<String> lines=wrap(p,a.text,size,SERIF,inner);
                if (lines.size()>3) { lines=new ArrayList<>(lines.subList(0,3)); lines.set(2,lines.get(2)+" ..."); }
                float need=lines.size()*21+6+(head.isEmpty() ? 0 : 24);
                if (left>0 || y+need-from>most-20 && y>from+10) { ++left; continue; }
                if (!head.isEmpty()) {
                    if (draw) { p.text(head,x+pad,y+18,16,HEAVY,TEAL); p.line(x+pad+p.width(head,16,HEAVY)+8,y+12,x+W-pad,y+11,1,0x60f4f1e8); }
                    y+=24; head="";
                }
                if (draw) diamond(p,x+pad+4,y+size-4,5,WHITE);
                for (String l:lines) { if (draw) p.text(l,x+pad+16,y+size,size,SERIF,WHITE); y+=21; }
                y+=6;
            }
        }
        if (left>0) { if (draw) p.text("and "+left+" more",x+pad+16,y+17,16,ITALIC,WHITE); y+=23; }
        return y+4-from;
    }

    private List<Kind> kinds() {
        Map<String,Kind> byId=new LinkedHashMap<>();
        for (GuideData.Foe foe:pages.state.foes) byId.computeIfAbsent(foe.id,id -> new Kind(id,pages.enemies.get(id))).foes.add(foe);
        return new ArrayList<>(byId.values());
    }

    private float enemies(Painter p,List<Kind> kinds,boolean draw,float x,float y,int columns) {
        float whole=4;
        for (int i=0;i<kinds.size();i+=columns) {
            float h=0;
            for (int c=0;c<columns && i+c<kinds.size();++c) h=Math.max(h,enemy(p,kinds.get(i+c),draw,x+c*(W+6),y+whole,kinds.size()>3));
            whole+=h;
        }
        return whole+2;
    }
    /** Name; a bar with its numbers beside it; the weakness; then what to avoid (nulled, repelled or drained), with words,
     *  or in a crowd as signs beside the weakness. Nothing smaller than 16 units (26 points on a 1080 screen). */
    private float enemy(Painter p,Kind k,boolean draw,float x,float y,boolean crowd) {
        float top=y, pad=10, inner=W-2*pad;
        boolean alive=k.alive();
        String name=k.name()+(k.foes.size()>1 ? " \u00d7"+k.foes.size() : "");
        float ns=19;
        while (ns>16 && p.width(name,ns,BOLD)>inner) ns-=1;
        while (name.length()>4 && p.width(name,ns,BOLD)>inner) name=name.substring(0,name.length()-1);
        if (draw) p.text(name,x+pad,y+19,ns,BOLD,alive ? WHITE : DIM);
        y+=23;
        for (GuideData.Foe f:k.foes) {
            if (f.maxhp<=0) continue;
            int hp=f.alive ? Math.max(0,f.hp) : 0;
            if (draw) {
                float room=150, bw=room*Math.min(1f,hp/(float)f.maxhp), was=room*Math.min(1f,pages.trailing(f)/f.maxhp);
                p.line(x+pad,y+8,x+pad+room,y+8,2,0x90f4f1e8);
                if (was>bw+1) stroke(p,x+pad,y+4,was,9,ROSE,7+k.id.hashCode());
                if (bw>2) stroke(p,x+pad,y+4,bw,9,TEAL,f.hp+k.id.hashCode());
                p.text(hp+"/"+f.maxhp,x+pad+room+14,y+14,16,ITALIC,f.alive ? WHITE : DIM);
            }
            y+=18;
        }
        if (!alive) {                       // fallen: the name struck through, nothing more to say
            if (draw) stroke(p,x+pad-4,top+12,Math.min(inner,p.width(name,ns,BOLD)+16),3,ROSE,k.id.hashCode());
            return y+8-top;
        }
        List<String> weak=k.takes("weak"), avoid=new ArrayList<>();
        for (String way:new String[]{"drain","repel","null"}) avoid.addAll(k.takes(way));
        float after=x+pad+2;
        if (weak.isEmpty()) {
            String none=k.enemy==null ? "Nothing known" : "No weakness";
            if (draw) p.text(none,x+pad,y+20,17,ITALIC,PALE);
            after=x+pad+p.width(none,17,ITALIC)+12;
            y+=27;
        } else {
            float wanted=14;
            for (String element:weak) wanted+=p.width(capital(element),19,BOLD)+19*1.85f;
            if (draw) strip(p,x+pad-4,y+2,Math.min(inner+4,wanted),27,MAGENTA,k.id.hashCode()+1);
            after=x+pad+Math.min(inner+4,wanted)+6;
            y=flow(p,draw,weak,null,x+pad+2,y+4,inner-4,19,BOLD,WHITE)+5;
        }
        if (avoid.isEmpty()) return y+6-top;
        float label=p.width("not",16,ITALIC);
        if (crowd && after+label+6+avoid.size()*22<=x+W-pad) {      // beside the weakness: signs only
            if (draw) {
                p.text("not",after,y-11,16,ITALIC,GOLD);
                float at=after+label+14;
                for (String element:avoid) { sign(p,element,at,y-16,8.5f,GOLD); at+=22; }
            }
        } else {
            if (draw) p.text("not",x+pad,y+16,16,ITALIC,GOLD);
            y=flow(p,draw,avoid,null,x+pad+label+8,y+2,inner-label-8,16,SERIF,GOLD);
        }
        return y+6-top;
    }
}
