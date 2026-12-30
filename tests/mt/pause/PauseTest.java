// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.awt.Color;
import java.awt.Graphics2D;
import java.awt.GradientPaint;
import java.io.File;
import java.util.Random;
import javax.imageio.ImageIO;

/** The rules of the pause and of its notification, and the pause screen drawn over a stand-in for the game. */
public final class PauseTest {
    private static int checks;
    private static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); ++checks; }
    private static final int DOWN=0, UP=1, A=96, B=97, START=108, VOLUME=24;

    private static void pauses() {
        PauseState s=new PauseState();
        s.pause(); check(!s.held(),"nothing to pause without a game");
        s.left(true,false,false); check(s.held() && !s.byPlayer(),"left before a game runs");
        s.started(); check(s.held(),"a game that starts while nobody looks is held");
        s.back(); check(!s.held(),"and goes on when somebody does");

        s.pause(); s.pause(); check(s.held() && s.byPlayer(),"paused, asked for twice");
        s.goOn(); check(!s.held(),"one going on is enough");
        s.pause(); s.goOn(); s.pause(); check(s.held(),"quickly after one another: the last one counts");
        s.left(false,false,false); s.back(); check(s.held() && s.byPlayer(),"the player's pause outlasts leaving");
        s.goOn();

        s.left(true,false,false); check(s.held() && s.byPlayer(),"left");
        s.back(); check(s.held() && s.byPlayer(),"it waits on the return");
        s.goOn(); check(!s.held(),"until the player goes on");
        s.left(true,false,false); s.goOn(); check(s.held() && !s.byPlayer(),"Continue in the notification: still away");
        s.back(); check(!s.held(),"and on the return it runs");
        s.left(false,false,false); s.back(); check(!s.held(),"the switch is off: it goes on by itself");
        s.left(true,true,false); check(s.held(),"our own file chooser holds it too"); s.back(); check(!s.held(),"but is no leaving");
        s.left(true,false,true); s.back(); check(!s.held(),"a question of the game waits there itself");

        s.pause(); s.ended(); check(!s.held() && !s.byPlayer(),"the game ends while paused");
        s.back(); s.started(); check(!s.held(),"Restart: the new game runs");
        s.left(true,false,false); s.ended(); s.back(); check(!s.byPlayer(),"it ended while away: no pause without a game");
    }

    private static int key(PauseState s,int action,int code,int repeat) { return s.key(action,code,0,repeat,code!=VOLUME); }
    private static void keys() {
        for (int go:new int[]{A,START}) {
            PauseState s=new PauseState(); s.started();
            check(key(s,DOWN,go,0)==PauseState.PASS && key(s,UP,go,0)==PauseState.PASS,"playing: the game's");
            s.pause();
            check(key(s,UP,go,0)==PauseState.SWALLOW && s.held(),"the end of the press that paused");
            check(key(s,DOWN,go,3)==PauseState.SWALLOW && s.held(),"a key held since before does not go on");
            check(key(s,DOWN,B,0)==PauseState.SWALLOW && key(s,UP,B,0)==PauseState.SWALLOW && s.held(),"another button");
            check(key(s,DOWN,VOLUME,0)==PauseState.PASS,"the volume keys stay the system's");
            check(key(s,DOWN,go,0)==PauseState.GO_ON && !s.held(),"goes on");
            check(key(s,DOWN,go,1)==PauseState.SWALLOW && key(s,DOWN,go,2)==PauseState.SWALLOW,"its repeats");
            check(key(s,DOWN,B,0)==PauseState.PASS,"another button is the game's at once");
            check(key(s,UP,go,0)==PauseState.SWALLOW,"and its end");
            check(key(s,DOWN,go,0)==PauseState.PASS && key(s,UP,go,0)==PauseState.PASS,"the next press is the game's");
            s.pause(); key(s,DOWN,go,0);           // its end is never seen (the menu took it)
            check(key(s,DOWN,go,0)==PauseState.PASS && key(s,UP,go,0)==PauseState.PASS,"a lost end does not eat the next press");
        }
        PauseState s=new PauseState(); s.started(); s.pause();
        check(s.key(DOWN,0,304,0,true)==PauseState.GO_ON && s.key(UP,0,304,0,true)==PauseState.SWALLOW,"a pad Android has no name for");
    }

    /** Android's side: a stop before the service has shown itself ends the app. */
    private static void service() {
        HoldState h=new HoldState();
        check(h.want(false,false)==HoldState.NOTHING,"no game, no service");
        check(h.want(true,false)==HoldState.START && h.want(true,false)==HoldState.NOTHING,"started once");
        check(h.shown(),"wanted");
        check(h.want(true,true)==HoldState.TELL && h.want(true,true)==HoldState.NOTHING && h.paused(),"the words follow");
        check(h.want(false,false)==HoldState.STOP && h.want(false,false)==HoldState.NOTHING,"stopped once"); h.gone();
        check(h.want(true,false)==HoldState.START && h.want(false,false)==HoldState.NOTHING && !h.shown(),"a stop that comes early waits"); h.gone();
        check(h.want(true,false)==HoldState.START,"and it can come again"); h.refused();
        check(h.want(true,false)==HoldState.START,"Android refused: tried again"); h.shown();

        // At random against a stand-in for Android, which handles requests later and in their order.
        for (int seed=0;seed<2000;++seed) {
            Random r=new Random(seed);
            HoldState s=new HoldState();
            java.util.ArrayDeque<Integer> android=new java.util.ArrayDeque<>();
            boolean game=false, up=false, promised=false;
            for (int i=0;i<60;++i) {
                if (i<50 && r.nextBoolean()) {
                    game=r.nextBoolean();
                    int d=s.want(game,r.nextBoolean());
                    if (d==HoldState.START) { check(!promised,"one start at a time"); promised=true; android.add(1); }
                    if (d==HoldState.STOP) { check(!promised,"never stopped before it has shown itself"); android.add(0); }
                    if (d==HoldState.TELL) check(up,"told while it is there");
                } else if (!android.isEmpty()) {
                    if (android.poll()==1) { up=true; promised=false; if (!s.shown()) android.addFirst(0); }
                    else if (up) { up=false; s.gone(); }
                }
            }
            while (!android.isEmpty()) if (android.poll()==1) { up=true; promised=false; if (!s.shown()) android.addFirst(0); } else if (up) { up=false; s.gone(); }
            check(up==game,"in the end it is there when a game runs, seed "+seed);
        }
    }

    private static void still(String folder,int style,String name) throws Exception {
        MenuTest.Awt a=new MenuTest.Awt();
        Graphics2D g=a.g;
        g.setPaint(new GradientPaint(0,0,new Color(0xb9a47c),960,540,new Color(0x3e5a63))); g.fillRect(0,0,960,540);
        g.setPaint(new Color(0xd9c9a0)); g.fillOval(640,60,150,150);
        g.setPaint(new Color(0x59654f)); for (int i=0;i<9;++i) g.fillRect(i*118-20,250+(i*67)%110,76,320);
        PauseLook.draw(a,MenuTest.W,style);
        if (folder!=null) ImageIO.write(a.image,"png",new File(folder,name));
        check(true,"drawn");
    }

    public static void main(String[] args) throws Exception {
        pauses(); keys(); service();
        String folder=args.length>0 ? args[0] : null;
        for (int style=0;style<3;++style) still(folder,style,"pause-"+ButtonNames.VALUES[style]+".png");
        System.out.println("pause: "+checks+" checks");
    }
}
