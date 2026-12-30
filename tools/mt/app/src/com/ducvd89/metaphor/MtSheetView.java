// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.PixelFormat;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.SystemClock;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

/** A page of the app on the screen, drawn by MtLook: it takes the pad, the keys and fingers. Nothing runs while it is
 *  not shown. */
final class MtSheetView extends View {
    interface Source { MtPage page(); }

    final MtLook look=new MtLook();
    private final CanvasPainter painter=new CanvasPainter();
    private final Source source;
    private final Runnable outside;
    /** How often a page that changes by itself is read again; 0: only when told. */
    private final int every;
    private float unit=2, downX, downY, lastY;
    private boolean dragged;

    MtSheetView(Context c,Source source,Runnable outside,int every) {
        super(c); this.source=source; this.outside=outside; this.every=every;
        setFocusable(true); setFocusableInTouchMode(true);
        if (Build.VERSION.SDK_INT>=26) setDefaultFocusHighlightEnabled(false);
    }
    /** To be shown anew: it slides in again, its first row chosen. */
    void open() { look.reset(); setVisibility(VISIBLE); requestFocus(); invalidate(); }

    @Override protected void onDraw(Canvas c) {
        unit=getHeight()/MtLook.HIGH;
        if (unit<=0) return;
        look.page(source.page());
        c.save(); c.scale(unit,unit);
        painter.canvas(c);
        long now=SystemClock.uptimeMillis();
        look.draw(painter,getWidth()/unit,now);
        c.restore();
        if (look.moving(now)) postInvalidateOnAnimation();
        else if (every>0) postInvalidateDelayed(every);
    }

    /** A, as the screens before it tap the focused control. */
    @Override public boolean performClick() { super.performClick(); look.activate(); invalidate(); return true; }

    private static boolean confirms(KeyEvent e) {
        int k=e.getKeyCode();
        return k==KeyEvent.KEYCODE_BUTTON_A || e.getScanCode()==304 || k==KeyEvent.KEYCODE_DPAD_CENTER || k==KeyEvent.KEYCODE_ENTER
            || k==KeyEvent.KEYCODE_NUMPAD_ENTER;
    }
    private static int direction(int k) {
        return k==KeyEvent.KEYCODE_DPAD_UP ? MtLook.UP : k==KeyEvent.KEYCODE_DPAD_DOWN ? MtLook.DOWN
            : k==KeyEvent.KEYCODE_DPAD_LEFT ? MtLook.LEFT : k==KeyEvent.KEYCODE_DPAD_RIGHT ? MtLook.RIGHT : -1;
    }
    @Override public boolean onKeyDown(int code,KeyEvent e) {
        int d=direction(code);
        if (d>=0) { look.key(d); invalidate(); return true; }
        if (confirms(e)) return true;
        // B and Back close the list of a choice first; else they are the window's.
        if (look.picking() && (code==KeyEvent.KEYCODE_BACK || code==KeyEvent.KEYCODE_BUTTON_B || e.getScanCode()==305)) return true;
        return super.onKeyDown(code,e);
    }
    @Override public boolean onKeyUp(int code,KeyEvent e) {
        if (direction(code)>=0) return true;
        if (confirms(e)) { performClick(); return true; }
        boolean b=code==KeyEvent.KEYCODE_BUTTON_B || e.getScanCode()==305;
        if (look.picking() && (b || code==KeyEvent.KEYCODE_BACK)) { look.back(); invalidate(); return true; }
        // A pad whose B Android does not know would not get Back made of it.
        if (e.getScanCode()==305 && code!=KeyEvent.KEYCODE_BUTTON_B) { outsideBack.run(); return true; }
        return super.onKeyUp(code,e);
    }
    /** What B does when Android makes no Back of it. */
    Runnable outsideBack=() -> {};

    @Override public boolean onTouchEvent(MotionEvent e) {
        float x=e.getX()/unit, y=e.getY()/unit;
        int what=e.getActionMasked();
        if (what==MotionEvent.ACTION_DOWN) { downX=x; downY=lastY=y; dragged=false; return true; }
        if (what==MotionEvent.ACTION_MOVE) {
            float slop=ViewConfiguration.get(getContext()).getScaledTouchSlop()/unit;
            if (Math.abs(y-downY)>slop || Math.abs(x-downX)>slop) dragged=true;
            if (dragged) { look.drag(downX,downY,x,y,y-lastY); lastY=y; invalidate(); }
            return true;
        }
        if (what==MotionEvent.ACTION_UP && !dragged) {
            if (!look.tap(x,y)) { if (!look.back()) outside.run(); }
            invalidate();
        }
        return true;
    }

    /** A brush stroke behind a line of words (the start's "Starting…"). */
    static Drawable brush() {
        return new Drawable() {
            private final CanvasPainter p=new CanvasPainter();
            @Override public void draw(Canvas c) {
                android.graphics.Rect b=getBounds();
                p.canvas(c);
                float h=b.height();
                GuideArt.stroke(p,b.left+h*0.3f,b.top,b.width()-h*0.9f,h,GuidePages.MAGENTA,11);
            }
            @Override public void setAlpha(int a) {}
            @Override public void setColorFilter(ColorFilter f) {}
            @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
        };
    }
}
