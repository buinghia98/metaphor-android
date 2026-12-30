// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** Stops the game's process and lets it go on, on a thread of its own: a stop waits for a save that is being written (at
 *  most SAVE_MS; the app might be ended while the game stands still) and for the threads to stand. The game's clock is
 *  kept still meanwhile (bbpause.c, runtime_pause.h). */
final class GamePauser {
    static { System.loadLibrary("bbpresent"); }
    private static native long nativeNew(String path);
    private static native void nativeFree(long page);
    private static native boolean nativeSaving(long page);
    private static native boolean nativeStop(long page,int pid);
    private static native void nativeGo(long page,int pid);

    private static final long SAVE_MS=3000;
    private static final int SIGSTOP=19, SIGCONT=18;
    /** Called when the game has come to a stop, and just before it goes on. */
    interface Told { void stopped(boolean on); }
    private final Told told;
    private final Object work=new Object();   // held while the process is dealt with; `this` only for what is wanted
    private long page;
    private int pid;
    private boolean stopped;
    private boolean want, ready, settled, closed;
    private long since;

    GamePauser(Told told) {
        this.told=told;
        Thread t=new Thread(this::run,"game-pause");
        t.setDaemon(true); t.start();
    }

    /** Before a game is started: the page of its pauses. The path goes to it as BB_PAUSE_FILE; empty: none. */
    String page(String path) {
        end();
        synchronized (work) { page=nativeNew(path); return page!=0 ? path : ""; }
    }
    void started(int process) {
        synchronized (work) { pid=process; }
        synchronized (this) { ready=process>0; unsettle(); }
    }
    /** Never waits. */
    synchronized void hold(boolean on) { if (want!=on) { want=on; unsettle(); } }
    private void unsettle() { settled=false; since=android.os.SystemClock.uptimeMillis(); notifyAll(); }
    /** The game is over, or is about to be ended (which a stopped process does not hinder). */
    void end() {
        synchronized (this) { ready=false; }
        synchronized (work) { pid=0; if (stopped) told.stopped(false); stopped=false; if (page!=0) nativeFree(page); page=0; }
    }
    synchronized void close() { closed=true; notifyAll(); }

    private void run() {
        for (;;) {
            boolean on, patient, ok;
            synchronized (this) {
                while (!closed && (!ready || settled)) try { wait(); } catch (InterruptedException e) { return; }
                if (closed) return;
                on=want; patient=android.os.SystemClock.uptimeMillis()-since<SAVE_MS;
            }
            synchronized (work) { ok=pid<=0 || step(on,patient); }
            if (ok) synchronized (this) { if (want==on) settled=true; }
            else try { Thread.sleep(20); } catch (InterruptedException e) { return; }
        }
    }
    /** False: a save is being written, again in a moment. */
    private boolean step(boolean on,boolean patient) {
        if (on==stopped) return true;
        if (!on) { told.stopped(false); if (page!=0) nativeGo(page,pid); else android.os.Process.sendSignal(pid,SIGCONT); stopped=false; return true; }
        if (page==0) { android.os.Process.sendSignal(pid,SIGSTOP); stopped=true; told.stopped(true); return true; }
        if (patient && nativeSaving(page)) return false;
        if (!nativeStop(page,pid)) return true;
        if (patient && nativeSaving(page)) { nativeGo(page,pid); return false; }   // it began just then
        stopped=true; told.stopped(true);
        return true;
    }
}
