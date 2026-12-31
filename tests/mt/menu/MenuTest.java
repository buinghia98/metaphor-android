// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.awt.Color;
import java.awt.Font;
import java.awt.Graphics2D;
import java.awt.RenderingHints;
import java.awt.image.BufferedImage;
import java.io.File;
import javax.imageio.ImageIO;

/** The menu's rows and how they are worked, and its pages drawn; with a folder as argument it also writes pictures of
 *  them at the size of the Thor's top screen. The pages are written by hand after the app's own (MtActivity, and the
 *  shared dialogs as MtDress reads them); the drawing is the app's. A flat colour stands for the game. */
public final class MenuTest {
    static final class Awt implements GuidePages.Painter {
        final BufferedImage image=new BufferedImage(1920,1080,BufferedImage.TYPE_INT_RGB);
        final Graphics2D g=image.createGraphics();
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

    static final float W=960;
    static int done;

    /** The side menu as MtActivity.fillDrawer builds it while a game runs. */
    static MtPage menu() {
        MtPage m=new MtPage(); m.title="Menu";
        Runnable n=() -> ++done;
        m.entry("Back",null,n);
        m.entry("Pause game",null,n);
        m.entry("Restart game","Unsaved progress is lost",n);
        m.entry("Graphics","Upscaler, render scale, sharpness, frame rate limit",n);
        m.entry("Bloodframe","Frame generation: Frame generation off",n);
        m.entry("GPU driver","Automatic",n);
        m.entry("On-screen controller","Off",n);
        m.entry("Edit controller layout",null,n);
        m.entry("Vibration","On",n);
        m.entry("Pause in background","On",n);
        m.entry("Remap buttons",null,n);
        m.entry("Button legend","PlayStation: "+ButtonNames.faces(0),n).value=ButtonNames.TITLES[0];
        m.entry("Dump and CPU instructions","The three steps",n);
        m.entry("Second screen guide","On",n);
        m.entry("Prepare the day guide","From powerpyx.com, kept on this device",n);
        m.entry("Import a day guide","A guide file of your own",n);
        m.entry("Saves","Last backup: 29 Dec 2026, 21:04",n);
        m.entry("App update","0.9.23",n);
        m.entry("Debug","All CPU cores",n);
        m.entry("About","By ducvd89@gmail.com",n);
        m.entry("Quit",null,n);
        return m;
    }

    static final int[] picked={1};
    static final float[] sharp={0.5f};
    static MtPage.Row choice(MtPage p,String label,String help,int chosen,String... names) {
        MtPage.Row r=p.add(MtPage.CHOICE,label);
        r.options=new java.util.ArrayList<>(); r.help=help; r.value=names[chosen];
        for (int i=0;i<names.length;++i) {
            final int at=i;
            r.options.add(new MtPage.Option(names[i],"",i==chosen,true,() -> picked[0]=at));
        }
        return r;
    }
    static MtPage.Row toggle(MtPage p,String label,boolean on,String help) {
        MtPage.Row r=p.add(MtPage.SWITCH,label); r.on=on; r.help=help; r.act=() -> ++done; return r;
    }
    static MtPage graphics() {
        MtPage p=new MtPage(); p.title="Graphics settings"; p.wide=true;
        choice(p,"Output resolution","Higher output looks sharper but costs more GPU time; the upscaler renders the scene smaller and fills it. "
            +"Outputs above 1080p use more memory. Applies at the next start.",1,"Display native (1920\u00d71080)","1080p (1920\u00d71080)","720p (1280\u00d7720)");
        choice(p,"Upscaling","Qualcomm's upscaler made for Adreno; lighter than FSR 3.1",2,"Off","FSR 3.1","Snapdragon GSR 2","TAAU");
        choice(p,"Render resolution","Lower is faster; the upscaler fills the screen.",2,"Native (1920\u00d71080)","Quality (1280\u00d7720)","Balanced (1130\u00d7636)","Performance (960\u00d7540)");
        p.add(MtPage.HEADING,"Image");
        toggle(p,"Sharpening",true,"");
        MtPage.Row s=p.add(MtPage.SLIDER,"Sharpness"); s.value="50%"; s.at=sharp[0];
        s.slide=new MtPage.Slide() {
            public void to(float f) { sharp[0]=f; }
            public void step(int d) { sharp[0]+=d*0.05f; }
        };
        toggle(p,"Show FPS",false,"");
        choice(p,"FPS limit","The most frames shown a second. The game sets its own rate (30 in the field, 60 in menus): a higher limit does not make it faster.",
            0,"30","40","60","90","120");
        p.add(MtPage.HEADING,"VSync");
        toggle(p,"VSync",false,"Every frame is shown for at least one screen refresh.");
        p.action("Cancel",() -> {}); p.action("Apply & restart",() -> done+=100);
        return p;
    }
    /** The other title's graphics page in its two states (GraphicsRule), shortened so that the buttons show. */
    static MtPage live(boolean pending) {
        String mark=pending ? "  \u00b7  after a restart" : "";
        MtPage p=new MtPage(); p.title="Graphics settings"; p.wide=true;
        choice(p,"Upscaling","",2,"Off","FSR 3.1","Snapdragon GSR 2","TAAU");
        choice(p,"Render resolution","",4,"Native","Quality","Balanced","Performance","Ultra performance");
        toggle(p,"Show FPS",true,"");
        choice(p,"FPS limit"+mark,"",pending ? 1 : 0,"30","40","60","90","120");
        choice(p,"Texture quality","",0,"Auto","Full","Half","Quarter");
        if (pending) p.action("Later",() -> {});
        p.action(pending ? "Apply & restart" : "Done",() -> {});
        return p;
    }
    /** The app's own pages (SavesPage, UpdatePage), in the states a player sees. */
    static final StringBuilder said=new StringBuilder();
    static MtPage saves(String page,SavesPage.View v) { return SavesPage.page(page,v,o -> said.append("open ").append(o).append(';'),a -> said.append(a).append(';'),() -> said.append("back;")); }
    static SavesPage.View inApp() {
        SavesPage.View v=new SavesPage.View();
        v.backups="/storage/emulated/0/Metaphor/PS4/Metaphor saves"; v.lastBackup="29 Dec 2026, 21:04";
        return v;
    }
    static SavesPage.View own() { SavesPage.View v=inApp(); v.folder="Metaphor sync"; v.lastPut="29 Dec 2026, 21:04"; return v; }
    static MtPage update(UpdatePage.Phase phase) {
        UpdatePage.View v=new UpdatePage.View(); v.installed="0.9.23"; v.version="0.9.24"; v.phase=phase; v.total=210L<<20; v.checked="29 Dec 2026, 21:04";
        if (phase==UpdatePage.Phase.RUNNING) v.done=84L<<20;
        return UpdatePage.page(v,a -> said.append(a).append(';'),() -> said.append("back;"));
    }
    static MtPage which() {
        MtPage p=new MtPage(); p.form=MtPage.WINDOW; p.title="There are saves in this folder";
        p.message="In the app: last saved 29 Dec 2026, 21:04\nIn the folder: last saved 30 Dec 2026, 09:12\n\nWhich ones do you want to use? The others are kept as a backup.\n\n"
            +"To use the folder's saves the game is closed: anything you have not saved is lost.";
        p.action("Back",() -> {}); p.action("The app's",() -> {}); p.action("The folder's",() -> {});
        return p;
    }
    static int choices(MtPage p) { int n=0; for (MtPage.Row r:p.rows) if (r.act!=null && !r.label.equals("Back")) ++n; return n; }
    static void pages() {
        MtPage p=saves(SavesPage.MAIN,inApp());
        check(choices(p)==4,"four choices on the first page of the saves");
        check(p.rows.get(2).label.equals("Save folder") && p.rows.get(2).value.equals("In the app") && p.rows.get(3).value.equals("29 Dec 2026, 21:04"),"the folder and the last backup as values");
        Shown s=new Shown(p); check(s.chosen().equals("Save folder"),"it opens at the folder");
        said.setLength(0); s.look.activate(); s.key(MtLook.DOWN); s.look.activate(); s.key(MtLook.DOWN); s.look.activate(); s.key(MtLook.DOWN); s.look.activate();
        check(said.toString().equals("open Saves/Save folder;backup;restore;open Saves/More\u2026;"),"what they do: "+said);
        for (String page:new String[]{SavesPage.FOLDER,SavesPage.MORE}) {
            String row=page.substring(page.indexOf('/')+1); boolean has=false;
            for (MtPage.Row r:p.rows) has|=r.label.equals(row);
            check(has,"the way back stops at the row of "+page);
        }
        check(choices(saves(SavesPage.MORE,inApp()))==3 && choices(saves(SavesPage.FOLDER,inApp()))==1 && choices(saves(SavesPage.FOLDER,own()))==2,"the pages behind");
        SavesPage.View old=inApp(); old.ownBackups=true; check(choices(saves(SavesPage.FOLDER,old))==2,"a backup folder of an earlier version can be left");
        SavesPage.View bad=own(); bad.differs=true; bad.backupFailure="The storage is full.";
        int warned=0; for (MtPage.Row r:saves(SavesPage.MAIN,bad).rows) if (r.tone==MtPage.WARN) ++warned;
        check(warned==2,"failures are on the first page");
        check(new Shown(saves(SavesPage.FOLDER,bad)).chosen().startsWith("Choose which"),"and the way out is chosen");
        Shown go=new Shown(update(UpdatePage.Phase.RUNNING)); check(go.chosen().equals("Stop the download"),"while it downloads");
        go.look.page(update(UpdatePage.Phase.READY)); go.draw(); check(go.chosen().startsWith("Install"),"a row that went away: the page's own first, not the one that moved there: "+go.chosen());
        Shown u=new Shown(update(UpdatePage.Phase.READY)); said.setLength(0); u.look.activate(); check(said.toString().equals("install;"),"install: "+said);
        UpdatePage.View none=new UpdatePage.View(); none.source=false; none.installed="0.9.23";
        check(choices(UpdatePage.page(none,a -> {},() -> {}))==0 && UpdatePage.summary(none).equals("No update source"),"no source: nothing to press");
        none.source=true; none.phase=UpdatePage.Phase.NONE; none.any=false;
        check(UpdatePage.page(none,a -> {},() -> {}).rows.get(0).label.contains("no release yet") && UpdatePage.summary(none).equals("0.9.23"),"no release yet is no error");
    }
    static MtPage message() {
        MtPage p=new MtPage(); p.form=MtPage.WINDOW; p.title="Restart the game?"; p.message="Unsaved progress will be lost.";
        p.action("Cancel",() -> {}); p.action("OK",() -> ++done);
        return p;
    }
    static MtPage about() {
        MtPage p=new MtPage(); p.form=MtPage.WINDOW; p.title="About";
        p.message="Metaphor ReFantazio 0.9.23\nAndroid port by ducvd89@gmail.com\n\nFree software under GPL-3.0-or-later. No game files are included.";
        p.action("Licenses",() -> {}); p.action("Close",() -> {});
        return p;
    }
    static MtPage start() {
        MtPage p=new MtPage(); p.form=MtPage.FULL; p.title="Metaphor ReFantazio"; p.prefer="Start the game";
        p.add(MtPage.TEXT,"Bring your own dump: nothing of the game is in this app.");
        p.add(MtPage.HEADING,"1. Your dump");
        p.add(MtPage.TEXT,"Game: /storage/emulated/0/Metaphor/PS4/game\nUpdate: /storage/emulated/0/Metaphor/PS4/update\nAdd-ons: 3");
        p.add(MtPage.ENTRY,"Choose your dump folder").act=() -> ++done;
        p.add(MtPage.HEADING,"2. CPU instructions");
        p.add(MtPage.TEXT,"Ready");
        p.add(MtPage.ENTRY,"Build again").act=() -> ++done;
        p.add(MtPage.HEADING,"3. Play");
        p.add(MtPage.ENTRY,"Start the game").act=() -> ++done;
        p.add(MtPage.ENTRY,"Menu").act=() -> ++done;
        return p;
    }

    /** A look on a page, drawn once after the slide is over. */
    static final class Shown {
        final MtLook look=new MtLook();
        final Awt awt=new Awt();
        long now=1000;
        Shown(MtPage p) { look.page(p); look.draw(awt,W,now); draw(); }
        void draw() {
            Graphics2D g=awt.g;
            java.awt.geom.AffineTransform t=g.getTransform(); g.setTransform(new java.awt.geom.AffineTransform());
            g.setPaint(new Color(0x8a8f78)); g.fillRect(0,0,1920,1080);
            g.setPaint(new Color(0x70745f)); g.setFont(new Font("SansSerif",Font.PLAIN,44)); g.drawString("game",260,540);
            g.setTransform(t);
            now+=1000; look.draw(awt,W,now); look.draw(awt,W,now+500);
        }
        String chosen() { return look.chosen()==null ? "" : look.chosen().label; }
        void key(int k) { look.key(k); draw(); }
        void save(String folder,String name) throws Exception { ImageIO.write(awt.image,"png",new File(folder,name)); }
    }

    public static void main(String[] args) throws Exception {
        MtPage m=menu();
        check(m.rows.get(6).kind==MtPage.SWITCH && !m.rows.get(6).on && m.rows.get(8).on,"On and Off are switches");
        check(m.rows.get(5).value.equals("Automatic") && m.rows.get(3).help.startsWith("Upscaler") && m.rows.get(3).value.isEmpty(),"short and long second lines");

        Shown s=new Shown(m);
        check(s.chosen().equals("Back"),"the menu opens at Back");
        s.key(MtLook.UP); check(s.chosen().equals("Back"),"stays at the top");
        s.key(MtLook.DOWN); check(s.chosen().equals("Pause game"),"down");
        for (int i=0;i<30;++i) s.key(MtLook.DOWN);
        check(s.chosen().equals("Quit") && s.look.scrolled()>0,"the last entry is scrolled to");
        for (int i=0;i<30;++i) s.key(MtLook.UP);
        check(s.chosen().equals("Back") && s.look.scrolled()==0,"and back");
        done=0; s.look.activate(); check(done==1,"A does the entry");
        MtPage again=menu(); again.rows.remove(1);
        s.key(MtLook.DOWN); s.key(MtLook.DOWN); s.key(MtLook.DOWN); check(s.chosen().equals("Graphics"),"down to Graphics");
        s.look.page(again); s.draw(); check(s.chosen().equals("Graphics"),"the same entry is chosen on the page made anew");
        check(s.look.tap(200,103) && done==2,"a finger on the first entry does it");
        check(!s.look.tap(700,200),"a finger on the game is outside the sheet");

        Shown g=new Shown(graphics());
        check(g.chosen().equals("Output resolution"),"settings open at the first setting");
        g.key(MtLook.RIGHT); check(picked[0]==2,"right takes the next value");
        g.key(MtLook.LEFT); check(picked[0]==0,"left the one before");
        g.look.activate(); g.draw();
        check(g.look.picking() && g.chosen().equals("1080p (1920\u00d71080)"),"A opens the values, at the chosen one");
        if (args.length>0) g.save(args[0],"menu-choice.png");
        g.key(MtLook.DOWN); g.look.activate(); g.draw();
        check(picked[0]==2 && !g.look.picking() && g.chosen().equals("Output resolution"),"A takes a value and closes the list");
        g.look.activate(); check(g.look.back() && !g.look.picking() && !g.look.back(),"B closes the list only");
        g.draw();
        for (int i=0;i<4;++i) g.key(MtLook.DOWN);
        check(g.chosen().equals("Sharpness"),"headings are passed over");
        g.key(MtLook.RIGHT); check(sharp[0]>0.54f,"right moves a slider");
        for (int i=0;i<40;++i) g.key(MtLook.DOWN);
        check(g.chosen().equals("Cancel"),"the buttons follow the last row");
        g.key(MtLook.RIGHT); check(g.chosen().equals("Apply & restart"),"and go sideways");
        done=0; g.look.activate(); check(done==100,"Apply");
        g.key(MtLook.UP); check(g.chosen().equals("VSync"),"up from the buttons to the last setting");

        // Three lines of help: the button above them is whole, whatever row is chosen.
        for (int row=0;row<2;++row) {
            MtPage three=live(false); three.actions.clear(); three.action("Done",() -> done+=1000);
            StringBuilder words=new StringBuilder();
            while (new Awt().width(words.toString(),15,0)<2.4f*(W-250)) words.append("what this is for ");
            three.rows.get(0).help=words.toString().trim();
            float low=0;
            for (float y=380;y<540;++y) {
                Shown t=new Shown(three); if (row==1) t.key(MtLook.DOWN);
                done=0; t.look.tap(460,y); if (done==1000) low=y;
            }
            check(low>380 && low<540-(3*19+22),"the button ends above three lines of help: "+low);
            if (row==0 && args.length>0) { new File(args[0]).mkdirs(); new Shown(three).save(args[0],"graphics-three-lines.png"); }
        }

        StringBuilder licences=new StringBuilder();
        for (int i=0;i<300;++i) licences.append("line ").append(i).append('\n');
        MtPage about=new MtPage(); about.title="About"; about.wide=true;
        about.add(MtPage.TEXT,licences.toString()); about.action("Close",() -> {});
        Shown a=new Shown(about);
        check(a.look.chosen().kind==MtPage.TEXT,"a long text is chosen so that the pad scrolls it");
        a.key(MtLook.DOWN); check(a.look.scrolled()>0 && a.look.chosen().kind==MtPage.TEXT,"it scrolls first");
        for (int i=0;i<200;++i) a.key(MtLook.DOWN);
        check(a.chosen().equals("Close"),"then the button");
        a.key(MtLook.UP); check(a.look.chosen().kind==MtPage.TEXT,"and back");

        // The pad stops at what can be worked only; what it passes by is still seen.
        MtPage mixed=new MtPage(); mixed.title="Mixed"; mixed.wide=true;
        mixed.add(MtPage.TEXT,"What this page is for."); mixed.entry("First",null,() -> ++done);
        mixed.add(MtPage.TEXT,"Ready"); mixed.add(MtPage.BAR,"").at=0.5f; mixed.entry("Version","0.9",null);
        MtPage.Row grey=mixed.add(MtPage.ENTRY,"Greyed"); grey.act=() -> {}; grey.enabled=false;
        mixed.entry("Second",null,() -> {});
        for (int i=0;i<60;++i) mixed.add(MtPage.TEXT,"passage "+i);
        mixed.entry("Third",null,() -> {});
        mixed.add(MtPage.TEXT,"The last word.");
        Shown x=new Shown(mixed);
        check(x.chosen().equals("First") && x.look.scrolled()==0,"a page opens at its first row to work, the text above in view");
        x.key(MtLook.UP); check(x.chosen().equals("First"),"a text above is not chosen");
        x.key(MtLook.DOWN); check(x.chosen().equals("Second"),"texts, bars, states and greyed rows are passed by");
        float far=0; int presses=0; boolean only=true;
        while (!x.chosen().equals("Third") && ++presses<60) {
            float from=x.look.scrolled(); x.key(MtLook.DOWN); far=Math.max(far,x.look.scrolled()-from);
            only&=x.chosen().equals("Second") || x.chosen().equals("Third");
        }
        check(only && presses>2 && presses<60 && far<400,"a long way of texts is scrolled through, none of them chosen");
        float end=x.look.scrolled(); x.key(MtLook.DOWN); check(x.chosen().equals("Third") && x.look.scrolled()>=end,"what stands below the last row comes into view");
        for (int i=0;i<60;++i) x.key(MtLook.UP);
        check(x.chosen().equals("First") && x.look.scrolled()==0,"and all the way back");
        done=0; check(x.look.tap(200,92) && x.chosen().equals("First") && done==0,"a finger on a text does nothing");
        MtPage state=new MtPage(); state.title="Mixed"; state.wide=true;
        state.add(MtPage.TEXT,"What this page is for."); state.entry("First","done",null); state.entry("Second",null,() -> {});
        x.look.page(state); x.draw(); check(x.chosen().equals("Second"),"a row that became a state is left");

        Shown w=new Shown(message());
        check(w.chosen().equals("Cancel"),"a message opens at the harmless answer");
        w.key(MtLook.RIGHT); done=0; w.look.activate(); check(done==1,"OK");
        MtPage lengthy=message();
        lengthy.message=licences.toString();
        Shown l=new Shown(lengthy);
        l.key(MtLook.DOWN); check(l.look.scrolled()>0 && l.chosen().equals("Cancel"),"a long message is read with the pad");
        java.util.Map<String,String> set=new java.util.HashMap<>();
        check(Cheats.summary(set::get).equals("None on") && Cheats.state(set::get).equals("exp=1\narchetype_exp=1\nmoney=0\nmag=0\nend=1\n"),"no cheats at first");
        Shown ch=new Shown(Cheats.page(set::get,set::put,() -> ++done));
        check(ch.chosen().equals("EXP"),"the cheats open at EXP");
        for (int i=0;i<4;++i) { ch.key(MtLook.RIGHT); ch.look.page(Cheats.page(set::get,set::put,() -> ++done)); }
        check("20".equals(set.get(Cheats.EXP)),"right raises EXP to x20: "+set);
        ch.key(MtLook.DOWN); ch.key(MtLook.DOWN); ch.look.activate();
        check(Cheats.state(set::get).equals("exp=20\narchetype_exp=1\nmoney=1\nmag=0\nend=1\n"),"money on: "+set);
        check(Cheats.summary(set::get).equals("EXP x20, Money"),Cheats.summary(set::get));
        set.put(Cheats.EXP,"7000"); check(Cheats.times(set.get(Cheats.EXP))==1,"no such value"); set.put(Cheats.EXP,"20");
        java.util.Map<String,String> dbg=new java.util.HashMap<>();
        check(DebugPage.summary(dbg::get).equals("All CPU cores"),"all cores at first");
        Shown d=new Shown(DebugPage.page(dbg::get,dbg::put,() -> ++done));
        check(d.chosen().equals("Core 0 \u00b7 efficiency"),"the debug page opens at the first core: "+d.chosen());
        for (int i=0;i<3;++i) { d.look.activate(); d.look.page(DebugPage.page(dbg::get,dbg::put,() -> ++done)); d.key(MtLook.DOWN); }
        check("3,4,5,6,7".equals(dbg.get("thor_cpus")),"three cores off: "+dbg);
        check(DebugPage.summary(dbg::get).equals("5 of 8 CPU cores"),DebugPage.summary(dbg::get));
        check(CpuCores.flip("7",7).equals("7"),"the last core stays on");
        check(CpuCores.flip("1-7",0).isEmpty() && CpuCores.flip(null,0).equals("1,2,3,4,5,6,7"),"all of them is an empty list");
        check(CpuCores.count(CpuCores.parse("0-2, 5"))==4 && CpuCores.count(CpuCores.parse("9"))==8 && CpuCores.count(CpuCores.parse("x"))==8,"lists read");
        pages();
        Shown f=new Shown(start());
        check(f.chosen().equals("Start the game"),"the start page opens at Start");

        if (args.length>0) {
            new File(args[0]).mkdirs();
            Shown one=new Shown(menu());
            one.key(MtLook.DOWN); one.key(MtLook.DOWN); one.key(MtLook.DOWN);
            one.save(args[0],"menu-main.png");
            for (int style=0;style<3;++style) {
                MtLook.legend(style);
                MtPage named=menu();
                for (MtPage.Row row:named.rows) if (row.label.equals("Button legend")) row.value=ButtonNames.TITLES[style];
                Shown l2=new Shown(named); l2.key(MtLook.DOWN); l2.key(MtLook.DOWN); l2.key(MtLook.DOWN);
                l2.save(args[0],"menu-legend-"+ButtonNames.VALUES[style]+".png");
            }
            MtLook.legend(0);
            Shown gr=new Shown(graphics()); gr.key(MtLook.DOWN); gr.save(args[0],"menu-graphics.png");
            new Shown(live(false)).save(args[0],"graphics-live.png");
            new Shown(live(true)).save(args[0],"graphics-after-restart.png");
            Shown cp=new Shown(Cheats.page(set::get,set::put,() -> {})); cp.save(args[0],"menu-cheats.png");
            new Shown(DebugPage.page(dbg::get,dbg::put,() -> {})).save(args[0],"menu-debug.png");
            new Shown(saves(SavesPage.MAIN,inApp())).save(args[0],"saves-main.png");
            SavesPage.View bad=own(); bad.differs=true; bad.backupFailure="The app can no longer use the backup folder. Choose the folder again, or put the memory card back.";
            new Shown(saves(SavesPage.MAIN,own())).save(args[0],"saves-main-own.png");
            new Shown(saves(SavesPage.MAIN,bad)).save(args[0],"saves-main-bad.png");
            new Shown(saves(SavesPage.FOLDER,inApp())).save(args[0],"saves-folder.png");
            new Shown(saves(SavesPage.FOLDER,own())).save(args[0],"saves-folder-own.png");
            new Shown(saves(SavesPage.FOLDER,bad)).save(args[0],"saves-folder-bad.png");
            new Shown(saves(SavesPage.MORE,inApp())).save(args[0],"saves-more.png");
            new Shown(which()).save(args[0],"saves-which.png");
            for (UpdatePage.Phase ph:new UpdatePage.Phase[]{UpdatePage.Phase.NONE,UpdatePage.Phase.FOUND,UpdatePage.Phase.RUNNING,UpdatePage.Phase.READY})
                new Shown(update(ph)).save(args[0],"update-"+ph.name().toLowerCase()+".png");
            new Shown(message()).save(args[0],"menu-message.png");
            new Shown(about()).save(args[0],"menu-about.png");
            new Shown(start()).save(args[0],"menu-start.png");
        }
        System.out.println("PASS: "+checks+" checks of the menu's pages");
    }
}
