// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.Collections;
import javax.imageio.ImageIO;

/** The moves drawn on made-up runs of a game (GuideStage); with a folder it also writes a strip of pictures of each. */
public final class FilmTest {
    static int checks;
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); ++checks; }

    final GuidePages pages=new GuidePages();
    final GuideShow show=new GuideShow();
    final GuideStage stage=new GuideStage(pages,show);
    final GuideTest.Awt screen=new GuideTest.Awt();
    long now=100000, frames;
    boolean framed=true;
    GuideData.State state;
    FilmTest() {
        String json=GuideMaker.make(Collections.singletonList(GuideTest.page()));
        pages.book=GuideBook.read(json);
        pages.weekdays=java.util.Arrays.asList("Oneday","Twoday","Threeday","Fourday","Fiveday");
        pages.enemies=GuideData.enemies("{\"enemies\":{\"0\":{\"name\":\"Paper Ogre\",\"level\":4,\"aff\":{\"fire\":\"weak\",\"ice\":\"resist\",\"wind\":\"repel\"},\"skills\":[\"Big Swing\"]},"
            +"\"1\":{\"name\":\"Tin Heron\",\"level\":6,\"aff\":{\"pierce\":\"weak\",\"dark\":\"null\"},\"skills\":[\"Ink Splash\"]}}}");
        stage.fixedClock=1798619220000L;
        for (int i=0;i<170;++i) stage.rate.count(i*1000,i*30-(i%23==0 ? 6 : 0));
        show.opened();
    }
    static final java.util.List<String> TIMES=java.util.Arrays.asList("Dawn","Morning","Forenoon","Afternoon","Dusk","Night","Midnight");
    void is(String text) {
        GuideData.State s=GuideData.state(text);
        GuideData.name(s,pages.weekdays,TIMES);
        state=s; pages.state(s); stage.changed(GuideShow.DAY); stage.changed(GuideShow.FIGHT);
        show.look(now,framed,s);
    }
    BufferedImage picture() {
        show.look(now,framed,state);
        stage.draw(screen,540,now); ++frames;
        return screen.image;
    }
    /** `n` pictures, `step` ms apart, from now on, four beside each other. */
    void film(File folder,String name,int n,long step) throws Exception {
        final int w=465, h=405, across=4;
        BufferedImage strip=new BufferedImage(across*w,(n+across-1)/across*h,BufferedImage.TYPE_INT_RGB);
        Graphics2D g=strip.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_INTERPOLATION,RenderingHints.VALUE_INTERPOLATION_BICUBIC);
        for (int i=0;i<n;++i,now+=step) {
            BufferedImage p=picture();
            if (folder==null) continue;
            g.drawImage(p.getScaledInstance(w-4,h-4,java.awt.Image.SCALE_AREA_AVERAGING),i%across*w+2,i/across*h+2,null);
        }
        if (folder!=null) ImageIO.write(strip,"png",new File(folder,"film-"+name+".png"));
    }
    void rest(long ms) { for (long end=now+ms;now<end;now+=100) picture(); }
    void still(File folder,String name) throws Exception { picture(); if (folder!=null) ImageIO.write(screen.image,"png",new File(folder,name+".png")); }

    static final String FOES="enemy1=0,12,180,260,1\nenemy2=1,9,90,140,1\n";
    public static void main(String[] args) throws Exception {
        File out=args.length>0 ? new File(args[0]) : null;
        FilmTest f=new FilmTest();
        f.framed=false; f.is(""); f.rest(1500); f.still(out,"card-starting");
        f.framed=true; f.is("mode=title\n"); f.rest(1000); f.still(out,"card-title");
        f.now+=300;
        f.is("mode=field\nmonth=6\nday=8\ntime=3\nfight=0\n"); f.film(out,"1-start-card",12,54);
        f.rest(4000); f.still(out,"rest-day");
        f.is("mode=field\nmonth=6\nday=9\ntime=3\nfight=0\n"); f.film(out,"2-day-turn",12,142); f.rest(400);
        check(f.show.move==GuideShow.NONE,"the turn is over");
        f.is("mode=field\nmonth=6\nday=12\ntime=3\nfight=0\n"); f.film(out,"3-three-days",16,158); f.rest(400);
        f.is("mode=field\nmonth=6\nday=12\ntime=3\nfight=1\n"); f.film(out,"4-cover-in",12,50);
        f.rest(1600); f.still(out,"cover-held"); f.film(out,"5-cover-held",4,700);
        f.is("mode=battle\nmonth=6\nday=12\ntime=3\nfight=2\n"+FOES); f.film(out,"6-cover-opens",12,38);
        f.rest(600); f.still(out,"rest-fight");
        f.is("mode=battle\nmonth=6\nday=12\ntime=3\nfight=2\n"+FOES.replace("180","70")); f.pages.trailAt=0.4f; f.still(out,"rest-fight-blow"); f.pages.trailAt=1;
        f.is("mode=field\nmonth=6\nday=12\ntime=5\nfight=0\n"); f.rest(400); f.film(out,"7-fight-over",12,46); f.rest(400);
        f.show.opened(); f.is("mode=field\nmonth=6\nday=12\ntime=5\nfight=1\n"); f.rest(300); f.is("mode=battle\nmonth=6\nday=12\nfight=2\n"+FOES); f.film(out,"8-from-the-side",8,50); f.rest(300);
        f.is("mode=field\nmonth=6\nday=12\ntime=5\nfight=0\n"); f.rest(1500);
        GuidePages.Hit next=null; for (GuidePages.Hit h:f.pages.hits) if (h.action.equals("next")) next=h;
        f.pages.tap(next.x+4,next.y+4); f.stage.changed(GuideShow.DAY); f.show.leaf(true,f.now); f.film(out,"9-leaf",8,40); f.rest(400);
        // The cover over a turning day, and one that goes without enemies.
        f.is("mode=field\nmonth=6\nday=13\ntime=5\nfight=0\n"); f.rest(500); f.is("mode=field\nmonth=6\nday=13\ntime=5\nfight=1\n"); f.film(out,"10-cover-over-turn",8,60);
        f.is("mode=field\nmonth=6\nday=13\ntime=5\nfight=0\n"); f.film(out,"11-cover-goes",8,38); f.rest(400);
        check(f.show.page==GuideShow.DAY && f.show.move==GuideShow.NONE,"all at rest");
        // At rest nothing is painted again, whatever is drawn.
        int painted=f.screen.painted; f.rest(3000);
        check(f.screen.painted==painted,"nothing is painted again at rest");
        check(!f.screen.has("numeral 0") && !f.screen.has("time"),"a turn's pictures are let go");
        // Android's animations off: every step has a picture.
        f.show.still=true; f.is("mode=field\nmonth=6\nday=14\ntime=5\nfight=1\n"); f.rest(300); f.still(out,"cover-still"); f.is("mode=title\n"); f.rest(300);
        System.out.println("PASS: guide's moves ("+checks+" checks, "+f.frames+" pictures; at most "+f.screen.most+" kept, "+(f.screen.points>>20)+" MiB)");
    }
}
