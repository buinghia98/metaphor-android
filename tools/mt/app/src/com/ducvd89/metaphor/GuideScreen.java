// SPDX-License-Identifier: GPL-3.0-or-later
// The second screen's window follows p3r-android's guide/Stage.java (the owner's own P3R port, GPL-3.0).
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.Canvas;
import android.hardware.display.DisplayManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.SystemClock;
import android.system.ErrnoException;
import android.system.Os;
import android.system.StructStat;
import android.util.Log;
import android.view.Display;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.view.WindowManager;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** The guide on the second screen while the game runs: a window that never takes the keys or the pad (the game keeps
 *  them), drawn again only when something changed or moves. GuideShow decides what is shown, GuideStage draws it; here are
 *  the window, the files and the times. Without a second display nothing happens. */
final class GuideScreen implements DisplayManager.DisplayListener {
    /** What the app does for the page. */
    interface Host { void importGuide(); }
    private static final int MOST=8<<20;
    /** How often guide.state is looked at (its time and size; it is read when they changed), and everything else. */
    private static final long EACH=100, SLOW=1000;

    private final Activity activity;
    private final Host host;
    private final File folder, stateFile, enemiesFile, settingsFile;
    private final GuidePages pages=new GuidePages();
    private final GuideShow show=new GuideShow();
    private final GuideStage stage=new GuideStage(pages,show);
    private final GuideSheets sheets=new GuideSheets();
    private final GuideOverlay over=new GuideOverlay(pages);
    private final ViewGroup game;          // holds the game's surface; the guide over it goes just above
    private Over onGame;
    private int place,fightPlace,size=1;
    private float opacity=0.85f;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final DisplayManager displays;
    private Presentation window;
    private Page view;
    private boolean closed;
    private Object running;                // the game that is shown; another one starts from the card
    private long framesBefore;             // pictures shown before this game
    private GuideData.State state;         // null: this game has written nothing yet
    private volatile List<String> weekdays=new ArrayList<>(), times=new ArrayList<>();
    // The files are read on a thread of their own.
    private HandlerThread reader;
    private Handler files;
    private final Runnable tick=this::tick;

    GuideScreen(Activity activity,ViewGroup game,File base,File folder,Host host) {
        this.activity=activity; this.game=game; this.host=host; this.folder=folder;
        stateFile=new File(base,"guide.state"); enemiesFile=new File(base,"guide/enemies.json"); settingsFile=new File(base,"metaphor.ini");
        show.log=what -> Log.i(Title.TAG,"guide: "+what);
        folder.mkdirs();
        String text=read(new File(folder,"guide.json"));
        if (text!=null) pages.book=GuideBook.read(text);
        String ticks=read(new File(folder,"ticks.txt"));
        if (ticks!=null) for (String t:ticks.split("\n")) if (!t.isEmpty()) pages.done.add(t);
        String place=read(new File(folder,"place.txt"));
        if (place!=null) try { pages.place=Integer.parseInt(place.trim()); } catch (NumberFormatException ignored) {}
        displays=(DisplayManager)activity.getSystemService(Context.DISPLAY_SERVICE);
        displays.registerDisplayListener(this,main);
    }

    /** Called a few times a second: whether the second screen's window and the guide over the game are to be there (a
     *  game runs, the app is in front and the switch is on). `game`: the running one, null for none. */
    void poll(Object game,boolean second,boolean overGame) {
        if (closed) return;
        if (game!=running) {
            if (reader!=null) rest();            // it reads for one game only
            running=game; framesBefore=BbPresent.framesIfLoaded(); state=null;
            pages.state(new GuideData.State()); show.opened(); stage.changed(GuideShow.DAY); stage.changed(GuideShow.FIGHT);
        }
        if (second || overGame) fonts();
        if (!second) hide(); else if (window==null) open();
        overlay(overGame);
        boolean watch=window!=null || onGame!=null;
        if (watch && reader==null) watch(); else if (!watch && reader!=null) rest();
    }
    /** size 0 to 2: small, medium, large; opacity 0.3 to 1. */
    void overlayLook(int place,int fightPlace,int size,float opacity) {
        if (place==this.place && fightPlace==this.fightPlace && size==this.size && opacity==this.opacity) return;
        this.place=place; this.fightPlace=fightPlace; this.size=size; this.opacity=opacity;
        changed();
    }
    /** The game's own letters, from the dump the app was set up with (MtActivity's settings). */
    private void fonts() {
        android.content.SharedPreferences p=activity.getSharedPreferences("metaphor",Context.MODE_PRIVATE);
        CanvasPainter.load(new File(folder.getParentFile(),"fonts"),p.getString("game",null),p.getString("update",null),
            () -> main.post(() -> { stage.letters(sheets); changed(); }));
    }
    void close() { closed=true; displays.unregisterDisplayListener(this); hide(); overlay(false); if (reader!=null) rest(); }

    /** A view of the app's own window over the game's surface: the surface is not touched, and nothing is drawn again
     *  until what it says changes. It takes no touches and no focus. */
    private void overlay(boolean on) {
        if (on && onGame==null) {
            onGame=new Over(activity);
            game.addView(onGame,Math.min(1,game.getChildCount()),new FrameLayout.LayoutParams(-1,-1));
        } else if (!on && onGame!=null) { game.removeView(onGame); onGame=null; }
    }
    private Display second() {
        for (Display d:displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION)) if (d.getDisplayId()!=Display.DEFAULT_DISPLAY) return d;
        for (Display d:displays.getDisplays()) if (d.getDisplayId()!=Display.DEFAULT_DISPLAY && (d.getFlags()&Display.FLAG_PRIVATE)==0) return d;
        return null;
    }
    private void open() {
        Display d=second();
        if (d==null) return;
        Presentation p=new Presentation(activity,d) {
            @Override protected void onCreate(Bundle saved) {
                super.onCreate(saved);
                getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);   // the game keeps the controller
                view=new Page(getContext());
                setContentView(view);
            }
        };
        p.setCancelable(false);
        show.still=!android.animation.ValueAnimator.areAnimatorsEnabled();
        show.opened();
        try { p.show(); window=p; Log.i(Title.TAG,"guide: on display "+d.getDisplayId()+(show.still ? ", without animations" : "")); look(); }
        catch (RuntimeException e) { Log.w(Title.TAG,"guide: the second screen cannot be used: "+e); }
    }
    private void hide() {
        if (window==null) return;
        try { window.dismiss(); } catch (RuntimeException ignored) {}
        window=null; view=null;
        sheets.clear(); stage.letters(sheets);        // painted again when the window comes back
    }
    @Override public void onDisplayAdded(int id) {}
    @Override public void onDisplayChanged(int id) { if (view!=null) view.invalidate(); }
    @Override public void onDisplayRemoved(int id) { if (window!=null && window.getDisplay().getDisplayId()==id) hide(); }

    // ---------------------------------------------------------------- what the runtime says

    private void watch() {
        reader=new HandlerThread("guide",android.os.Process.THREAD_PRIORITY_DEFAULT);
        reader.start();
        files=new Handler(reader.getLooper());
        files.post(new Reading(files,running));
        main.removeCallbacks(tick); main.post(tick);
    }
    private void rest() {
        main.removeCallbacks(tick);
        files.removeCallbacksAndMessages(null); reader.quitSafely();
        reader=null; files=null;
    }
    /** Looks at the files: guide.state ten times a second by its place, time and size, the others once a second. */
    private final class Reading implements Runnable {
        private final Handler on;
        private final Object game;
        private String stateMark="", stateText, enemiesMark="", settingsMark="";
        private long slow;
        Reading(Handler on,Object game) { this.on=on; this.game=game; }
        @Override public void run() {
            long now=SystemClock.uptimeMillis();
            if (now>=slow) { slow=now+SLOW; slowly(); }
            String mark=mark(stateFile);
            if (!mark.equals(stateMark)) {
                String text=mark.isEmpty() ? "" : read(stateFile);
                if (text!=null) {
                    stateMark=mark;
                    if (!text.equals(stateText)) { stateText=text; tell(text); }
                }
            }
            on.postDelayed(this,Math.max(10,now+EACH-SystemClock.uptimeMillis()));
        }
        private void tell(String text) {
            GuideData.State s=text.isEmpty() ? null : GuideData.state(text);
            if (s!=null) GuideData.name(s,weekdays,times);
            main.post(() -> { if (game==running) said(s); });
        }
        private void slowly() {
            String mark=mark(enemiesFile);
            if (!mark.equals(enemiesMark)) {
                enemiesMark=mark;
                String text=read(enemiesFile);
                if (text!=null) {
                    java.util.Map<String,GuideData.Enemy> enemies=GuideData.enemies(text);
                    weekdays=GuideData.words(text,"weekdays"); times=GuideData.words(text,"times");
                    List<String> days=weekdays;
                    main.post(() -> { pages.enemies=enemies; pages.weekdays=days; });
                    if (stateText!=null) tell(stateText);            // once more, with these words
                }
            }
            mark=mark(settingsFile);
            if (!mark.equals(settingsMark)) {
                settingsMark=mark;
                boolean made=made(read(settingsFile));
                main.post(() -> stage.rate.made=made);
            }
            // What the moves are painted with, one piece at a time, long before the first is needed.
            if (window!=null && sheets.ready() && !show.still) {
                int was=android.os.Process.getThreadPriority(android.os.Process.myTid());
                android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND);
                long from=SystemClock.uptimeMillis();
                if (GuideStage.prepare(sheets)) {
                    slow=0;
                    if (!GuideStage.prepared(sheets)) Log.d(Title.TAG,"guide: painted a piece in "+(SystemClock.uptimeMillis()-from)+" ms");
                    else Log.i(Title.TAG,"guide: what the moves need is painted");
                }
                android.os.Process.setThreadPriority(was);
            }
        }
    }
    /** Which file this is, from when and how large; "" when there is none. */
    private static String mark(File f) {
        try { StructStat s=Os.stat(f.getPath()); return s.st_ino+" "+s.st_mtim.tv_sec+" "+s.st_mtim.tv_nsec+" "+s.st_size; }
        catch (ErrnoException e) { return ""; }
    }
    /** Whether pictures are made in between: then the app's count is not the game's own. */
    private static boolean made(String ini) {
        String times="", own="", upscaler="gsr2";
        if (ini!=null) for (String line:ini.split("\n")) {
            int eq=line.indexOf('=');
            if (eq<0) continue;
            String key=line.substring(0,eq).trim(), value=line.substring(eq+1).trim();
            if (key.equals("lsfg_multiplier")) times=value; else if (key.equals("frame_generation")) own=value; else if (key.equals("upscaler")) upscaler=value;
        }
        return times.matches("[234]") || own.equals("1") && !upscaler.equals("off") && !upscaler.equals("gsr2");
    }

    private void said(GuideData.State s) {
        state=s;
        pages.state(s==null ? new GuideData.State() : s);
        stage.changed(GuideShow.DAY); stage.changed(GuideShow.FIGHT);
        if (!pages.trail.isEmpty()) { pages.trailAt=0; if (view!=null) view.hit(); }
        look();
        changed();
    }
    /** What only time changes: a cover without enemies, a page that leaves, the frame rate. */
    private void tick() {
        if (reader==null) return;
        long now=SystemClock.uptimeMillis();
        int was=show.serial, page=show.page;
        look();
        boolean more=stage.rate.count(now,BbPresent.framesIfLoaded());
        if (view!=null && (was!=show.serial || page!=show.page || more && show.page==GuideShow.DAY)) view.invalidate();
        main.postDelayed(tick,EACH);
    }
    private void look() {
        if (window!=null) show.look(SystemClock.uptimeMillis(),BbPresent.framesIfLoaded()>framesBefore,state);
    }

    private static String read(File f) {
        try { return f.isFile() && f.length()<=MOST ? new String(Files.readAllBytes(f.toPath()),StandardCharsets.UTF_8) : null; }
        catch (IOException e) { return null; }
    }
    private static boolean write(File f,String text) {
        File part=new File(f.getPath()+".part");
        try (FileOutputStream out=new FileOutputStream(part)) { out.write(text.getBytes(StandardCharsets.UTF_8)); out.getFD().sync(); }
        catch (IOException e) { part.delete(); return false; }
        return part.renameTo(f);
    }

    private void changed() {
        stage.changed(GuideShow.DAY);
        if (view!=null) view.invalidate();
        if (onGame!=null) onGame.changed();
    }
    private void say(String note,boolean busy) { main.post(() -> { pages.note=note; pages.busy=busy; changed(); }); }

    /** Takes a guide file's text; false when it is none. */
    private boolean take(String text) {
        GuideBook b=text==null ? null : GuideBook.read(text);
        if (b==null || !write(new File(folder,"guide.json"),text)) return false;
        main.post(() -> { pages.book=b; pages.note=""; pages.busy=false; changed(); });
        return true;
    }

    /** At the player's tap only: loads the walkthrough and makes the guide file of it. */
    void prepare() {
        if (pages.busy) return;
        pages.busy=true; pages.note="Loading the walkthrough from powerpyx.com..."; changed();
        new Thread(() -> {
            try {
                String first=load(GuideMaker.PAGE);
                List<String> all=new ArrayList<>(Arrays.asList(first));
                for (String part:GuideMaker.parts(first,GuideMaker.PAGE)) all.add(load(part));
                String guide=GuideMaker.make(all);
                if (guide==null) say("The page has changed, so this version of the app cannot read it. You can import a guide file.",false);
                else if (!take(guide)) say("The guide could not be saved.",false);
            } catch (IOException e) {
                say("The page was not loaded ("+e.getMessage()+"). You can try again later, or import a guide file.",false);
            }
        },"guide-load").start();
    }
    private static String load(String address) throws IOException {
        HttpURLConnection c=(HttpURLConnection)new URL(address).openConnection();
        c.setConnectTimeout(20000); c.setReadTimeout(20000);
        c.setRequestProperty("User-Agent","Metaphor-guide/1.0 (Android)");
        try {
            if (c.getResponseCode()!=200) throw new IOException("the site answered "+c.getResponseCode());
            try (InputStream in=c.getInputStream()) { return text(in); }
        } finally { c.disconnect(); }
    }
    private static String text(InputStream in) throws IOException {
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        byte[] buffer=new byte[65536];
        for (int n;(n=in.read(buffer))>0;) { out.write(buffer,0,n); if (out.size()>MOST) throw new IOException("too large"); }
        return new String(out.toByteArray(),StandardCharsets.UTF_8);
    }
    /** The player's own guide file, chosen with Android's chooser. */
    void importFile(Uri uri) {
        new Thread(() -> {
            try (InputStream in=activity.getContentResolver().openInputStream(uri)) {
                if (!take(text(in))) say("That file is not a day guide.",false);
            } catch (IOException | RuntimeException e) { say("That file could not be read.",false); }
        },"guide-import").start();
    }

    private final class Over extends View {
        private final CanvasPainter painter=new CanvasPainter();
        private boolean there;
        private android.animation.ValueAnimator blow;
        Over(Context c) { super(c); setFocusable(false); setClickable(false); setVisibility(GONE); }
        /** Comes and goes by a short fade (none when the system's animations are off). */
        void changed() {
            boolean wanted=GuideScreen.this.over.shows();
            if (wanted && !there) { setVisibility(VISIBLE); setAlpha(0); animate().alpha(1).setDuration(220).withEndAction(null).start(); }
            else if (!wanted && there) animate().alpha(0).setDuration(220).withEndAction(() -> setVisibility(GONE)).start();
            there=wanted;
            if (!pages.trail.isEmpty() && wanted && window==null && pages.trailAt==0) {
                if (blow!=null) blow.cancel();
                blow=play(500,t -> { pages.trailAt=t; invalidate(); });
            }
            invalidate();
        }
        @Override public boolean onTouchEvent(MotionEvent e) { return false; }
        @Override protected void onDraw(Canvas c) {
            // the panel is a little over a quarter of the screen's width at the middle size
            float unit=getWidth()*0.25f*new float[]{0.82f,1f,1.25f}[size]/GuideOverlay.W;
            if (unit<=0) return;
            painter.canvas(c);
            c.saveLayerAlpha(0,0,getWidth(),getHeight(),Math.round(opacity*255));
            c.scale(unit,unit);
            GuideScreen.this.over.draw(painter,getWidth()/unit,getHeight()/unit,place,fightPlace);
            c.restore();
        }
    }

    /** A move from 0 to 1, evenly; with the system's animations off it is at its end at once. */
    private static android.animation.ValueAnimator play(long millis,java.util.function.Consumer<Float> step) {
        android.animation.ValueAnimator a=android.animation.ValueAnimator.ofFloat(0,1);
        a.setDuration(millis); a.setInterpolator(new android.view.animation.LinearInterpolator());
        a.addUpdateListener(v -> step.accept((Float)v.getAnimatedValue()));
        a.start();
        return a;
    }

    /** The second screen. It asks for the next picture only while something moves; the card and a held cover are content
     *  with twelve a second, everything at rest with none. */
    private final class Page extends View {
        private static final long QUIET=80, TRAIL=500, STRIKE=240, SCROLL=350;
        private float unit=2, downX, downY, lastY, scrollFrom;
        private long hitAt=-1, struckAt=-1, scrollAt=-1;
        private boolean dragged, dragging;
        Page(Context c) { super(c); setFocusable(false); }
        @Override protected void onSizeChanged(int w,int h,int oldW,int oldH) {
            if (oldW>0) sheets.clear();
            sheets.unit(w/GuidePages.WIDTH);
            stage.letters(sheets);
        }
        @Override protected void onDraw(Canvas c) {
            int w=getWidth(), h=getHeight();
            unit=w/GuidePages.WIDTH;
            if (unit<=0 || h<=0) return;
            long now=SystemClock.uptimeMillis();
            boolean small=small(now);
            c.scale(unit,unit);
            sheets.screen(c,unit);
            show.settle(now);
            boolean rests=show.move==GuideShow.NONE && show.page==GuideShow.DAY;
            if (rests && (dragging || scrollAt>=0)) stage.direct(sheets,h/unit,GuideShow.DAY);
            else stage.draw(sheets,h/unit,now);
            // The page has just worked out where the present time of day lies.
            if (pages.aim>=0 && Math.abs(pages.aim-pages.scrolled())>0.5f && scrollAt<0 && !dragging) {
                if (rests && !show.still) { scrollFrom=pages.scrolled(); scrollAt=now; }
                else { pages.scrollTo(pages.aim); stage.changed(GuideShow.DAY); }
                small=true;
            }
            if (small || show.lively(now)) postInvalidateOnAnimation();
            else if (!show.still && (show.page==GuideShow.CARD || show.move==GuideShow.COVER)) postInvalidateDelayed(QUIET);
            else if (show.page==GuideShow.CARD) postInvalidateDelayed(1000);
        }
        /** The small moves within a page; true while one runs. */
        private boolean small(long now) {
            boolean runs=false;
            if (hitAt>=0) { pages.trailAt=part(now,hitAt,TRAIL); if (pages.trailAt>=1) hitAt=-1; else runs=true; }
            if (struckAt>=0) {
                pages.strikeAt=part(now,struckAt,STRIKE);
                if (pages.strikeAt>=1) { struckAt=-1; stage.changed(GuideShow.DAY); } else runs=true;
            }
            if (scrollAt>=0) {
                float t=part(now,scrollAt,SCROLL), aim=pages.aim;
                if (aim<0) scrollAt=-1;
                else { pages.scrollTo(scrollFrom+(aim-scrollFrom)*GuideArt.ease(t)); if (t>=1) scrollAt=-1; else runs=true; }
                stage.changed(GuideShow.DAY);
            }
            return runs;
        }
        private float part(long now,long from,long millis) { return show.still ? 1 : Math.min(1,(now-from)/(float)millis); }
        /** The state file said HP went down: the trail slides after it. */
        void hit() { hitAt=SystemClock.uptimeMillis(); invalidate(); }

        /** What a tap or a swipe asked for. */
        private void act(String a) {
            if (a==null) return;
            stage.changed(GuideShow.DAY);
            if ("prepare".equals(a)) prepare();
            else if ("import".equals(a)) host.importGuide();
            else if ("ticked".equals(a)) {
                write(new File(folder,"ticks.txt"),String.join("\n",pages.done));
                if (pages.strikeAt<1) struckAt=SystemClock.uptimeMillis();
                GuideScreen.this.changed();
            } else {
                scrollAt=-1;
                show.leaf(!"previous".equals(a),SystemClock.uptimeMillis());
                if (!"today".equals(a)) write(new File(folder,"place.txt"),String.valueOf(pages.place));
            }
            invalidate();
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            float x=e.getX()/unit, y=e.getY()/unit;
            int what=e.getActionMasked();
            if (what==MotionEvent.ACTION_DOWN) { downX=x; downY=lastY=y; dragged=dragging=false; return true; }
            show.settle(SystemClock.uptimeMillis());
            boolean day=show.page==GuideShow.DAY, takes=(day || show.page==GuideShow.FIGHT) && show.move==GuideShow.NONE;   // nothing while something moves
            if (what==MotionEvent.ACTION_MOVE) {
                if (Math.abs(y-downY)>10 || Math.abs(x-downX)>10) dragged=true;
                if (takes && dragged && Math.abs(y-downY)>Math.abs(x-downX)) {
                    if (day) { dragging=true; scrollAt=-1; pages.scrollBy(lastY-y); } else { pages.scrollFight(lastY-y); stage.changed(GuideShow.FIGHT); }
                    invalidate();
                }
                lastY=y;
                return true;
            }
            if (what==MotionEvent.ACTION_UP || what==MotionEvent.ACTION_CANCEL) {
                if (dragging) { dragging=false; stage.changed(GuideShow.DAY); invalidate(); }
                else if (what==MotionEvent.ACTION_UP && takes && day) {
                    if (!dragged) act(pages.tap(x,y));
                    else if (Math.abs(x-downX)>70 && Math.abs(x-downX)>2*Math.abs(y-downY)) act(pages.swipe(x<downX));
                }
            }
            return true;
        }
    }
}
