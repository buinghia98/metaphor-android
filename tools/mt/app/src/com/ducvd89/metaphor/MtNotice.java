// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.SystemClock;
import android.view.KeyEvent;
import java.io.File;

/** The window for the system's messages (MtAsk): a title, the words and OK. A, B and Start close it (and a finger on OK);
 *  keys in the first moment are not taken, so a press meant for the game does not close it unread. While it is up the
 *  game gets no input. */
final class MtNotice {
    private final Activity activity;
    private final File request;
    private final Runnable opening, closed;
    private AlertDialog dialog;
    private MtAsk.Request asked;
    private long since;

    MtNotice(Activity activity,File base,Runnable opening,Runnable closed) {
        this.activity=activity; this.request=new File(base,"dialog.request");
        this.opening=opening; this.closed=closed;
    }

    /** Called a few times a second. mayShow: a game is running, nothing else asks and the app is in front. */
    void poll(boolean mayShow) {
        if (!mayShow) return;   // no sign of life: the game stops waiting by itself
        MtAsk.Request r=MtAsk.read(request);
        if (dialog!=null && (r==null || !r.serial.equals(asked.serial))) close();   // the game took it back
        if (r==null) return;
        if (dialog==null) show(r);
        MtAsk.shown(request);
    }

    boolean showing() { return dialog!=null; }
    void close() {
        AlertDialog d=dialog;
        if (d==null) return;
        dialog=null; asked=null;
        d.dismiss();
        closed.run();
    }

    private void show(MtAsk.Request r) {
        opening.run();
        asked=r; since=SystemClock.uptimeMillis();
        dialog=new AlertDialog.Builder(activity,android.R.style.Theme_Material_Dialog_Alert)
            .setTitle(r.title).setMessage(r.message).setPositiveButton("OK",(d,w) -> answer()).create();
        dialog.setCancelable(false);
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnKeyListener((d,code,e) -> controller(code,e));
        Dress.show(dialog);
    }
    private void answer() {
        if (asked!=null) MtAsk.answer(request,asked);
        close();
    }
    /** The Thor's scan codes (304 A, 305 B, 315 Start) and Android's names for other pads. */
    private boolean controller(int code,KeyEvent e) {
        int scan=e.getScanCode();
        if (!(code==KeyEvent.KEYCODE_BUTTON_A || scan==304 || code==KeyEvent.KEYCODE_BUTTON_B || scan==305
                || code==KeyEvent.KEYCODE_BUTTON_START || scan==315 || code==KeyEvent.KEYCODE_BACK
                || code==KeyEvent.KEYCODE_ENTER || code==KeyEvent.KEYCODE_DPAD_CENTER)) return false;
        if (e.getAction()==KeyEvent.ACTION_UP && e.getDownTime()-since>600) answer();
        return true;   // taken whole, so no fallback key follows
    }
}
