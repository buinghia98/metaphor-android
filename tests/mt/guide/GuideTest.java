// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.awt.Color;
import java.awt.Font;
import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.Collections;
import javax.imageio.ImageIO;

/** The guide's logic and pages on made-up data; with a folder as argument it also writes a picture of each page. */
public final class GuideTest {
    static final class Awt implements GuidePages.Pictures {
        BufferedImage image=new BufferedImage(1240,1080,BufferedImage.TYPE_INT_RGB);
        Graphics2D g=image.createGraphics();
        // The kept pictures, as CanvasPainter keeps them.
        private static final class Kept { BufferedImage image; float unit; }
        final java.util.Map<String,Kept> kept=new java.util.HashMap<>();
        int painted, most; long points;
        Awt(BufferedImage other,float unit) { on(other,unit); }
        public boolean has(String key) { return kept.containsKey(key); }
        public void paint(String key,float w,float h,float fine,java.util.function.Consumer<GuidePages.Painter> art) {
            Kept k=new Kept(); k.unit=2*fine;
            k.image=new BufferedImage((int)Math.ceil(w*k.unit),(int)Math.ceil(h*k.unit),BufferedImage.TYPE_INT_ARGB);
            kept.put(key,k); ++painted; most=Math.max(most,kept.size());
            long all=0; for (Kept q:kept.values()) all+=4L*q.image.getWidth()*q.image.getHeight(); points=Math.max(points,all);
            art.accept(new Awt(k.image,k.unit));
        }
        public void rename(String from,String to) { Kept k=kept.remove(from); if (k!=null) kept.put(to,k); else kept.remove(to); }
        public void drop(String key) { kept.remove(key); }
        private void draw(Kept k,float u,float v,float w,float h,float x,float y,float sx,float sy,float alpha) {
            if (w<=0 || h<=0 || alpha<=0) return;
            Graphics2D q=(Graphics2D)g().create();
            q.setRenderingHint(RenderingHints.KEY_INTERPOLATION,RenderingHints.VALUE_INTERPOLATION_BILINEAR);
            q.setComposite(java.awt.AlphaComposite.getInstance(java.awt.AlphaComposite.SRC_OVER,Math.min(1,alpha)));
            q.translate(x,y); q.scale(sx,sy);
            q.clip(new java.awt.geom.Rectangle2D.Float(u,v,w,h));
            q.scale(1/k.unit,1/k.unit);
            q.drawImage(k.image,0,0,null);
            q.dispose();
        }
        private Kept kept(String key) { Kept k=kept.get(key); if (k==null) throw new AssertionError("not painted: "+key); return k; }
        public void put(String key,float x,float y,float sx,float sy,float alpha) { Kept k=kept(key); draw(k,0,0,k.image.getWidth()/k.unit,k.image.getHeight()/k.unit,x,y,sx,sy,alpha); }
        public void part(String key,float u,float v,float w,float h,float x,float y,float alpha) { draw(kept(key),u,v,w,h,x,y,1,1,alpha); }

        void on(BufferedImage other,float unit) {
            image=other; g=other.createGraphics(); g.scale(unit,unit);
            g.setRenderingHint(RenderingHints.KEY_ANTIALIASING,RenderingHints.VALUE_ANTIALIAS_ON);
            g.setRenderingHint(RenderingHints.KEY_TEXT_ANTIALIASING,RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
        }
        Awt() {
            g.scale(2,2);
            g.setRenderingHint(RenderingHints.KEY_ANTIALIASING,RenderingHints.VALUE_ANTIALIAS_ON);
            g.setRenderingHint(RenderingHints.KEY_TEXT_ANTIALIASING,RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
        }
        private Font font(float size,int font) {
            // Stand-ins for the game's high-contrast serif.
            if (font==GuidePages.HEAVY) return new Font("Times New Roman",Font.BOLD|Font.ITALIC,1).deriveFont(java.awt.geom.AffineTransform.getScaleInstance(1.35,1)).deriveFont(size);
            return new Font(font==0 ? "Times New Roman" : "Bodoni 72",font==0 ? Font.PLAIN : font==1 ? Font.BOLD : Font.BOLD|Font.ITALIC,1).deriveFont(size);
        }
        private final java.util.ArrayDeque<Graphics2D> saved=new java.util.ArrayDeque<>();
        private Graphics2D cur;
        private Graphics2D g() { return cur!=null ? cur : g; }
        private Graphics2D paint(int color) { Graphics2D q=g(); q.setPaint(new Color(color,true)); return q; }
        public void box(float x,float y,float w,float h,float round,int color) { paint(color).fill(new java.awt.geom.RoundRectangle2D.Float(x,y,w,h,round*2,round*2)); }
        public void shape(float[] xy,int color) {
            java.awt.geom.Path2D.Float path=new java.awt.geom.Path2D.Float();
            path.moveTo(xy[0],xy[1]);
            for (int i=2;i<xy.length;i+=2) path.lineTo(xy[i],xy[i+1]);
            path.closePath();
            paint(color).fill(path);
        }
        public void fade(float x,float y,float w,float h,int top,int bottom) {
            g().setPaint(new java.awt.GradientPaint(x,y,new Color(top,true),x,y+h,new Color(bottom,true)));
            g().fill(new java.awt.geom.Rectangle2D.Float(x,y,w,h));
        }
        public void line(float x1,float y1,float x2,float y2,float width,int color) {
            paint(color).setStroke(new java.awt.BasicStroke(width));
            g().draw(new java.awt.geom.Line2D.Float(x1,y1,x2,y2));
        }
        public void arc(float cx,float cy,float r,float from,float sweep,float width,int color) {
            paint(color).setStroke(new java.awt.BasicStroke(width));
            g().draw(new java.awt.geom.Arc2D.Float(cx-r,cy-r,2*r,2*r,-from,-sweep,java.awt.geom.Arc2D.OPEN));
        }
        public void text(String s,float x,float y,float size,int font,int color) {
            paint(color).setFont(font(size,font));
            if (font!=GuidePages.HEAVY) { g().drawString(s,x,y); return; }
            g().setStroke(new java.awt.BasicStroke(size*0.03f));
            java.awt.Shape shape=font(size,font).createGlyphVector(g().getFontRenderContext(),s).getOutline(x,y);
            g().fill(shape); g().draw(shape);
        }
        public float width(String s,float size,int font) { return (float)font(size,font).getStringBounds(s,g.getFontRenderContext()).getWidth(); }
        private void save() { saved.push(g()); cur=(Graphics2D)g().create(); }
        public void turn(float degrees,float cx,float cy) { save(); cur.rotate(Math.toRadians(degrees),cx,cy); }
        public void clip(float x,float y,float w,float h) { save(); cur.clip(new java.awt.geom.Rectangle2D.Float(x,y,w,h)); }
        public void unclip() { cur.dispose(); cur=saved.pop(); }
    }

    static int checks;
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); ++checks; }

    static String page() {
        StringBuilder b=new StringBuilder("<html><p>1/1 not the article</p><div class=\"entry-content\"><p>Welcome to a made-up page.</p>");
        for (int i=0;i<45;++i) {
            String date=String.format("%02d/%02d",6+i/30,1+i%30);
            b.append("<p><strong>").append(i==3 ? "06/04 &#8211; 06/06" : date).append("</strong></p>\n<ul>\n");
            if (i==4 || i==5) { b.setLength(b.lastIndexOf("<p><strong>")); continue; }
            b.append("<li><strong>Afternoon</strong>\n<ul>\n<li>Made Street &#8211; Pick up the <strong>Wooden Spoon</strong> behind the stall. <strong>(1/9)</strong></li>\n")
             .append("<li>Talk to the <span style=\"color: #ff0000\">ferry keeper</span> about item ").append(i)
             .append(" and then walk all the way back to the square before the bell rings for the evening.</li>\n</ul>\n</li>\n")
             .append("<li><strong>Night</strong>\n<ul>\n<li>Rest. <strong>(+2 Patience)</strong></li>\n</ul>\n</li>\n</ul>\n");
        }
        return b.append("<p>Thanks for reading.</p></div></article><article><p>5/3</p></article></html>").toString();
    }

    static void picture(GuidePages pages,int page,File folder,String name) throws Exception {
        Awt a=new Awt();
        pages.draw(a,540,page);
        if (folder!=null) ImageIO.write(a.image,"png",new File(folder,name+".png"));
    }

    /** Taps the first thing of that action found on the page. */
    static String tap(GuidePages pages,String starts) {
        for (int y=2;y<540;y+=6) for (int x=2;x<620;x+=12) for (GuidePages.Hit h:pages.hits)
            if (h.action.startsWith(starts) && x>=h.x && x<=h.x+h.w && y>=h.y && y<=h.y+h.h) return pages.tap(x,y);
        return null;
    }

    /** The overlay on a 1920x1080 screen at the middle size, over the picture given if any. */
    static float[] over(GuideOverlay o,File behind,File folder,String name) throws Exception {
        BufferedImage screen=new BufferedImage(1920,1080,BufferedImage.TYPE_INT_RGB);
        Graphics2D g=screen.createGraphics();
        if (behind!=null) g.drawImage(ImageIO.read(behind),0,0,1920,1080,null);
        else { g.setColor(new Color(0x9a958a)); g.fillRect(0,0,1920,1080); }
        float unit=1920*0.25f/GuideOverlay.W;
        Awt a=new Awt();
        a.on(screen,unit);
        float[] r=o.draw(a,1920/unit,1080/unit,0,0);
        float[] shown=r==null ? null : new float[]{r[0],r[1],r[2],r[3]};
        if (folder!=null) ImageIO.write(screen,"png",new File(folder,name+".png"));
        return shown;
    }

    public static void main(String[] args) throws Exception {
        File out=args.length>0 ? new File(args[0]) : null;
        String json=GuideMaker.make(Collections.singletonList(page()));
        check(json!=null,"a guide is made");
        check(GuideMaker.make(Collections.singletonList("<div class=\"entry-content\"><p>06/02</p></div>"))==null,"too few days");
        GuideBook book=GuideBook.read(json);
        check(book!=null && book.entries.size()==43,"entries "+(book==null ? 0 : book.entries.size()));
        GuideBook.Entry first=book.entries.get(0);
        check(first.from==601 && first.periods.size()==2,"first day");
        check(first.periods.get(0).time.equals("Afternoon") && first.periods.get(1).time.equals("Night"),"times");
        check(first.periods.get(0).actions.size()==2 && first.periods.get(0).actions.get(0).text.startsWith("Made Street \u2013 Pick"),"actions");
        check(first.periods.get(0).actions.get(0).highlight.contains("Wooden Spoon"),"bold is highlighted");
        check(first.periods.get(0).actions.get(1).highlight.contains("ferry keeper"),"colour is highlighted");
        check(book.entries.get(book.find(605)).from==604,"a day inside a span");
        check(book.entries.get(book.find(101)).from==601 && book.find(1231)==book.entries.size()-1,"outside the guide");
        check(!json.contains("Thanks for reading") && !json.contains("not the article"),"only the days");
        check(GuideBook.read("{}")==null && GuideBook.read("nonsense")==null && GuideBook.read("[1]")==null,"not a guide");
        check(GuideMaker.parts("<a href=\"https://x/p/2/\">2</a>","https://x/p/").size()==1,"parts");

        GuideData.State s=GuideData.state("seq=1\nmode=field\nmonth=6\nday=5\nweekday=Gladday\ntime=Dusk\n");
        check(s.date==605 && s.mode.equals("field") && s.time.equals("Dusk"),"state");
        check(GuideData.state("mode=title").date==-1,"date not known");
        GuideData.State numbered=GuideData.state("seq=1\nmode=battle\nweekday=1\ntime=9\nenemy1=7,4,120,220,1\n");
        GuideData.name(numbered,java.util.Arrays.asList("Oneday","Twoday"),java.util.Arrays.asList("Dawn"));
        check(numbered.weekday.equals("Twoday") && numbered.time.isEmpty() && numbered.foes.size()==1,"words for numbers, enemies from 1");

        check(GuideData.state("mode=field\nfight=1\n").fight==1 && s.fight==0,"the fight's sign, 0 when it is missing");

        final int day=GuideShow.DAY, fighting=GuideShow.FIGHT;
        GuidePages pages=new GuidePages();
        picture(pages,day,out,"empty");
        check("prepare".equals(tap(pages,"prepare")),"prepare can be tapped");
        pages.book=book;
        picture(pages,day,out,"day-unknown");
        check(tap(pages,"next")!=null && tap(pages,"today")==null,"without the game's date the page is turned by hand");
        pages.weekdays=java.util.Arrays.asList("Oneday","Twoday","Threeday","Fourday","Fiveday");
        pages.state(s);
        picture(pages,day,out,"day");
        check(pages.following(),"follows the game");
        check("ticked".equals(tap(pages,"tick ")) && pages.done.size()==1,"a task can be ticked");
        picture(pages,day,out,"day-ticked");
        tap(pages,"next"); picture(pages,day,out,"day-next");
        check(!pages.following(),"another day");
        pages.state(GuideData.state("mode=other\nmonth=6\nday=5\ntime=5\n"));
        check(!pages.following(),"a new time of day leaves the page that is read");
        check("today".equals(tap(pages,"today")) && pages.following(),"back to today");
        tap(pages,"previous");
        pages.state(GuideData.state("mode=field\nmonth=6\nday=7\ntime=5\n"));
        check(pages.following(),"a new day is followed");
        // The parts of the day.
        check(GuidePages.present(first,3)==0 && GuidePages.present(first,0)==0 && GuidePages.present(first,4)==1 && GuidePages.present(first,6)==1,"which part of the day it is");
        check(GuidePages.present(first,-1)==-1 && GuidePages.begins("")==-1 && GuidePages.begins("Forenoon")==2 && GuidePages.begins("Morning")==1,"not known");
        GuideBook.Entry long1=book.entries.get(book.find(620));
        for (int i=0;i<9;++i) long1.periods.get(0).actions.add(new GuideBook.Action("Another made-up thing to do, number "+i+", which goes on for more than one line of the page.",new java.util.ArrayList<>()));
        pages.state(GuideData.state("mode=field\nmonth=6\nday=20\ntime=3\n"));
        picture(pages,day,out,"day-long");
        check(pages.aim==0 && pages.scrolled()==0,"the afternoon is at the top");
        pages.state(GuideData.state("mode=field\nmonth=6\nday=20\ntime=5\n"));
        picture(pages,day,null,"");
        check(pages.aim>100,"the night has to be brought into view");
        pages.scrollTo(pages.aim);
        picture(pages,day,out,"day-night");
        pages.state(GuideData.state("mode=field\nmonth=9\nday=20\ntime=3\n"));
        picture(pages,day,out,"day-after");
        pages.state(s);

        StringBuilder all=new StringBuilder("{\"enemies\":{");
        String[] names={"Paper Ogre","Tin Heron","Glass Moth","Old Guardian of the Sunken Stair","Chalk Imp","Rope Serpent"};
        String[] aff={"\"fire\":\"weak\",\"ice\":\"resist\",\"light\":\"null\",\"wind\":\"repel\",\"dark\":\"drain\"",
            "\"elec\":\"weak\",\"pierce\":\"weak\",\"slash\":\"resist\"","\"wind\":\"weak\",\"strike\":\"null\"",
            "\"light\":\"weak\",\"fire\":\"repel\",\"ice\":\"drain\"","\"ice\":\"weak\",\"fire\":\"null\"","\"slash\":\"weak\",\"elec\":\"repel\""};
        for (int i=0;i<6;++i) all.append(i>0 ? "," : "").append("\"").append(i).append("\":{\"name\":\"").append(names[i])
            .append("\",\"level\":").append(4+i).append(",\"aff\":{").append(aff[i]).append("},\"skills\":[\"Big Swing\",{\"name\":\"Ink Splash\"}]}");
        pages.enemies=GuideData.enemies(all.append("}}").toString());
        check(pages.enemies.get("0").skills.size()==2,"skills");
        for (String[] fight:new String[][]{{"1","0"},{"3","0","1","2"},{"6","0","1","2","3","4","5"},{"group","0","0","1","1","1","2"}}) {
            StringBuilder b=new StringBuilder("mode=battle\n");
            for (int i=1;i<fight.length;++i) b.append("enemy").append(i).append("=").append(fight[i]).append(",12,").append(40*i).append(",260,")
                .append(fight[0].equals("3") && i==3 ? 0 : 1).append("\n");
            pages.state(GuideData.state(b.toString()));
            picture(pages,fighting,out,"battle-"+fight[0]);
            check(pages.foes.size()==fight.length-1,"a fight shows its enemies");
        }
        pages.state(GuideData.state("mode=battle\nenemy0=99,,,,\n"));
        picture(pages,fighting,out,"battle-unknown");
        check(pages.state.foes.get(0).alive,"not said: alive");
        pages.state(s);
        check(pages.foes.size()==1,"the last enemies stay for the page that leaves");
        // Over the game.
        GuideOverlay over=new GuideOverlay(pages);
        pages.done.clear();
        File behind=args.length>1 ? new File(args[1]) : null;
        for (String mode:new String[]{"title","other"}) { pages.state(GuideData.state("mode="+mode+"\nmonth=6\nday=5\n")); check(!over.shows(),"nothing over "+mode); }
        pages.state(GuideData.state("mode=field\n")); check(!over.shows(),"nothing without the date");
        pages.state(GuideData.state("mode=field\nmonth=12\nday=30\n")); check(!over.shows(),"nothing on a day without a page");
        pages.state(s); check(over.shows(),"today's tasks");
        over(over,behind,out,"over-day");
        for (GuideBook.Period period:book.entries.get(book.find(605)).periods) for (GuideBook.Action a:period.actions) pages.done.add(GuidePages.key(book.entries.get(book.find(605)),a));
        check(!over.shows(),"all done: away");
        for (int n:new int[]{1,3,6}) {
            StringBuilder b=new StringBuilder("mode=battle\n");
            for (int i=0;i<n;++i) b.append("enemy").append(i).append("=").append(i).append(",12,").append(40+30*i).append(",260,1\n");
            pages.state(GuideData.state(b.toString()));
            float[] r=over(over,behind,out,"over-battle-"+n);
            check(r!=null && r[1]>=0 && r[1]+r[3]<=1920*540/1080f && r[3]<=1080,"the fight's panel fits: "+n);
        }
        pages.state(GuideData.state("mode=battle\nenemy1=0,12,200,260,1\n"));
        check(pages.trail.isEmpty(),"no trail for a new fight");
        pages.state(GuideData.state("mode=battle\nenemy1=0,12,80,260,1\n"));
        pages.trailAt=0;
        check(pages.trailing(pages.state.foes.get(0))==200,"the trail starts where the HP was");
        picture(pages,fighting,out,"battle-blow");
        pages.trailAt=1;
        check(pages.trailing(pages.state.foes.get(0))==80,"and ends where it is");
        picture(pages,fighting,out,"battle-after-blow");
        pages.state(s); picture(pages,day,null,"");
        int was=pages.place;
        check(pages.swipe(true)!=null && pages.place==was+1 && !pages.following(),"a swipe turns the page");
        System.out.println("PASS: guide ("+checks+" checks)");
    }
}
