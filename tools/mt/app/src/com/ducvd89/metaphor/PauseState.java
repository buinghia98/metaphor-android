// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** Who holds the game, and what a key does meanwhile. The player pauses (menu, notification) and goes on; leaving the app
 *  always holds the game, and with "Pause in background" it comes back paused and waits. No Android classes
 *  (tests/mt/pause). */
final class PauseState {
    /** What becomes of a key: the game's (or whoever is in front), nobody's, or the game goes on. */
    static final int PASS=0, SWALLOW=1, GO_ON=2;
    private static final int DOWN=0;                                   // KeyEvent.ACTION_DOWN
    private static final int A=96, START=108, CENTER=23, ENTER=66;     // KeyEvent.KEYCODE_*
    private static final int SCAN_A=304, SCAN_START=315;               // the Thor's

    private boolean running, player, away;
    /** The press that let the game go on: its repeats and its end are nobody's. */
    private boolean goneOn;
    private int goneKey;

    /** A game begins: whoever paused the one before it has nothing to do with this one. */
    void started() { running=true; player=false; }
    void ended() { running=false; player=false; }
    void pause() { if (running) player=true; }
    void goOn() { player=false; }
    /** The app is no longer seen. onReturn: the player wants to come back to a paused game; ours: it is only a file chooser
     *  this app opened; asked: the game waits for an answer anyway (a name, a message), which stands there on the return. */
    void left(boolean onReturn,boolean ours,boolean asked) {
        away=true;
        if (running && onReturn && !ours && !asked) player=true;
    }
    void back() { away=false; }

    boolean running() { return running; }
    boolean byPlayer() { return player; }
    /** The game has to stand still. */
    boolean held() { return player || away; }

    /** A key while nothing of the app is in front of the game. gamepad: it comes from a pad. */
    int key(int action,int code,int scan,int repeat,boolean gamepad) {
        if (goneOn && (scan!=0 ? scan : -code)==goneKey) {
            if (action==DOWN && repeat==0) goneOn=false;                  // a new press of it: judged below
            else { if (action!=DOWN) goneOn=false; return SWALLOW; }
        }
        if (!player) return PASS;
        boolean on=code==A || scan==SCAN_A || code==START || scan==SCAN_START || code==CENTER || code==ENTER;
        if (on && action==DOWN && repeat==0) {
            goneOn=true; goneKey=scan!=0 ? scan : -code;
            player=false;
            return GO_ON;
        }
        return on || gamepad ? SWALLOW : PASS;
    }
}
