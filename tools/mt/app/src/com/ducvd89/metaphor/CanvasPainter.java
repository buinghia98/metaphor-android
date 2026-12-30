// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffColorFilter;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.Log;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/** GuidePages.Painter on an Android canvas: what the guide and the app's own pages are drawn with. */
class CanvasPainter implements GuidePages.Painter {
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect=new RectF();
    private final android.graphics.Path path=new android.graphics.Path();
    // The system's serif stands in while the game's own letters are not there.
    private final Typeface[] faces={Typeface.create(Typeface.SERIF,Typeface.NORMAL),Typeface.create(Typeface.SERIF,Typeface.BOLD),
        Typeface.create(Typeface.SERIF,Typeface.BOLD_ITALIC),Typeface.create(Typeface.SERIF,Typeface.BOLD_ITALIC)};
    private Canvas canvas;

    // The game's own letters, one set for every painter of the process.
    private static volatile GameFonts.Found found;
    private static volatile Typeface[] game;
    private static final Map<GameArchive.Picture,Bitmap> pictures=new ConcurrentHashMap<>();
    private static String asked="";
    private static final List<Runnable> waiting=new ArrayList<>();   // told once the letters are there
    private final Paint sprite=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
    private final List<GameFonts.Placed> placed=new ArrayList<>();

    /** Reads the game's letters out of the player's files in the background, once for each place; `ready` is run on that
     *  thread when they can be used. What is missing is logged and the system's serif stays. */
    static synchronized void load(File cache,String gameDir,String updateDir,Runnable ready) {
        // For trying the pages without them: an empty file "off" in the folder.
        if (gameDir==null || new File(cache,"off").exists()) return;
        String from=gameDir+"\n"+updateDir;
        if (from.equals(asked)) {         // asked before: the pages that came later are told too
            if (found==null) waiting.add(ready); else if (found.any()) new Thread(ready,"game-fonts").start();
            return;
        }
        found=null; waiting.add(ready);
        asked=from;
        new Thread(() -> {
            try {
                GameFonts.Found f=GameFonts.load(new File(gameDir),updateDir==null ? null : new File(updateDir),cache);
                Typeface[] faces=new Typeface[GameFonts.NAMES.length];
                for (int i=0;i<faces.length;++i) if (f.fonts[i]!=null) try { faces[i]=Typeface.createFromFile(f.fonts[i]); }
                    catch (RuntimeException e) { Log.w(Title.TAG,"fonts: "+GameFonts.NAMES[i]+": "+e); }
                pictures.clear(); game=faces; found=f;
                if (!f.missing.isEmpty()) Log.w(Title.TAG,"fonts: the system's serif stands in for: "+f.missing);
                List<Runnable> tell;
                synchronized (CanvasPainter.class) { tell=new ArrayList<>(waiting); waiting.clear(); }
                if (f.any()) for (Runnable r:tell) r.run();
            } catch (RuntimeException | OutOfMemoryError e) { Log.w(Title.TAG,"fonts: not read: "+e); }
        },"game-fonts").start();
    }

    void canvas(Canvas c) { canvas=c; }

    private android.graphics.Bitmap ground;
    private String grounded="";
    /** Painted into a picture of the canvas's size, once; thousands of strokes are not drawn again at each change. */
    @Override public void backdrop(String key,float height,java.util.function.Consumer<GuidePages.Painter> art) {
        int w=canvas.getWidth(), h=canvas.getHeight();
        String now=key+" "+w+"x"+h;
        if (!now.equals(grounded)) {
            if (ground==null || ground.getWidth()!=w || ground.getHeight()!=h) ground=android.graphics.Bitmap.createBitmap(w,h,android.graphics.Bitmap.Config.ARGB_8888);
            Canvas screen=canvas;
            canvas=new Canvas(ground);
            canvas.scale(w/GuidePages.WIDTH,w/GuidePages.WIDTH);
            art.accept(this);
            canvas=screen;
            grounded=now;
        }
        canvas.save(); canvas.scale(GuidePages.WIDTH/w,GuidePages.WIDTH/w);
        canvas.drawBitmap(ground,0,0,null);
        canvas.restore();
    }

    private Paint paint(int color) { paint.setStyle(Paint.Style.FILL); paint.setShader(null); paint.setColor(color); return paint; }
    private Paint text(float size,int font,int color) {
        paint(color).setTextSize(size);
        // The game's fonts by slot; its condensed face for the small slanted words, where the display italic is too fine.
        Typeface[] own=game;
        Typeface face=own==null ? null : own[font==GuidePages.SERIF ? GameFonts.TEXT : font==GuidePages.BOLD ? GameFonts.BOLD
            : font==GuidePages.ITALIC && size<20 ? GameFonts.TEXT_ITALIC : GameFonts.DISPLAY_ITALIC];
        paint.setTypeface(face!=null ? face : faces[font]);
        // The fallback for the game's wide heavy numerals: the system's serif stretched and thickened.
        boolean stretched=face==null && font==GuidePages.HEAVY;
        paint.setTextScaleX(stretched ? 1.35f : 1); paint.setFakeBoldText(stretched);
        return paint;
    }
    /** The pictures of the game's date numerals, for the texts it writes with them; else null. */
    private static GameFonts.Numerals numerals(String s,int font) {
        GameFonts.Found f=found;
        return font==GuidePages.HEAVY && f!=null && f.numerals!=null && GameFonts.Numerals.draws(s) ? f.numerals : null;
    }
    @Override public void box(float x,float y,float w,float h,float round,int color) {
        rect.set(x,y,x+w,y+h);
        canvas.drawRoundRect(rect,round,round,paint(color));
    }
    @Override public void shape(float[] xy,int color) {
        path.reset();
        path.moveTo(xy[0],xy[1]);
        for (int i=2;i<xy.length;i+=2) path.lineTo(xy[i],xy[i+1]);
        path.close();
        canvas.drawPath(path,paint(color));
    }
    @Override public void fade(float x,float y,float w,float h,int top,int bottom) {
        paint(0xff000000).setShader(new android.graphics.LinearGradient(x,y,x,y+h,top,bottom,android.graphics.Shader.TileMode.CLAMP));
        canvas.drawRect(x,y,x+w,y+h,paint);
        paint.setShader(null);
    }
    @Override public void line(float x1,float y1,float x2,float y2,float width,int color) {
        paint(color).setStrokeWidth(width);
        canvas.drawLine(x1,y1,x2,y2,paint);
    }
    @Override public void arc(float cx,float cy,float radius,float from,float sweep,float width,int color) {
        paint(color).setStyle(Paint.Style.STROKE); paint.setStrokeWidth(width);
        rect.set(cx-radius,cy-radius,cx+radius,cy+radius);
        canvas.drawArc(rect,from,sweep,false,paint);
    }
    @Override public void text(String s,float x,float y,float size,int font,int color) {
        GameFonts.Numerals n=numerals(s,font);
        if (n==null) { canvas.drawText(s,x,y,text(size,font,color)); return; }
        placed.clear();
        n.place(s,size,placed);
        // Tinted by multiplying, so that the grain of the game's pictures stays.
        sprite.setColorFilter(new PorterDuffColorFilter(color,PorterDuff.Mode.MULTIPLY));
        for (GameFonts.Placed p:placed) {
            Bitmap b=pictures.computeIfAbsent(p.picture,q -> Bitmap.createBitmap(q.argb,q.width,q.height,Bitmap.Config.ARGB_8888));
            rect.set(x+p.x,y+p.y,x+p.x+p.w,y+p.y+p.h);
            canvas.drawBitmap(b,null,rect,sprite);
        }
    }
    @Override public float width(String s,float size,int font) {
        GameFonts.Numerals n=numerals(s,font);
        return n!=null ? n.place(s,size,null) : text(size,font,0).measureText(s);
    }
    @Override public void turn(float degrees,float cx,float cy) { canvas.save(); canvas.rotate(degrees,cx,cy); }
    @Override public void clip(float x,float y,float w,float h) { canvas.save(); canvas.clipRect(x,y,x+w,y+h); }
    @Override public void unclip() { canvas.restore(); }
}
