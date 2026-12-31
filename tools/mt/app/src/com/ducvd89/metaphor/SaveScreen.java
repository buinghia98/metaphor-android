// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.widget.Toast;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;

/** The Saves pages' work and the clock of the automatic copies. Two things follow a save: a backup (a zip, the last few are
 *  kept; SaveKeeper) and, when the player chose a save folder, the saves there as plain files (SaveFolder). To the player it
 *  is one folder: with a save folder the backups go into it too. The rules are in those two; every call to them is on one
 *  thread. */
final class SaveScreen {
    interface Host {
        boolean gameRunning();
        /** Stops the game, then runs `then` on the UI thread. */
        void stopGame(Runnable then);
        /** While saves are being replaced the game must not start. */
        void replacing(boolean on);
        /** What the pages show may have changed (UI thread). */
        void changed();
    }
    /** Request codes of onActivityResult (MtActivity uses 1..5). */
    private static final int FOLDER=40, EXPORT=41, IMPORT=42, IMPORT_FOLDER=43;
    private static final long EVERY=2000;
    /** The save folder: its address (a path, or the chooser's grant) and name. "saveFolder" is older and only says where the
     *  backups go while there is no save folder. BEFORE: folders that may hold backups, one a line, the newest first. */
    private static final String OWN="ownFolder", OWN_NAME="ownFolderName", BACKUPS="saveFolder", BEFORE="backupFoldersBefore";
    private static final int MOST_BEFORE=6;

    private final Activity activity;
    private final SharedPreferences prefs;
    private final Host host;
    private final SaveKeeper keeper;
    private final SaveFolder folder;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final ScheduledExecutorService thread=Executors.newSingleThreadScheduledExecutor();
    private String told, toldFolder, shown="";
    private boolean offered;

    SaveScreen(Activity activity,SharedPreferences prefs,File base,Host host) {
        this.activity=activity; this.prefs=prefs; this.host=host;
        keeper=new SaveKeeper(SaveBackup.saves(base),new File(base,"save-backup.properties"),new SaveKeeper.Place() {
            @Override public SaveStore open() throws IOException { return store(); }
            @Override public List<SaveStore> before() { return storesBefore(); }
        },System::currentTimeMillis,UpdateSource.BESIDE);
        keeper.recover(); // before anything can start the game
        folder=new SaveFolder(keeper,SaveBackup.saves(base),new File(base,"save-folder.state"),System::currentTimeMillis,UpdateSource.BESIDE);
        folder.use(own());
        thread.scheduleWithFixedDelay(() -> look(SaveKeeper.QUIET),EVERY,EVERY,TimeUnit.MILLISECONDS);
    }
    private void look(long quiet) {
        try {
            if (!own().isEmpty()) folder(quiet);
            if (hasFolder() && keeper.poll(quiet)) { // else nothing chosen yet: no game, no saves
                String f=keeper.failure();
                if (f!=null && !f.equals(told)) toast("Your saves were not backed up. "+f);
                told=f;
            }
        } catch (RuntimeException e) { android.util.Log.w(Title.TAG,"save backup",e); }
        changed();
    }
    private void folder(long quiet) {
        if (!folder.poll(tree(own()),quiet)) return;
        String f=folder.failure()!=null ? folder.failure()+" Your saves are safe in the app."
            : folder.waits()==SaveFolder.Next.ASK || folder.waits()==SaveFolder.Next.PULL ? "Your save folder was changed elsewhere. The game looks at it at its next start." : null;
        // Once, until it is well again; what waits at the app's start is asked about right then.
        if (f!=null && !f.equals(toldFolder) && (folder.failure()!=null || host.gameRunning())) toast(f);
        toldFolder=f;
    }
    /** Tells the pages when something they show is new. */
    private void changed() {
        String now=summary()+folder.failure()+folder.waits()+folder.lastPut();
        if (now.equals(shown)) return;
        shown=now;
        main.post(() -> { if (!gone()) host.changed(); });
    }
    /** The app goes to the background: it may not run again. */
    void flush() { if (!thread.isShutdown()) thread.execute(() -> look(0)); }
    void close() { thread.shutdown(); }

    // ---------------------------------------------------------------- the folders

    private File path(String key) { String p=prefs.getString(key,null); return p==null ? null : new File(p); }
    /** A test build beside the other app reads that one's backups and never writes or thins them out: its own go next to them. */
    private File otherFolder() { return UpdateSource.BESIDE ? SaveKeeper.defaultFolder(path("dumpRoot"),path("game")) : null; }
    private File defaultFolder() {
        File d=SaveKeeper.defaultFolder(path("dumpRoot"),path("game"));
        return d==null || !UpdateSource.BESIDE ? d : new File(d.getParentFile(),Title.NAME+" Test saves");
    }
    private String own() { return prefs.getString(OWN,""); }
    /** Where the backups go: the save folder, else the folder chosen for them in an earlier version, else beside the game's files. */
    private boolean hasFolder() { return !own().isEmpty() || prefs.getString(BACKUPS,null)!=null || defaultFolder()!=null; }
    private SaveStore store() throws IOException {
        if (!own().isEmpty()) return storeAt(own(),false); // the player's folder is never made again by itself
        String chosen=prefs.getString(BACKUPS,null);
        if (chosen!=null) return storeAt(chosen,true);
        if (defaultFolder()==null) throw new SaveStore.Unusable("No folder yet");
        return new SaveStore.Folder(defaultFolder());
    }
    private SaveStore storeAt(String address,boolean make) {
        return address.startsWith("content:") ? new SaveSafStore(activity.getContentResolver(),Uri.parse(address)) : new SaveStore.Folder(new File(address),make);
    }
    private List<SaveStore> storesBefore() {
        List<SaveStore> out=new ArrayList<>();
        String chosen=prefs.getString(BACKUPS,null);
        if (chosen!=null) out.add(storeAt(chosen,false));
        if (defaultFolder()!=null) out.add(new SaveStore.Folder(defaultFolder(),false));
        if (otherFolder()!=null) out.add(new SaveStore.Folder(otherFolder(),false));
        for (String a:prefs.getString(BEFORE,"").split("\n")) if (!a.isEmpty()) out.add(storeAt(a,false));
        return out;
    }
    /** A folder that is no longer used is remembered: its backups can still be restored. */
    private String before(String address) {
        StringBuilder out=new StringBuilder(address);
        int n=1;
        for (String a:prefs.getString(BEFORE,"").split("\n")) if (!a.isEmpty() && !a.equals(address) && n++<MOST_BEFORE) out.append('\n').append(a);
        return out.toString();
    }
    private SaveTree tree(String address) {
        return address.startsWith("content:") ? new SaveSafTree(activity.getContentResolver(),Uri.parse(address)) : new SaveTree.Folder(new File(address));
    }
    private String backupsName() {
        String chosen=prefs.getString(BACKUPS,null);
        if (chosen==null) { File d=defaultFolder(); return d==null ? null : d.getPath(); }
        if (!chosen.startsWith("content:")) return chosen;
        try { return DocumentsContract.getTreeDocumentId(Uri.parse(chosen)); } catch (RuntimeException e) { return chosen; }
    }
    /** A folder from the chooser: by its path when the app can write there, else by the chooser's grant; null: neither. */
    private String address(Uri tree) {
        File dir=MtActivity.folderOf(tree);
        if (dir!=null && dir.isDirectory()) {
            File probe=new File(dir,".metaphor-probe");
            boolean wrote=false;
            try (OutputStream out=new java.io.FileOutputStream(probe)) { out.write(1); wrote=true; }
            catch (IOException | SecurityException ignored) {}
            probe.delete();
            if (wrote) return dir.getPath();
        }
        try {
            activity.getContentResolver().takePersistableUriPermission(tree,Intent.FLAG_GRANT_READ_URI_PERMISSION|Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            return tree.toString();
        } catch (SecurityException e) { return null; }
    }

    // ---------------------------------------------------------------- the save folder

    private interface Answer { void run() throws IOException; }
    /** What is in the picked folder, and then which saves count. */
    private void picked(Uri uri) {
        thread.execute(() -> {
            try {
                // Before address(), which writes to see whether it may. A folder that cannot be read is not taken either.
                if (UpdateSource.BESIDE && theirs(uri)) throw new SaveArchive.Bad(SaveGuard.WHY);
                String address=address(uri);
                if (address==null) { tell("This folder does not work","The app may not write in that folder. Choose another one."); return; }
                SaveTree tree=tree(address);
                String name=tree instanceof SaveSafTree ? ((SaveSafTree)tree).name() : new File(address).getName();
                SaveFolder.Start l=folder.look(tree);
                Runnable mine=() -> decide(address,name,l,true,null), theirs=() -> decide(address,name,l,false,null);
                if (l.what==SaveFolder.Next.PUSH || l.what==SaveFolder.Next.SAME) mine.run();
                else ask("There are saves in this folder",l,mine,theirs,"Back",() -> letGo(uri));
            } catch (IOException | RuntimeException e) { tell("This folder does not work",SaveFolder.words(e)); }
        });
    }
    /** A test build: the folder, or one around it, is the other app's (SaveGuard). Only reads. */
    private boolean theirs(Uri uri) throws IOException {
        File dir=MtActivity.folderOf(uri);
        if (dir!=null && SaveGuard.theirs(dir) || SaveGuard.theirs(DocumentsContract.getTreeDocumentId(uri))) return true;
        List<SaveTree.Item> in=new SaveSafTree(activity.getContentResolver(),uri).list("");
        if (in==null) throw new SaveStore.Unusable("The folder does not answer");
        List<String> names=new ArrayList<>();
        for (SaveTree.Item i:in) names.add(i.name);
        return SaveGuard.theirs(names);
    }
    /** A test build: the file made for an export is an older one the player chose to replace, or lies in the other app's folder. */
    private String exportRefused(Uri uri) {
        String id=DocumentsContract.getDocumentId(uri), name=null; long size=-1;
        try (android.database.Cursor c=activity.getContentResolver().query(uri,new String[]{DocumentsContract.Document.COLUMN_DISPLAY_NAME,DocumentsContract.Document.COLUMN_SIZE},null,null,null)) {
            if (c!=null && c.moveToFirst()) { name=c.getString(0); size=c.isNull(1) ? 0 : c.getLong(1); }
        }
        if (name==null || size!=0 || name.startsWith(SaveGuard.THEIRS)) return "The test app does not write over a file. Choose a new name.";
        int cut=id.lastIndexOf('/'), colon=id.indexOf(':');
        File dir=cut<0 || colon<0 ? null : DocPath.volume(android.os.Environment.getExternalStorageDirectory(),id.substring(0,colon),cut<colon ? "" : id.substring(colon+1,cut));
        return dir!=null && SaveGuard.theirs(dir) || SaveGuard.theirs(cut<0 ? id : id.substring(0,cut)) ? SaveGuard.WHY : null;
    }
    /** A folder that was picked and then not taken: the app needs no lasting access to it. */
    private void letGo(Uri uri) {
        String a=uri.toString();
        if (a.equals(own()) || a.equals(prefs.getString(BACKUPS,null)) || java.util.Arrays.asList(prefs.getString(BEFORE,"").split("\n")).contains(a)) return;
        try { activity.getContentResolver().releasePersistableUriPermission(uri,Intent.FLAG_GRANT_READ_URI_PERMISSION|Intent.FLAG_GRANT_WRITE_URI_PERMISSION); }
        catch (SecurityException ignored) {} // it was reached by its path
    }
    /** Which saves count, with both dates; or neither (`no`). */
    private void ask(String title,SaveFolder.Start l,Runnable mine,Runnable theirs,String no,Runnable neither) {
        boolean whole=!l.there.unfinished();
        String text="In the app: "+(l.here==0 ? "no saves" : "last saved "+when(l.here))+"\nIn the folder: "
            +(!whole ? "not complete, another app may still be copying" : l.saved==0 ? "no saves" : "last saved "+when(l.saved))
            +"\n\nWhich ones do you want to use? The others are kept as a backup."
            +(host.gameRunning() && whole ? "\n\nTo use the folder's saves the game is closed: anything you have not saved is lost." : "");
        main.post(() -> {
            if (gone()) return;
            AlertDialog.Builder b=new AlertDialog.Builder(activity).setTitle(title).setMessage(text).setCancelable(false)
                .setNegativeButton(no,(d,w) -> neither.run());
            if (l.here!=0) b.setNeutralButton("The app's",(d,w) -> mine.run());
            if (whole && l.saved!=0) b.setPositiveButton("The folder's",(d,w) -> theirs.run());
            Dress.show(b.create());
        });
    }
    /** Carries the answer out. A folder is the save folder only once that has worked. `then`: goes on with a start (UI thread). */
    private void decide(String address,String name,SaveFolder.Start l,boolean mine,Consumer<Boolean> then) {
        Runnable work=() -> thread.execute(() -> {
            String was=own();
            boolean ok=false;
            try {
                if (!address.equals(was)) folder.use(address);
                SaveTree tree=tree(address);
                if (mine) folder.mine(tree,l.there); else folder.theirs(tree,l.there);
                if (!address.equals(was)) {
                    SharedPreferences.Editor e=prefs.edit().putString(OWN,address).putString(OWN_NAME,name==null || name.isEmpty() ? "Your folder" : name);
                    if (!was.isEmpty()) e.putString(BEFORE,before(was));
                    e.commit();
                    keeper.folderChanged();
                }
                ok=true;
                toast(mine ? "Your saves are in the save folder." : "The game uses the saves from your folder.");
            } catch (IOException | RuntimeException e) {
                if (!address.equals(was)) folder.use(was);
                tell("Nothing was changed",SaveFolder.words(e));
            } finally {
                boolean done=ok;
                main.post(() -> { if (!mine) host.replacing(false); if (then!=null) then.accept(done); });
            }
            look(0);
        });
        if (mine) { work.run(); return; }
        host.replacing(true);
        if (host.gameRunning()) host.stopGame(work); else work.run();
    }
    private void stopUsing() {
        Dress.show(new AlertDialog.Builder(activity).setTitle("Stop using this folder?")
            .setMessage("The saves in \""+prefs.getString(OWN_NAME,"")+"\" stay there but are no longer updated. The game goes on with the saves in the app.")
            .setNegativeButton("Back",null).setPositiveButton("Stop using it",(d,w) -> thread.execute(() -> {
                prefs.edit().putString(BEFORE,before(own())).remove(OWN).remove(OWN_NAME).commit();
                folder.forget(); keeper.folderChanged(); look(0);
            })).create());
    }
    /** From the menu, when the two sides differ. */
    private void between() {
        thread.execute(() -> {
            try {
                String address=own();
                if (address.isEmpty()) return;
                SaveFolder.Start l=folder.look(tree(address));
                String name=prefs.getString(OWN_NAME,"");
                if (l.what==SaveFolder.Next.PUSH || l.what==SaveFolder.Next.SAME) decide(address,name,l,true,null);
                else ask("Which saves?",l,() -> decide(address,name,l,true,null),() -> decide(address,name,l,false,null),"Back",() -> {});
            } catch (IOException | RuntimeException e) { tell("Save folder",SaveFolder.words(e)); }
        });
    }

    /** Before every start of the game: newer saves in the save folder are taken, a difference is asked about. Then `go`, or
     *  `stay` when the player wants neither. A folder that cannot be reached does not hold the game up. Any thread. */
    void beforeStart(Runnable go,Runnable stay) {
        if (own().isEmpty()) { go.run(); return; }
        thread.execute(() -> {
            try {
                String address=own(), name=prefs.getString(OWN_NAME,"");
                SaveFolder.Start s=folder.start(tree(address));
                Consumer<Boolean> then=ok -> { if (ok) go.run(); else stay.run(); };
                if (s.what==SaveFolder.Next.ASK) {
                    ask("Which saves?",s,() -> decide(address,name,s,true,then),() -> decide(address,name,s,false,then),"Not now",stay);
                    return;
                }
                if (s.what==SaveFolder.Next.UNFINISHED) {
                    main.post(() -> { if (!gone()) Dress.show(new AlertDialog.Builder(activity).setTitle("Save folder not ready")
                        .setMessage("The saves in your save folder are not complete. Another app may still be copying them.\n\nIf you play now, the game uses the saves in the app, and you choose later which ones to keep.")
                        .setCancelable(false).setNegativeButton("Try again",(d,w) -> beforeStart(go,stay)).setPositiveButton("Play now",(d,w) -> go.run()).create()); });
                    return;
                }
                if (s.what==SaveFolder.Next.PULL) toast("The game uses the newer saves from your save folder.");
            } catch (IOException | RuntimeException e) {
                android.util.Log.w(Title.TAG,"save folder: "+e);
                folder.failed(e instanceof IOException ? (IOException)e : (RuntimeException)e);
                toastFolder();
            }
            changed();
            go.run();
        });
    }
    private void toastFolder() { toldFolder=folder.failure()+" Your saves are safe in the app."; toast(toldFolder); }

    // ---------------------------------------------------------------- what the player sees

    private static String when(long t) { return DateFormat.getDateTimeInstance(DateFormat.MEDIUM,DateFormat.SHORT).format(new Date(t)); }
    /** The menu's second line. */
    String summary() {
        if (keeper.failure()!=null) return "Backup failed "+when(keeper.failedWhen());
        if (folder.failure()!=null) return "Save folder not reached";
        if (folder.waits()!=null) return "Save folder differs";
        long at=keeper.lastBackup();
        return (at==0 ? "No backup yet" : "Last backup: "+when(at))+(keeper.automatic() ? "" : " (automatic backup off)");
    }
    private void toast(String s) { main.post(() -> Toast.makeText(activity,s,Toast.LENGTH_LONG).show()); }
    private boolean gone() { return activity.isFinishing() || activity.isDestroyed(); }
    private void tell(String title,String text) {
        main.post(() -> { if (!gone()) Dress.show(new AlertDialog.Builder(activity).setTitle(title).setMessage(text).setPositiveButton("Close",null).create()); });
    }

    MtPage page(String sub,Consumer<String> open,Runnable back) {
        SavesPage.View v=new SavesPage.View();
        v.folder=own().isEmpty() ? null : prefs.getString(OWN_NAME,"Your folder");
        v.backups=backupsName(); v.ownBackups=prefs.getString(BACKUPS,null)!=null;
        v.lastBackup=keeper.lastBackup()==0 ? null : when(keeper.lastBackup()); v.lastPut=folder.lastPut()==0 ? null : when(folder.lastPut());
        v.backupFailure=keeper.failure(); v.folderFailure=folder.failure();
        v.unfinished=folder.waits()==SaveFolder.Next.UNFINISHED; v.differs=folder.waits()!=null && !v.unfinished;
        v.automatic=keeper.automatic();
        return SavesPage.page(sub,v,open,this::act,back);
    }
    private void act(String what) {
        switch (what) {
            case SavesPage.CHOOSE: start(FOLDER,new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)); break;
            case SavesPage.CHOOSE_BETWEEN: between(); break;
            case SavesPage.STOP: stopUsing(); break;
            case SavesPage.BESIDE:
                thread.execute(() -> {
                    prefs.edit().putString(BEFORE,before(prefs.getString(BACKUPS,""))).remove(BACKUPS).commit();
                    keeper.folderChanged(); look(0);
                });
                break;
            case SavesPage.BACK_UP:
                thread.execute(() -> {
                    String problem=hasFolder() ? keeper.backupNow() : "Choose a save folder first.";
                    toast(problem==null ? "Saves backed up." : problem);
                    if (!own().isEmpty()) folder(0);
                    changed();
                });
                break;
            case SavesPage.RESTORE: pickBackup(); break;
            case SavesPage.AUTOMATIC: thread.execute(() -> { keeper.setAutomatic(!keeper.automatic()); main.post(host::changed); }); break;
            case SavesPage.EXPORT:
                start(EXPORT,new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/zip")
                    .putExtra(Intent.EXTRA_TITLE,(UpdateSource.BESIDE ? SaveGuard.OURS : SaveGuard.THEIRS)+new java.text.SimpleDateFormat("yyyyMMdd-HHmm",java.util.Locale.ROOT).format(new Date())+".zip"));
                break;
            case SavesPage.IMPORT:
                Dress.show(new AlertDialog.Builder(activity).setTitle("Import saves")
                    .setMessage("From a file this app exported or backed up, or from a folder with saves?")
                    .setNegativeButton("Back",null)
                    .setNeutralButton("A folder…",(d,w) -> start(IMPORT_FOLDER,new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)))
                    .setPositiveButton("A file…",(d,w) -> start(IMPORT,new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"))).create());
                break;
            default: break;
        }
    }
    /** Before the app is replaced by a newer one: null when the saves are backed up (or there are none), else why not. UI thread. */
    void backUpFirst(Consumer<String> then) {
        thread.execute(() -> {
            String problem=null;
            try { if (keeper.current().hasSlots()) problem=hasFolder() ? keeper.backupNow() : "There is no folder for backups."; }
            catch (IOException | RuntimeException e) { problem=SaveKeeper.words(e); }
            String p=problem;
            changed();
            main.post(() -> { if (!gone()) then.accept(p); });
        });
    }
    private void start(int request,Intent intent) {
        try { activity.startActivityForResult(intent,request); }
        catch (RuntimeException e) { toast("This phone has no file chooser for that."); }
    }

    private void pickBackup() {
        thread.execute(() -> {
            try {
                List<SaveKeeper.Backup> all=keeper.backups();
                if (all.isEmpty()) { tell("Restore","There are no backups yet."); return; }
                String[] names=new String[all.size()];
                for (int i=0;i<names.length;++i) names[i]=when(all.get(i).when().getTime())+(all.get(i).safety ? "  (replaced saves)" : "");
                main.post(() -> { if (!gone()) Dress.show(new AlertDialog.Builder(activity).setTitle("Restore which backup?")
                    .setItems(names,(d,i) -> stage(() -> keeper.stage(all.get(i)))).setNegativeButton("Cancel",null).create()); });
            } catch (IOException | RuntimeException e) { tell("Restore",SaveKeeper.words(e)); }
        });
    }

    private interface Source { SaveKeeper.Staged stage() throws IOException; }
    /** Unpacks and checks, asks, and only then replaces. */
    private void stage(Source source) {
        thread.execute(() -> {
            try {
                SaveKeeper.Staged s=source.stage();
                SaveArchive.Contents now=keeper.current();
                String text="The saves to restore were made "+when(s.contents.saved())+".";
                if (keeper.currentIsNewer(s)) text+="\n\nYOUR SAVES ON THIS PHONE ARE NEWER ("+when(now.saved())+"). Restoring loses what you played since "
                    +when(s.contents.saved())+".";
                else if (now.hasSlots()) text+="\n\nThey replace the saves on this phone ("+when(now.saved())+").";
                if (!now.files.isEmpty()) text+="\n\nThe present saves are backed up first.";
                if (host.gameRunning()) text+="\n\nThe game will be closed. Unsaved progress is lost.";
                String message=text;
                main.post(() -> { if (!gone()) Dress.show(new AlertDialog.Builder(activity).setTitle("Replace your saves?").setMessage(message).setCancelable(false)
                    .setNegativeButton("Keep my saves",(d,w) -> thread.execute(keeper::cancel))
                    .setPositiveButton("Restore",(d,w) -> replace(s)).create()); });
            } catch (IOException | RuntimeException e) { tell("Restore",SaveKeeper.words(e)); }
        });
    }
    private void replace(SaveKeeper.Staged s) {
        host.replacing(true);
        Runnable apply=() -> thread.execute(() -> {
            try { keeper.apply(s); tell("Saves restored","Start the game to continue from them."); }
            catch (IOException | RuntimeException e) { tell("Restore","Nothing was changed. "+SaveKeeper.words(e)); }
            finally { main.post(() -> host.replacing(false)); look(0); }
        });
        if (host.gameRunning()) host.stopGame(apply); else apply.run();
    }

    /** A save of the game is on the phone. */
    boolean hasSave() {
        try { return keeper.current().hasSlots(); }
        catch (IOException | RuntimeException e) { android.util.Log.w(Title.TAG,"saves: "+e); return false; }
    }

    /** A new install finds the backups of the one before: offered once, while there is no save on the phone. */
    void offerRestore() {
        if (offered || !hasFolder() || host.gameRunning()) return;
        offered=true;
        thread.execute(() -> {
            try {
                if (keeper.current().hasSlots() || keeper.lastBackup()!=0) return;
                List<SaveKeeper.Backup> all=keeper.backups();
                if (all.isEmpty()) return;
                SaveKeeper.Backup b=all.get(0);
                main.post(() -> { if (!gone() && !host.gameRunning()) Dress.show(new AlertDialog.Builder(activity).setTitle("Saves found")
                    .setMessage("A backup of your saves from "+when(b.when().getTime())+" was found. Restore it?")
                    .setNegativeButton("Not now",null).setPositiveButton("Restore",(d,w) -> stage(() -> keeper.stage(b))).create()); });
            } catch (IOException | RuntimeException e) { android.util.Log.w(Title.TAG,"save backups: "+e); }
        });
    }

    /** True when the request was one of this screen's. */
    boolean result(int request,int result,Intent data) {
        if (request<FOLDER || request>IMPORT_FOLDER) return false;
        Uri uri=result==Activity.RESULT_OK && data!=null ? data.getData() : null;
        if (uri==null) return true;
        if (request==FOLDER) picked(uri);
        else if (request==EXPORT) thread.execute(() -> {
            if (UpdateSource.BESIDE) {
                String no;
                try { no=exportRefused(uri); } catch (RuntimeException e) { no="That place does not answer."; }
                if (no!=null) { tell("Export","The saves were not exported. "+no); return; } // nothing is deleted there either
            }
            try (OutputStream out=activity.getContentResolver().openOutputStream(uri,"w")) {
                if (out==null) throw new IOException("Cannot write that file");
                keeper.export(out);
                out.flush();
            } catch (IOException | RuntimeException e) {
                try { DocumentsContract.deleteDocument(activity.getContentResolver(),uri); } catch (Exception ignored) {}
                tell("Export","The saves were not exported. "+SaveKeeper.words(e));
                return;
            }
            toast("Saves exported.");
        });
        else if (request==IMPORT) stage(() -> {
            InputStream in=activity.getContentResolver().openInputStream(uri);
            if (in==null) throw new IOException("Cannot read that file");
            return keeper.stage(in);
        });
        else {
            File dir=MtActivity.folderOf(uri);
            if (dir==null) toast("That folder cannot be read as files."); else stage(() -> keeper.stageFolder(dir));
        }
        return true;
    }
}
