// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.RandomAccessFile;
import java.util.concurrent.atomic.AtomicInteger;

/** GamePauser with a real process that says something every few milliseconds. */
public final class PauserTest {
    private static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); }
    private static final AtomicInteger said=new AtomicInteger();
    private static Process game() throws Exception {
        Process p=new ProcessBuilder("/bin/sh","-c","while :; do echo x; sleep 0.01; done").start();
        Thread t=new Thread(() -> { try { while (p.getInputStream().read()>=0) said.incrementAndGet(); } catch (Exception ignored) {} });
        t.setDaemon(true); t.start();
        return p;
    }
    private static boolean runs() throws Exception { int a=said.get(); Thread.sleep(300); return said.get()-a>4; }
    private static long paused(String page) throws Exception {
        try (RandomAccessFile f=new RandomAccessFile(page,"r")) { f.seek(8); return Long.reverseBytes(f.readLong())/1000000; }
    }
    private static void saving(String page,int n) throws Exception {
        try (RandomAccessFile f=new RandomAccessFile(page,"rw")) { f.seek(32); f.writeInt(Integer.reverseBytes(n)); }
    }

    public static void main(String[] args) throws Exception {
        String page=args[0];
        AtomicInteger stopped=new AtomicInteger();
        GamePauser p=new GamePauser(on -> stopped.addAndGet(on ? 1 : -1));
        check(p.page(page).equals(page),"a page");
        Process g=game();
        p.started((int)g.pid());
        check(runs(),"it runs");
        p.hold(true); p.hold(true); Thread.sleep(100);
        check(!runs() && stopped.get()==1,"held");
        p.hold(false); Thread.sleep(50);
        check(runs() && stopped.get()==0 && paused(page)>300 && paused(page)<900,"goes on: "+paused(page)+" ms paused");
        for (int i=0;i<201;++i) p.hold(i%2==0);
        Thread.sleep(100); check(!runs() && stopped.get()==1,"many times quickly: the last one counts");
        p.hold(false); Thread.sleep(50); check(runs(),"and on");

        saving(page,1);
        p.hold(true); Thread.sleep(50);
        check(runs() && stopped.get()==0,"a save is being written: it may finish");
        saving(page,0); Thread.sleep(80);
        check(!runs() && stopped.get()==1,"then it stops");
        p.hold(false); Thread.sleep(50);
        saving(page,1); p.hold(true); Thread.sleep(3200);
        check(!runs(),"but not for ever"); saving(page,0);
        p.hold(false); Thread.sleep(50); check(runs(),"and on again");

        p.hold(true); Thread.sleep(100);
        p.end(); check(stopped.get()==0,"over");           // Quit or Restart while paused
        g.destroyForcibly(); check(g.waitFor()!=0,"a stopped process can be ended");
        check(p.page(page).equals(page) && paused(page)==0,"a new page for the next game");
        g=game(); p.started((int)g.pid()); Thread.sleep(100);
        check(!runs(),"held from its start while the app is away");
        p.hold(false); Thread.sleep(50); check(runs(),"the new game runs");
        p.hold(true); Thread.sleep(50); g.destroyForcibly(); g.waitFor(); p.hold(false); Thread.sleep(50); p.end();   // it died while paused
        p.close();
        System.out.println("pauser: all right");
    }
}
