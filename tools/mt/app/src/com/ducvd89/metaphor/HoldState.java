// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** When the notification's service is started, stopped or told (MtHoldService). Android ends an app whose started
 *  foreground service is stopped before it has shown itself, so a stop that comes early waits until it has, and then it
 *  stops by itself. One thread. No Android classes (tests/mt/pause). */
final class HoldState {
    static final int NOTHING=0, START=1, STOP=2, TELL=3;
    private boolean wanted, pending, up, stopping, paused;

    /** A game runs or not, and whether it is paused: what is to be done now. */
    int want(boolean game,boolean pause) {
        boolean other=pause!=paused;
        wanted=game; paused=pause;
        if (game) {
            if (pending) return NOTHING;                 // it shows the newest state when it comes up
            if (up && !stopping) return other ? TELL : NOTHING;
            pending=true; stopping=false;
            return START;
        }
        if (pending || !up || stopping) return NOTHING;
        stopping=true;
        return STOP;
    }
    /** Android would not start it. */
    void refused() { pending=false; }
    /** It was started and has shown itself. False: nobody wants it any more, it has to stop itself. */
    boolean shown() {
        pending=false; up=true;
        if (!wanted) stopping=true;
        return wanted;
    }
    /** It is gone (one that was asked for meanwhile is still to come). */
    void gone() { if (!pending) up=false; stopping=false; }
    boolean paused() { return paused; }
}
