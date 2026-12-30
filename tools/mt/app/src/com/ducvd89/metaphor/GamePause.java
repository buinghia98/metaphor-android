// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Canvas;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;

/** The pause of the running game for MtActivity: who holds it (PauseState), the process and its clock (GamePauser), sound
 *  and rumble, the screen over the still picture (PauseLook) and the notification (MtHoldService). Main thread, but for
 *  page, started and ended. */
final class GamePause implements MtHoldService.Game {
    static final String KEY="pause_return";   // "Pause in background"

    interface Host {
        /** The pause began or ended: controls and marks are the activity's. */
        void changed();
        /** The game ends as with Quit. */
        void quit();
        int legend();
    }

    final View screen;
    private final Activity activity;
    private final PadBridge pad;
    private final AudioBridge audio;
    private final RumbleBridge rumble;
    private final Host host;
    private final PauseState state=new PauseState();
    private final GamePauser process;
    private boolean ours, covered, closed;
    private volatile boolean held;
    private float downX, downY;

    GamePause(Activity activity,PadBridge pad,AudioBridge audio,RumbleBridge rumble,Host host) {
        this.activity=activity; this.pad=pad; this.audio=audio; this.rumble=rumble; this.host=host;
        process=new GamePauser(on -> { if (on) audio.pause(); else audio.resume(); });
        screen=new Screen(activity);
        screen.setVisibility(View.GONE);
        MtHoldService.game=this;
    }

    // ---------------------------------------------------------------- the game (its starter's thread)

    /** For the game's environment (BB_PAUSE_FILE), before it starts. */
    String page(String path) { return process.page(path); }
    void started(int pid) { process.started(pid); activity.runOnUiThread(() -> { state.started(); apply(); }); }
    /** It ended by itself or is about to be ended. */
    void ended() { process.end(); activity.runOnUiThread(() -> { state.ended(); apply(); }); }

    // ---------------------------------------------------------------- the player

    /** The game stands still, or is about to (any thread). */
    boolean held() { return held; }
    boolean byPlayer() { return state.byPlayer(); }
    void toggle() { if (state.byPlayer()) goOn(); else pause(); }
    @Override public void pause() { state.pause(); apply(); }
    void goOn() { state.goOn(); apply(); }
    @Override public void swipedAway() { host.quit(); }

    /** This app opens a file chooser: coming back from it is no return to the game. */
    void ownScreen(boolean open) { ours=open; }
    /** asked: a window for the game's own question is open. */
    void left(boolean onReturn,boolean asked) { state.left(onReturn,ours,asked); apply(); }
    void back() { ours=false; state.back(); apply(); }
    void intent(Intent i) { if (i!=null && i.getBooleanExtra(MtHoldService.GO_ON,false)) goOn(); }

    /** The menu or another page of the app is in front. */
    void covered(boolean on) { covered=on; show(); }

    /** A key while nothing covers the game. True: it is dealt with. */
    boolean key(KeyEvent e) {
        int what=state.key(e.getAction(),e.getKeyCode(),e.getScanCode(),e.getRepeatCount(),e.isFromSource(InputDevice.SOURCE_GAMEPAD));
        if (what==PauseState.GO_ON) apply();
        return what!=PauseState.PASS;
    }
    /** Sticks and triggers: nobody's while the game is paused (what is held then stays out of the game until let go). */
    boolean motion(MotionEvent e) {
        if (!state.byPlayer()) return false;
        pad.heldBack(e);
        return e.isFromSource(InputDevice.SOURCE_JOYSTICK);
    }

    // ----------------------------------------------------------------

    private void apply() {
        if (closed) return;
        boolean hold=state.held();
        if (hold!=held) {
            held=hold;
            pad.reset();              // before it stops, and again so that the press that ends the pause is not the game's
            audio.mute(hold);         // at once: the stop may wait for a save
            rumble.setPaused(hold);
        }
        if (!state.running()) { if (hold) audio.pause(); else audio.resume(); }   // else with the process
        process.hold(hold);
        // The screen may go off, and the device sleep, while the player has paused.
        if (state.byPlayer()) activity.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else activity.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        MtHoldService.show(activity,state.running(),hold);
        host.changed();
        show();
    }
    private void show() { screen.setVisibility(state.byPlayer() && !covered ? View.VISIBLE : View.GONE); }

    void close() {
        closed=true;
        if (MtHoldService.game==this) MtHoldService.game=null;
        process.end(); process.close();
        MtHoldService.show(activity,false,false);
    }

    /** Over the picture; it draws when it appears and not again. */
    private final class Screen extends View {
        private final CanvasPainter painter=new CanvasPainter();
        Screen(Context c) { super(c); setFocusable(false); setContentDescription("Paused"); }
        @Override protected void onDraw(Canvas c) {
            float unit=getHeight()/MtLook.HIGH;
            if (unit<=0) return;
            c.save(); c.scale(unit,unit);
            painter.canvas(c);
            PauseLook.draw(painter,getWidth()/unit,host.legend());
            c.restore();
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            if (e.getActionMasked()==MotionEvent.ACTION_DOWN) { downX=e.getX(); downY=e.getY(); }
            else if (e.getActionMasked()==MotionEvent.ACTION_UP) {
                float far=24*getResources().getDisplayMetrics().density;
                if (Math.abs(e.getX()-downX)<far && Math.abs(e.getY()-downY)<far) { performClick(); goOn(); }
            }
            return true;
        }
    }
}
