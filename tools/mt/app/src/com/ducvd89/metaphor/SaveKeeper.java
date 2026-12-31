// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.UUID;
import java.util.function.LongSupplier;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Keeps the saves outside the app's storage (they go away with the app): a backup into the player's folder after each
 *  save, and putting one back. A backup is written beside its name and renamed, read back first; only the last KEEP of
 *  one "line" of play are kept. A new install starts its own line, so it never pushes out the backups of the one before.
 *  A test build beside the other app (`beside`) names its backups differently, reads the other's, and touches only its own
 *  (SaveGuard).
 *  Use from one thread at a time. No Android classes (tests/mt/saves). */
final class SaveKeeper {
    static final int KEEP=10, KEEP_SAFETY=3, KEEP_LOCAL=2;
    /** The save folder has to be still this long before it is copied; a failed backup is tried again after RETRY. */
    static final long QUIET=4000, RETRY=60000;
    private static final Pattern NAME=Pattern.compile(Title.NAME+"(-Test)?-saves-(\\d{8}-\\d{6})(?:\\.(\\d+))?-(auto|safety)-([0-9a-f]{8})\\.zip");
    private static final String PART=".part";

    interface Place {
        SaveStore open() throws IOException;
        /** Folders backups went to before; they are only read. */
        default List<SaveStore> before() { return Collections.emptyList(); }
    }
    /** Puts save files together in an empty folder. */
    interface Fill { void into(File dir) throws IOException; }

    static final class Backup implements Comparable<Backup> {
        final String name, stamp, line; final boolean safety, test; final int n;
        private final SaveStore in;
        private Backup(Matcher m,SaveStore in) {
            this.in=in; name=m.group(); test=m.group(1)!=null; stamp=m.group(2); n=m.group(3)==null ? 1 : Integer.parseInt(m.group(3)); safety="safety".equals(m.group(4)); line=m.group(5);
        }
        /** Newest first. */
        @Override public int compareTo(Backup o) { int c=o.stamp.compareTo(stamp); return c!=0 ? c : o.n-n; }
        Date when() {
            try { return new SimpleDateFormat("yyyyMMdd-HHmmss",Locale.ROOT).parse(stamp); }
            catch (java.text.ParseException e) { return new Date(0); }
        }
    }
    /** A backup unpacked beside the save folder, waiting for the player's yes. */
    static final class Staged {
        final SaveArchive.Contents contents; final String line;
        private Staged(SaveArchive.Contents contents,String line) { this.contents=contents; this.line=line; }
    }

    private final File saves, restoring, ready, stateFile;
    private final Place place;
    private final LongSupplier clock;
    private final boolean beside;
    private final String prefix;
    private final java.util.Properties state=new java.util.Properties();
    private String seen, handled;
    private long changedAt, failedAt;
    /** For tests: called between the steps of a restore. */
    Runnable betweenSteps=() -> {};

    SaveKeeper(File saves,File stateFile,Place place,LongSupplier clock) { this(saves,stateFile,place,clock,false); }
    SaveKeeper(File saves,File stateFile,Place place,LongSupplier clock,boolean beside) {
        this.saves=saves; this.stateFile=stateFile; this.place=place; this.clock=clock;
        this.beside=beside; prefix=beside ? SaveGuard.OURS : SaveGuard.THEIRS;
        File parent=saves.getAbsoluteFile().getParentFile();
        restoring=new File(parent,saves.getName()+".restoring"); ready=new File(parent,saves.getName()+".ready");
        try {
            String text=SafeWrite.readText(stateFile);
            if (text!=null) state.load(new java.io.StringReader(text));
        } catch (IOException | IllegalArgumentException ignored) {} // the worst that follows is one more backup
    }

    private void keep() {
        try {
            java.io.StringWriter w=new java.io.StringWriter();
            state.store(w,null);
            SafeWrite.write(stateFile,w.toString());
        } catch (IOException ignored) {} // a full phone: kept in memory for this run
    }
    private long number(String key) {
        try { return Long.parseLong(state.getProperty(key,"0")); } catch (NumberFormatException e) { return 0; }
    }
    long lastBackup() { return number("backup.at"); }
    /** Why the last backup failed, or null when none failed since the last good one. */
    String failure() { return state.getProperty("failure"); }
    long failedWhen() { return number("failure.at"); }
    boolean automatic() { return !"off".equals(state.getProperty("automatic")); }
    void setAutomatic(boolean on) { state.setProperty("automatic",on ? "on" : "off"); keep(); handled=null; }
    /** After the folder was changed: the next look backs up into it. */
    void folderChanged() { handled=null; failedAt=0; state.remove("failure"); state.remove("backup.at"); keep(); }
    private String line() {
        String l=state.getProperty("line");
        if (l==null || !l.matches("[0-9a-f]{8}")) { l=UUID.randomUUID().toString().substring(0,8); state.setProperty("line",l); keep(); }
        return l;
    }

    // ---------------------------------------------------------------- backup

    /** `span` is over since then, also when the clock was set back meanwhile. */
    static boolean passed(long now,long since,long span) { return now<since || now-since>=span; }

    /** Name, size and time of every save file; "" for none, null while a save is being written. */
    String signature() throws IOException { return writing(saves) ? null : files(saves); }
    private static String files(File dir) throws IOException {
        StringBuilder s=new StringBuilder();
        for (String p:SaveArchive.list(dir)) { File f=new File(dir,p); s.append(p).append(' ').append(f.length()).append(' ').append(f.lastModified()).append('\n'); }
        return s.toString();
    }
    /** A temporary written to lately; an old one was left by a kill and does not count. */
    private boolean writing(File dir) {
        File[] all=dir.listFiles();
        if (all!=null) for (File f:all)
            if (f.isDirectory() ? writing(f) : f.getName().endsWith(SaveArchive.TEMPORARY) && Math.abs(clock.getAsLong()-f.lastModified())<QUIET*5) return true;
        return false;
    }

    /** Called every few seconds: backs up when the saves changed and have been still for `quiet`. True when it tried. */
    boolean poll(long quiet) {
        if (!automatic()) return false;
        long now=clock.getAsLong();
        try {
            String f=signature();
            if (f==null) { seen=null; return false; }
            if (!f.equals(seen)) { seen=f; changedAt=now; failedAt=0; }
            if (f.isEmpty() || f.equals(handled) || !passed(now,changedAt,quiet) || failedAt!=0 && !passed(now,failedAt,RETRY)) return false;
            backup(saves,false,false);
        } catch (IOException | RuntimeException e) { failed(e); }
        return true;
    }

    /** The player's "back up now": the failure text, or null. */
    String backupNow() {
        try {
            if (SaveArchive.list(saves).isEmpty()) return "There are no saves yet.";
            return backup(saves,true,false) ? null : "The game is saving right now. Try again in a moment.";
        } catch (IOException | RuntimeException e) { failed(e); return failure(); }
    }

    private void failed(Exception e) {
        failedAt=clock.getAsLong();
        state.setProperty("failure",words(e)); state.setProperty("failure.at",String.valueOf(failedAt)); keep();
    }
    /** For the player. */
    static String words(Throwable e) {
        String m=String.valueOf(e.getMessage());
        if (e instanceof SaveArchive.Bad) return m;
        if (m.contains("ENOSPC") || m.contains("No space")) return "The storage is full.";
        if (e instanceof SaveStore.Unusable || e instanceof SecurityException || m.contains("EACCES") || m.contains("EPERM") || m.contains("EROFS")
                || e instanceof java.nio.file.AccessDeniedException)
            return "The app can no longer use the backup folder. Choose the folder again, or put the memory card back.";
        return "The files could not be copied ("+m+").";
    }

    /** False when the game was writing: nothing was done. A safety copy is made with the game stopped, whatever it left. */
    private boolean backup(File from,boolean always,boolean safety) throws IOException {
        SaveStore store=place.open();
        List<String> names=store.names();
        if (beside) SaveGuard.check(names); // before anything is made, renamed or deleted there
        // Parts left by a kill in the middle of a backup.
        for (String n:names) if (n.startsWith(prefix) && n.endsWith(PART)) store.delete(n);
        String before=safety ? files(from) : signature();
        if (before==null) return false;
        if (!always) {
            SaveArchive.Contents now=SaveArchive.write(from,new OutputStream() {
                @Override public void write(int b) {}
                @Override public void write(byte[] b,int o,int n) {}
            });
            if (now.hash().equals(state.getProperty("backup.hash")) && names.contains(state.getProperty("backup.name"))) {
                handled=before; state.remove("failure"); keep(); return true;
            }
        }
        String stamp=new SimpleDateFormat("yyyyMMdd-HHmmss",Locale.ROOT).format(new Date(clock.getAsLong()));
        String kind="-"+(safety ? "safety" : "auto")+"-"+line()+".zip", name=prefix+stamp+kind;
        for (int n=2;names.contains(name);++n) name=prefix+stamp+"."+n+kind;
        String part=name+PART;
        SaveArchive.Contents written;
        boolean done=false;
        try {
            try (OutputStream out=store.create(part)) { written=SaveArchive.write(from,out); }
            SaveArchive.Contents back=SaveArchive.read(store.open(part),null);
            if (!back.hash().equals(written.hash())) throw new IOException("the copy does not match the saves");
            if (!before.equals(files(from))) return false; // the game saved meanwhile: the next look takes it
            store.rename(part,name);
            done=true;
        } finally {
            if (!done) try { store.delete(part); } catch (IOException | RuntimeException ignored) {}
        }
        if (!safety) {
            handled=before; failedAt=0;
            state.setProperty("backup.at",String.valueOf(clock.getAsLong())); state.setProperty("backup.name",name);
            state.setProperty("backup.hash",written.hash()); state.remove("failure"); keep();
        }
        prune(store,safety,name);
        return true;
    }
    /** `fresh`, just written, stays even when the clock was set back and it does not sort as the newest. */
    private void prune(SaveStore store,boolean safety,String fresh) {
        try {
            int kept=1;
            for (Backup b:sorted(store,store.names()))
                if (b.test==beside && b.safety==safety && b.line.equals(line()) && !b.name.equals(fresh) && ++kept>(safety ? KEEP_SAFETY : KEEP)) store.delete(b.name);
        } catch (IOException | RuntimeException ignored) {} // the new backup is in place; the old ones go another time
    }
    private List<Backup> sorted(SaveStore in,List<String> names) {
        List<Backup> out=new ArrayList<>();
        for (String n:names) { Matcher m=NAME.matcher(n); if (m.matches() && (beside || m.group(1)==null)) out.add(new Backup(m,in)); }
        Collections.sort(out);
        return out;
    }
    /** Those in the folder in use and in the ones used before, newest first. Fails only when there is none and the folder
     *  in use cannot be read. */
    List<Backup> backups() throws IOException {
        List<Backup> out=new ArrayList<>();
        IOException problem=null;
        try { SaveStore s=place.open(); out.addAll(sorted(s,s.names())); } catch (IOException e) { problem=e; }
        for (SaveStore s:place.before()) try {
            for (Backup b:sorted(s,s.names())) { boolean has=false; for (Backup o:out) has|=o.name.equals(b.name); if (!has) out.add(b); }
        } catch (IOException | RuntimeException ignored) {} // an old folder that is gone
        if (out.isEmpty() && problem!=null) throw problem;
        Collections.sort(out);
        return out;
    }
    /** An export to a file the player made. */
    void export(OutputStream out) throws IOException {
        if (SaveArchive.list(saves).isEmpty()) throw new SaveArchive.Bad("There are no saves yet.");
        SaveArchive.write(saves,out);
    }

    // ---------------------------------------------------------------- restore

    /** What is on the phone now. */
    SaveArchive.Contents current() throws IOException { return contents(saves); }
    private static SaveArchive.Contents contents(File dir) throws IOException {
        SaveArchive.Contents c=new SaveArchive.Contents();
        for (String p:SaveArchive.list(dir)) { File f=new File(dir,p); c.files.add(new SaveArchive.Entry(p,f.length(),f.lastModified(),0)); }
        return c;
    }
    /** True when the phone holds a save made after the newest one in the staged backup: replacing it loses progress. */
    boolean currentIsNewer(Staged s) throws IOException {
        SaveArchive.Contents now=current();
        return now.hasSlots() && now.saved()>s.contents.saved()+2000;
    }
    Staged stage(Backup b) throws IOException { return stage(b.in.open(b.name),b.test==beside ? b.line : null); } // another app's line stays its own
    Staged stage(InputStream zip) throws IOException { return stage(zip,null); }
    private Staged stage(InputStream zip,String line) throws IOException {
        cancel();
        try (InputStream in=zip) { return new Staged(SaveArchive.read(in,restoring),line); }
        catch (IOException | RuntimeException e) { cancel(); throw e; }
    }
    /** A saves folder (an older backup of the app, or one holding "savedata"). */
    Staged stageFolder(File picked) throws IOException {
        cancel();
        File from=SaveBackup.find(picked);
        List<String> paths=from==null ? new ArrayList<>() : SaveArchive.list(from);
        if (paths.isEmpty()) throw new SaveArchive.Bad("That folder holds no saves of this game.");
        return stage(into -> {
            for (String p:paths) {
                File to=new File(into,p);
                if (!to.getParentFile().isDirectory() && !to.getParentFile().mkdirs()) throw new IOException("Cannot make a folder for the saves");
                SaveBackup.copyTree(new File(from,p),to);
            }
        });
    }
    Staged stage(Fill fill) throws IOException {
        cancel();
        try {
            if (!restoring.mkdirs()) throw new IOException("Cannot make a folder for the saves");
            fill.into(restoring);
            return new Staged(contents(restoring),null);
        } catch (IOException | RuntimeException e) { cancel(); throw e; }
    }
    /** Saves of the player's own folder that are about to be replaced: kept in the app's storage (the last KEEP_LOCAL), and
     *  as a marked backup where that works. Fails when they could not be kept in the app. */
    void keepOther(Fill fill) throws IOException {
        File parent=saves.getAbsoluteFile().getParentFile(), part=new File(parent,saves.getName()+".keeping");
        String aside=saves.getName()+".from-folder-";
        SaveBackup.deleteTree(part);
        File kept=new File(parent,aside+clock.getAsLong());
        try {
            if (!part.mkdirs()) throw new IOException("Cannot make a folder for the saves");
            fill.into(part);
            SaveBackup.deleteTree(kept);
            if (!part.renameTo(kept)) throw new IOException("Cannot keep the saves of the folder");
        } catch (IOException | RuntimeException e) { SaveBackup.deleteTree(part); throw e; }
        thin(aside,kept.getName());
        try { backup(kept,true,true); } catch (IOException | RuntimeException ignored) {} // the copy in the app stays
    }
    void cancel() { SaveBackup.deleteTree(restoring); }

    /** Puts the staged saves in place of the current ones; the game must not be running. The current ones are first
     *  backed up, and stay in the app's storage too. */
    void apply(Staged s) throws IOException {
        if (!SaveArchive.list(saves).isEmpty()) {
            try { backup(saves,true,true); }
            catch (IOException | RuntimeException ignored) {} // full or no folder: the copy in the app's storage stays
        }
        SaveBackup.deleteTree(ready);
        if (!restoring.renameTo(ready)) throw new IOException("Cannot prepare the saves");
        betweenSteps.run();
        swap();
        if (s.line!=null) state.setProperty("line",s.line);
        state.remove("backup.hash"); keep();
        handled=null; seen=null;
    }
    private void swap() throws IOException {
        File parent=saves.getAbsoluteFile().getParentFile();
        String aside=saves.getName()+".before-restore-";
        File old=new File(parent,aside+clock.getAsLong());
        if (saves.exists() && !saves.renameTo(old)) { SaveBackup.deleteTree(ready); throw new IOException("Cannot move the current saves aside"); }
        betweenSteps.run();
        if (!ready.renameTo(saves)) { if (old.exists()) old.renameTo(saves); throw new IOException("Cannot put the saves in place"); }
        thin(aside,old.getName());
    }
    /** Only the last few of the copies in the app's storage are kept, `fresh` whatever the clock says. */
    private void thin(String aside,String fresh) {
        File parent=saves.getAbsoluteFile().getParentFile();
        String[] names=parent.list((d,n) -> n.startsWith(aside) && !n.equals(fresh));
        if (names==null) return;
        Arrays.sort(names,Collections.reverseOrder());
        for (int i=KEEP_LOCAL-1;i<names.length;++i) SaveBackup.deleteTree(new File(parent,names[i]));
    }
    /** At the app's start, before the game: finishes a restore the app was killed in. */
    void recover() {
        cancel();
        if (ready.isDirectory()) try { swap(); } catch (IOException e) { failed(e); }
    }

    /** Where backups go unless the player chose a folder: beside the game's files, in the folder they chose for them. */
    static File defaultFolder(File chosen,File game) {
        File at=chosen;
        if (at==null || !at.isDirectory()) {
            at=game;
            while (at!=null && (at.getName().equals(Title.TITLES[0]) || at.getName().equals("game") || at.getName().equals("Metaphor unpacked") || at.getName().equals("Metaphor Test unpacked"))) at=at.getParentFile();
        }
        return at==null ? null : new File(at,Title.NAME+" saves");
    }
}
