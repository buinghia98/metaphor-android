// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.function.Consumer;

/** The side menu's Saves: a first page of four choices, the save folder's page and "More". What they show is in View; what
 *  a row does goes to SaveScreen by its name. No Android classes (tests/mt/menu). */
final class SavesPage {
    private SavesPage() {}
    /** Pages, as MtActivity's subPage names them; the part after the slash is the row they are opened from. */
    static final String MAIN="Saves", FOLDER="Saves/Save folder", MORE="Saves/More\u2026";
    static final String CHOOSE="choose", CHOOSE_BETWEEN="between", STOP="stop", BESIDE="beside", BACK_UP="backup", RESTORE="restore", AUTOMATIC="automatic",
        EXPORT="export", IMPORT="import";

    static final class View {
        /** The save folder's name; null: the saves are in the app alone. */
        String folder;
        /** Where the backups go, in words; null: nowhere yet. */
        String backups;
        /** When, in words; null: never. */
        String lastBackup, lastPut;
        String backupFailure, folderFailure;
        /** The folder holds other saves than the app; `unfinished`: a copy there is under way. */
        boolean differs, unfinished;
        boolean automatic=true;
        /** The player chose a folder for the backups in an earlier version. */
        boolean ownBackups;
    }

    static MtPage page(String sub,View v,Consumer<String> open,Consumer<String> act,Runnable back) {
        MtPage p=new MtPage();
        p.wide=true;
        MtPage.Row b=new MtPage.Row(MtPage.ENTRY,"Back"); b.act=back;
        if (sub.equals(FOLDER)) folder(p,b,v,act);
        else if (sub.equals(MORE)) more(p,b,v,act);
        else main(p,b,v,open,act);
        return p;
    }
    private static void warn(MtPage p,String text) { p.add(MtPage.TEXT,text).tone=MtPage.WARN; }
    private static MtPage.Row row(MtPage p,String label,String value,String help,Runnable act) {
        MtPage.Row r=p.add(MtPage.ENTRY,label); r.value=value; r.help=help; r.act=act; return r;
    }

    private static void main(MtPage p,MtPage.Row back,View v,Consumer<String> open,Consumer<String> act) {
        p.title="Saves"; p.prefer="Save folder";
        p.add(MtPage.TEXT,v.folder==null ? "The game saves inside the app. Backups are kept outside it, so they stay if you remove the app."
            : "The game saves inside the app. Every save and its backups also go into your save folder.");
        problems(p,v);
        p.rows.add(back);
        row(p,"Save folder",v.folder==null ? "In the app" : v.folder,"A folder of your own, on this device or a memory card, that always has your latest saves.",() -> open.accept(FOLDER));
        row(p,"Back up now",v.lastBackup==null ? "Never" : v.lastBackup,"The last backup's time is shown."+(v.automatic ? " One is also made after each save." : " Backups after each save are off."),
            () -> act.accept(BACK_UP));
        row(p,"Restore a backup\u2026","","Choose one by its date. The saves you have now are backed up first.",() -> act.accept(RESTORE));
        row(p,"More\u2026","","Export, import, and backups after each save.",() -> open.accept(MORE));
    }
    private static void problems(MtPage p,View v) {
        // One folder for both: one sentence, not two.
        if (v.folderFailure!=null) warn(p,v.folderFailure+" Your saves are safe in the app"+(v.backupFailure!=null ? ", but they are not backed up." : "."));
        else if (v.backupFailure!=null) warn(p,"The last backup failed. "+v.backupFailure);
        if (v.unfinished) warn(p,"The saves in your save folder are not complete. Another app may still be copying them.");
        else if (v.differs) warn(p,"Your save folder has other saves than the app. Choose which ones to use.");
    }

    private static void folder(MtPage p,MtPage.Row back,View v,Consumer<String> act) {
        p.title="Save folder"; p.prefer=v.differs || v.unfinished ? "Choose which saves to use\u2026" : v.folder==null ? "Choose a folder\u2026" : "Back";
        p.add(MtPage.TEXT,v.folder==null ? "Your saves are in the app alone. Choose a folder and every save is put there too, as plain files that a sync app can carry."
            : "Every save is put into \""+v.folder+"\". If newer saves appear there, from a sync app or another device, the game takes them at its next start.");
        if (v.folder!=null && v.lastPut!=null) p.add(MtPage.TEXT,"Last put there: "+v.lastPut);
        if (v.folder==null && v.backups!=null) p.add(MtPage.TEXT,"Backups are kept in "+v.backups);
        problems(p,v);
        p.rows.add(back);
        if (v.differs || v.unfinished) row(p,"Choose which saves to use\u2026","","Shows when each was saved. The others are kept as a backup.",() -> act.accept(CHOOSE_BETWEEN));
        row(p,v.folder==null ? "Choose a folder\u2026" : "Choose another folder\u2026","","The app reaches only the folder you choose. Backups go there too.",() -> act.accept(CHOOSE));
        if (v.folder!=null) row(p,"Stop using this folder","","The saves in it stay there.",() -> act.accept(STOP));
        else if (v.ownBackups) row(p,"Keep backups beside the game's files","","Instead of the folder you chose for them earlier. Those backups stay and can still be restored.",() -> act.accept(BESIDE));
    }

    private static void more(MtPage p,MtPage.Row back,View v,Consumer<String> act) {
        p.title="More for saves"; p.prefer="Back";
        p.rows.add(back);
        MtPage.Row r=p.add(MtPage.SWITCH,"Back up after each save"); r.on=v.automatic; r.act=() -> act.accept(AUTOMATIC);
        r.help="The last "+SaveKeeper.KEEP+" backups are kept.";
        row(p,"Export to a file\u2026","","All saves in one zip file, wherever you want it.",() -> act.accept(EXPORT));
        row(p,"Import saves\u2026","","From an exported file, or from a folder with saves. You are asked before anything is replaced.",() -> act.accept(IMPORT));
    }
}
