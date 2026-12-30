// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.os.Looper;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.Consumer;

/** GuidePages.Pictures on Android: the second screen's canvas, and what is painted once and then only moved. Pictures may
 *  be made on another thread; those are handed to the graphics chip whole, so that the moves cost the processor little. */
final class GuideSheets extends CanvasPainter implements GuidePages.Pictures {
    private static final class Sheet {
        final Bitmap image; final float unit;
        Sheet(Bitmap image,float unit) { this.image=image; this.unit=unit; }
    }
    private final Map<String,Sheet> sheets=new ConcurrentHashMap<>();
    private final CanvasPainter hand=new CanvasPainter();    // paints on the main thread, and keeps the pages' ground
    private final Paint paint=new Paint(Paint.FILTER_BITMAP_FLAG|Paint.ANTI_ALIAS_FLAG);
    private final Rect from=new Rect();
    private final RectF to=new RectF();
    private Canvas canvas;
    private Bitmap spare;
    private volatile float unit;

    /** The canvas is scaled by `unit` already. */
    void screen(Canvas c,float unit) { canvas=c; canvas(c); this.unit=unit; }
    /** Points for each unit; 0 before the window has a size. */
    void unit(float unit) { this.unit=unit; }
    boolean ready() { return unit>0; }
    void clear() { sheets.clear(); spare=null; }

    @Override public boolean has(String key) { return sheets.containsKey(key); }
    @Override public void paint(String key,float w,float h,float fine,Consumer<GuidePages.Painter> art) {
        float each=unit*fine;
        int pw=Math.max(1,(int)Math.ceil(w*each)), ph=Math.max(1,(int)Math.ceil(h*each));
        boolean here=Looper.myLooper()==Looper.getMainLooper();
        Bitmap image=null;
        if (here) {
            Sheet old=sheets.get(key);
            if (old!=null && fits(old.image,pw,ph)) image=old.image;
            else if (spare!=null && fits(spare,pw,ph)) { image=spare; spare=null; }
        }
        if (image==null) image=Bitmap.createBitmap(pw,ph,Bitmap.Config.ARGB_8888); else image.eraseColor(0);
        Canvas c=new Canvas(image);
        c.scale(each,each);
        CanvasPainter p=here ? hand : new CanvasPainter();
        p.canvas(c);
        art.accept(p);
        if (!here) {
            Bitmap chip=null;
            try { chip=image.copy(Bitmap.Config.HARDWARE,false); } catch (RuntimeException ignored) {}
            if (chip!=null) { image.recycle(); image=chip; } else image.prepareToDraw();
        }
        sheets.put(key,new Sheet(image,each));
    }
    private static boolean fits(Bitmap b,int w,int h) { return b.isMutable() && b.getWidth()==w && b.getHeight()==h; }
    @Override public void rename(String was,String is) {
        Sheet s=sheets.remove(was), old=s==null ? sheets.remove(is) : sheets.put(is,s);
        if (old!=null && old.image.isMutable()) spare=old.image;
    }
    @Override public void drop(String key) { sheets.remove(key); }

    @Override public void put(String key,float x,float y,float sx,float sy,float alpha) {
        Sheet s=sheets.get(key);
        if (s==null || alpha<=0) return;
        paint.setAlpha(Math.min(255,Math.round(alpha*255)));
        to.set(x,y,x+s.image.getWidth()/s.unit*sx,y+s.image.getHeight()/s.unit*sy);
        canvas.drawBitmap(s.image,null,to,paint);
    }
    @Override public void part(String key,float u,float v,float w,float h,float x,float y,float alpha) {
        Sheet s=sheets.get(key);
        if (s==null || alpha<=0) return;
        // Whole points of the picture, and just the place where those lie: no seams between neighbours.
        from.set(Math.max(0,(int)Math.floor(u*s.unit)),Math.max(0,(int)Math.floor(v*s.unit)),
            Math.min(s.image.getWidth(),(int)Math.ceil((u+w)*s.unit)),Math.min(s.image.getHeight(),(int)Math.ceil((v+h)*s.unit)));
        if (from.isEmpty()) return;
        to.set(x+from.left/s.unit,y+from.top/s.unit,x+from.right/s.unit,y+from.bottom/s.unit);
        paint.setAlpha(Math.min(255,Math.round(alpha*255)));
        canvas.drawBitmap(s.image,from,to,paint);
    }
}
