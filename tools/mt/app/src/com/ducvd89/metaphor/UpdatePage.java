// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.function.Consumer;

/** The side menu's "App update": its line and its page. No Android classes (tests/mt/menu). */
final class UpdatePage {
    private UpdatePage() {}
    static final String NAME="App update", CHECK="check", DOWNLOAD="download", STOP="stop", INSTALL="install", AUTOMATIC="automatic";

    enum Phase { IDLE, CHECKING, NONE, FOUND, RUNNING, READY, INSTALLING }
    static final class View {
        String installed="", version="", problem;
        Phase phase=Phase.IDLE;
        long done, total;
        boolean source=true, automatic=true, any=true;
        /** When GitHub was last asked, in words; null: never. */
        String checked;
    }

    /** The menu's second line. */
    static String summary(View v) {
        if (!v.source) return "No update source";
        switch (v.phase) {
            case CHECKING: return "Checking\u2026";
            case FOUND: return v.version+" available";
            case RUNNING: return "Downloading "+percent(v)+" %";
            case READY: return v.version+" ready";
            case INSTALLING: return "Installing\u2026";
            default: return v.installed;
        }
    }
    private static long percent(View v) { return v.total<=0 ? 0 : 100*v.done/v.total; }
    private static String size(long bytes) { return Math.max(1,Math.round(bytes/1048576.0))+" MB"; }

    static MtPage page(View v,Consumer<String> act,Runnable back) {
        MtPage p=new MtPage(); p.title=NAME; p.wide=true;
        String now="You have version "+v.installed+".", say, row=null, does=null, help="";
        if (!v.source) say=now+"\nThis build has no update source, so it never looks for a newer version.";
        else switch (v.phase) {
            case CHECKING: say=now+"\nLooking for a newer version\u2026"; break;
            case FOUND:
                say=now+"\nVersion "+v.version+" is available ("+size(v.total)+").";
                row=v.done>0 ? "Go on with the download" : "Download "+v.version; does=DOWNLOAD; help="You can play meanwhile. It goes on where it stopped."; break;
            case RUNNING: say=now+"\nDownloading version "+v.version+": "+size(v.done)+" of "+size(v.total)+"."; row="Stop the download"; does=STOP; help="What is already downloaded is kept."; break;
            case READY:
                say=now+"\nVersion "+v.version+" is downloaded and checked.";
                row="Install "+v.version+"\u2026"; does=INSTALL; help="Save first: the game closes. You are asked before that. Your saves are backed up and stay."; break;
            case INSTALLING: say=now+"\nAndroid installs version "+v.version+"."; row="Install "+v.version+"\u2026"; does=INSTALL; help="If Android's question is gone, ask again."; break;
            case NONE: say=now+(v.any ? "\nThis is the latest version." : "\nThere is no release yet."); row="Check now"; does=CHECK; break;
            default: say=now; row="Check now"; does=CHECK;
        }
        if (v.source && v.checked!=null && (v.phase==Phase.NONE || v.phase==Phase.IDLE)) say+="\nLast checked: "+v.checked;
        p.add(MtPage.TEXT,say);
        if (v.phase==Phase.RUNNING) p.add(MtPage.BAR,"").at=v.total<=0 ? -1 : v.done/(float)v.total;
        if (v.source && v.problem!=null) p.add(MtPage.TEXT,v.problem).tone=MtPage.WARN;
        p.entry("Back",null,back);
        p.prefer=row==null ? "Back" : row;
        if (row!=null) { String what=does; MtPage.Row r=p.add(MtPage.ENTRY,row); r.help=help; r.act=() -> act.accept(what); }
        if (v.source) {
            MtPage.Row a=p.add(MtPage.SWITCH,"Check automatically");
            a.on=v.automatic; a.help="When the app starts, twice a day at most. A new version is downloaded over Wi-Fi and installed only when you say so."; a.act=() -> act.accept(AUTOMATIC);
        }
        return p;
    }
}
