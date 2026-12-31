// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.function.LongSupplier;

/** The player's own folder with the same saves as the app, as plain files under "savedata". The game always saves in the
 *  app; what it saved is then put into the folder, and at a start what changed there is taken. The rules are those of the
 *  owner's P3R port (saves/folder.rs), with one thing more: a list of the files with their checksums, written last. A set
 *  that does not match its list is a copy under way and is never taken. What was last the same on both sides is kept in the
 *  app, by content; times never decide that something may be replaced, only that it may not without asking.
 *  Use from SaveKeeper's thread. No Android classes (tests/mt/saves/FolderTest). */
final class SaveFolder {
    static final String TOP="savedata", LIST="files.txt";
    private static final String HEAD="metaphor-save-folder 1", STATE_HEAD="metaphor-save-folder-state 1", NEW=".metaphor-new";

    static final class Save {
        final String sha; final long size, time;
        Save(String sha,long size,long time) { this.sha=sha; this.size=size; this.time=time; }
        boolean same(Save o) { return o!=null && size==o.size && sha.equals(o.sha); }
    }
    /** Files by their path under "savedata". */
    static final class Saves extends TreeMap<String,Save> {
        boolean same(Saves o) {
            if (o==null || !keySet().equals(o.keySet())) return false;
            for (Map.Entry<String,Save> e:entrySet()) if (!e.getValue().same(o.get(e.getKey()))) return false;
            return true;
        }
        private SaveArchive.Contents contents() {
            SaveArchive.Contents c=new SaveArchive.Contents();
            for (Map.Entry<String,Save> e:entrySet()) c.files.add(new SaveArchive.Entry(e.getKey(),e.getValue().size,e.getValue().time,0));
            return c;
        }
        boolean hasSlots() { return contents().hasSlots(); }
        long saved() { return contents().saved(); }
    }

    /** What is in the folder. */
    static final class There {
        /** Every save file found; and what the list names, null without a readable list. */
        final Saves all=new Saves(); Saves listed;
        boolean list;                   // there is a list, readable or not
        final Map<String,long[]> stamps=new HashMap<>();
        boolean complete() {
            if (listed==null) return false;
            for (Map.Entry<String,Save> e:listed.entrySet()) if (!e.getValue().same(all.get(e.getKey()))) return false;
            return true;
        }
        /** The saves one would take: files the list does not name (a sync app's doubles) are not among them. */
        Saves saves() { return complete() ? listed : all; }
        boolean unfinished() { return list && !complete(); }
        boolean empty() { return all.isEmpty() && !list; }
        private boolean same(There o) { return all.same(o.all) && list==o.list && (listed==null ? o.listed==null : listed.same(o.listed)); }
    }

    enum Next { SAME, PUSH, PULL, ASK, UNFINISHED }

    /** The folder's saves are not the ones the player was asked about. */
    static final class Changed extends IOException { Changed() { super("The folder changed meanwhile. Try again."); } }
    /** The next look takes it. */
    private static final class Saving extends IOException { Saving() { super("The game is saving right now. Try again in a moment."); } }

    private final SaveKeeper keeper;
    private final boolean beside;
    private final String top;
    private final File saves, stateFile;
    private final LongSupplier clock;
    private String address="";
    /** In the folder when it was last the same as the app (null: never), and what was being put there when a stop came. */
    private Saves agreed, pushing;
    private Map<String,long[]> stamps=new HashMap<>();
    private String seen, handled;
    private long changedAt, failedAt;
    private volatile long putAt;    // these three are read by the menu's thread
    private volatile Next waits;
    private volatile String failure;

    SaveFolder(SaveKeeper keeper,File saves,File stateFile,LongSupplier clock) { this(keeper,saves,stateFile,clock,false); }
    /** `beside`: a test build, with a folder name of its own; it leaves a folder of the other app alone (SaveGuard). */
    SaveFolder(SaveKeeper keeper,File saves,File stateFile,LongSupplier clock,boolean beside) {
        this.beside=beside; top=beside ? SaveGuard.FOLDER : TOP;
        this.keeper=keeper; this.saves=saves; this.stateFile=stateFile; this.clock=clock;
    }

    /** The folder in use, by its address ("" for none): what is remembered of another one does not count. */
    void use(String address) {
        this.address=address; agreed=pushing=null; stamps=new HashMap<>(); seen=handled=null; failedAt=putAt=0; waits=null; failure=null;
        if (!address.isEmpty()) load();
    }
    void forget() { stateFile.delete(); use(""); }

    /** Why the last copy into the folder did not happen, or null. */
    String failure() { return failure; }
    /** PULL, ASK or UNFINISHED when the folder was changed by something else and nothing is put there; else null. */
    Next waits() { return waits; }
    long lastPut() { return putAt; }

    // ---------------------------------------------------------------- what is remembered

    private static String line(String path,Save s) { return s.time+"\t"+s.size+"\t"+s.sha+"\t"+path; }
    /** The lines after `from`, each "time size sha path" behind `skip` characters; null when one does not read. */
    private static boolean add(Saves to,String text) {
        String[] p=text.split("\t",4);
        try {
            if (p.length!=4 || !p[2].matches("[0-9a-f]{64}") || !SaveArchive.valid(p[3]) || to.containsKey(p[3])) return false;
            long size=Long.parseLong(p[1]);
            if (size<0) return false;
            to.put(p[3],new Save(p[2],size,Long.parseLong(p[0])));
            return true;
        } catch (NumberFormatException e) { return false; }
    }
    private void keep() throws IOException {
        StringBuilder s=new StringBuilder(STATE_HEAD).append('\n').append("folder\t").append(address).append('\n').append("put\t").append(putAt).append('\n');
        if (agreed!=null) {
            s.append("agreed\n");
            for (Map.Entry<String,Save> e:agreed.entrySet()) {
                s.append("a\t").append(line(e.getKey(),e.getValue())).append('\n');
                long[] t=stamps.get(e.getKey());
                if (t!=null) s.append("t\t").append(t[0]).append('\t').append(t[1]).append('\t').append(e.getKey()).append('\n');
            }
        }
        if (pushing!=null) {
            s.append("pushing\n");
            for (Map.Entry<String,Save> e:pushing.entrySet()) s.append("p\t").append(line(e.getKey(),e.getValue())).append('\n');
        }
        SafeWrite.write(stateFile,s.append("end\n").toString());
    }
    private void load() {
        try {
            String text=SafeWrite.readText(stateFile);
            if (text==null) return;
            String[] lines=text.split("\n");
            if (lines.length<3 || !lines[0].equals(STATE_HEAD) || !lines[1].equals("folder\t"+address) || !lines[lines.length-1].equals("end")) return;
            Saves a=null, p=null; Map<String,long[]> t=new HashMap<>(); long put=0;
            for (int i=2;i<lines.length-1;++i) {
                String l=lines[i];
                if (l.startsWith("put\t")) put=Long.parseLong(l.substring(4));
                else if (l.equals("agreed")) a=new Saves();
                else if (l.equals("pushing")) p=new Saves();
                else if (l.startsWith("a\t") && a!=null) { if (!add(a,l.substring(2))) return; }
                else if (l.startsWith("p\t") && p!=null) { if (!add(p,l.substring(2))) return; }
                else if (l.startsWith("t\t")) { String[] q=l.split("\t",4); t.put(q[3],new long[]{Long.parseLong(q[1]),Long.parseLong(q[2])}); }
            }
            agreed=a; pushing=p; stamps=t; putAt=put;
        } catch (IOException | RuntimeException ignored) {} // nothing remembered: a difference is then asked about
    }

    // ---------------------------------------------------------------- the two sides

    private static String sha(byte[] data) {
        try {
            StringBuilder s=new StringBuilder();
            for (byte b:MessageDigest.getInstance("SHA-256").digest(data)) s.append(Character.forDigit(b>>4&15,16)).append(Character.forDigit(b&15,16));
            return s.toString();
        } catch (NoSuchAlgorithmException e) { throw new IllegalStateException(e); }
    }
    private Saves here() throws IOException {
        Saves out=new Saves();
        for (String p:SaveArchive.list(saves)) {
            File f=new File(saves,p);
            long time=f.lastModified();
            byte[] data=Files.readAllBytes(f.toPath());
            out.put(p,new Save(sha(data),data.length,time));
        }
        return out;
    }

    /** Reads the folder. `quick`: a file whose size and time are those it had when both sides were the same is not read
     *  again; whatever is replaced or taken is read all the same. */
    private There scan(SaveTree tree,boolean quick) throws IOException {
        List<SaveTree.Item> root=tree.list("");
        if (root==null) throw new SaveStore.Unusable("The folder is gone");
        if (beside) { // every writing starts with a scan
            List<String> names=new java.util.ArrayList<>();
            for (SaveTree.Item i:root) names.add(i.name);
            SaveGuard.check(names);
        }
        There t=new There();
        scan(tree,"",quick,t);
        return t;
    }
    private void scan(SaveTree tree,String dir,boolean quick,There t) throws IOException {
        List<SaveTree.Item> items=tree.list(dir.isEmpty() ? top : top+"/"+dir);
        if (items==null) return;
        for (SaveTree.Item i:items) {
            String path=SaveTree.in(dir,i.name);
            if (i.folder) { scan(tree,path,quick,t); continue; }
            if (path.equals(LIST)) { t.list=true; t.listed=readList(tree.read(top+"/"+LIST)); continue; }
            if (i.name.startsWith(NEW) || i.name.endsWith(SaveArchive.TEMPORARY) || !SaveArchive.valid(path)) continue;
            long[] stamp=stamps.get(path);
            Save known=quick && agreed!=null && i.time>0 && stamp!=null && stamp[0]==i.size && stamp[1]==i.time ? agreed.get(path) : null;
            if (known==null || known.size!=i.size) {
                byte[] data=tree.read(top+"/"+path);
                known=new Save(sha(data),data.length,i.time);
            } else known=new Save(known.sha,known.size,i.time);
            t.all.put(path,known);
            t.stamps.put(path,new long[]{i.size,i.time});
        }
    }
    private static byte[] writeList(Saves files) {
        StringBuilder s=new StringBuilder(HEAD).append('\n');
        for (Map.Entry<String,Save> e:files.entrySet()) s.append(line(e.getKey(),e.getValue())).append('\n');
        return s.append("end\t").append(files.size()).append('\n').toString().getBytes(StandardCharsets.UTF_8);
    }
    /** Null when it is cut or damaged. */
    private static Saves readList(byte[] data) {
        String[] lines=new String(data,StandardCharsets.UTF_8).replace("\r","").split("\n");
        if (lines.length<2 || !lines[0].equals(HEAD) || !lines[lines.length-1].equals("end\t"+(lines.length-2))) return null;
        Saves out=new Saves();
        for (int i=1;i<lines.length-1;++i) if (!add(out,lines[i])) return null;
        return out;
    }

    /** True when the folder holds only what this app put there, a copy that was stopped included. */
    private boolean untouched(There t) {
        if (t.complete()) return t.listed.same(agreed) || t.listed.same(pushing);
        if (agreed==null || t.list && (t.listed==null || !t.listed.same(agreed) && !t.listed.same(pushing))) return false;
        if (pushing==null) return !t.list && t.all.same(agreed);
        for (Map.Entry<String,Save> e:t.all.entrySet()) {
            Save a=agreed.get(e.getKey()), p=pushing.get(e.getKey());
            if ((a!=null || p!=null) && !e.getValue().same(a) && !e.getValue().same(p)) return false;
        }
        for (Map.Entry<String,Save> e:agreed.entrySet()) if (!t.all.containsKey(e.getKey()) && e.getValue().same(pushing.get(e.getKey()))) return false;
        return true;
    }

    private static boolean same(Saves here,There t) { return t.complete() ? t.listed.same(here) : !t.list && t.all.same(here); }
    private Next next(Saves here,There t) {
        if (same(here,t)) return Next.SAME;
        if (t.empty()) return Next.PUSH;
        if (!here.hasSlots() && t.complete() && t.listed.hasSlots()) return Next.PULL;   // nothing to lose
        if (untouched(t)) {
            // A file the app is about to put there is there already, from somebody else: their list is still to come.
            for (Map.Entry<String,Save> e:t.all.entrySet()) {
                String p=e.getKey(); Save mine=here.get(p);
                if (mine!=null && !e.getValue().same(mine) && !(agreed!=null && agreed.containsKey(p)) && !(pushing!=null && pushing.containsKey(p))) return Next.UNFINISHED;
            }
            return Next.PUSH;
        }
        if (t.unfinished()) return Next.UNFINISHED;
        if (!t.complete() || !t.listed.hasSlots()) return Next.ASK;   // put there by hand: nothing says that it is whole
        // Only what is newer, and only over saves that the folder has had.
        return pushing==null && here.same(agreed) && t.listed.saved()>here.saved() ? Next.PULL : Next.ASK;
    }

    // ---------------------------------------------------------------- at a start, the game not running

    static final class Start {
        final Next what; final There there; final long here, saved;
        private Start(Next what,There there,Saves here) {
            this.what=what; this.there=there; this.here=here.hasSlots() ? here.saved() : 0; saved=there.saves().hasSlots() ? there.saves().saved() : 0;
        }
    }
    /** SAME or PUSH: nothing to do now. PULL: taken. ASK, UNFINISHED: the player decides. */
    Start start(SaveTree tree) throws IOException {
        Saves mine=here();
        There there=scan(tree,false);
        Start s=new Start(next(mine,there),there,mine);
        waits=null; failure=null;
        if (s.what==Next.SAME && there.complete()) agree(mine,there);
        else if (s.what==Next.PULL) take(tree,there);
        else if (s.what==Next.ASK || s.what==Next.UNFINISHED) waits=s.what;
        return s;
    }
    private void agree(Saves files,There there) throws IOException {
        agreed=files; pushing=null; stamps=there.stamps;
        keep();
    }

    /** What is in a folder the player picked. */
    Start look(SaveTree tree) throws IOException {
        List<SaveTree.Item> root=tree.list("");
        if (root!=null) for (SaveTree.Item i:root) if (i.folder && i.name.matches("[0-9]+")) {
            List<SaveTree.Item> in=tree.list(i.name);
            if (in!=null) for (SaveTree.Item t:in) if (t.name.equals(Title.TITLES[0]))
                throw new SaveArchive.Bad("This is the folder with the saves themselves. Choose the folder it is in.");
        }
        There there=scan(tree,false);
        Saves mine=here();
        return new Start(there.empty() ? Next.PUSH : same(mine,there) ? Next.SAME
            : there.unfinished() ? Next.UNFINISHED : Next.ASK,there,mine);
    }

    /** The app's saves count: they replace the folder's, which are kept first. */
    void mine(SaveTree tree,There asked) throws IOException {
        There now=scan(tree,false);
        if (!now.same(asked)) throw new Changed();
        String before=keeper.signature();
        if (before==null) throw new Saving();
        Saves mine=here();
        if (!mine.hasSlots()) {
            if (!now.empty()) throw new SaveArchive.Bad("There are no saves in the app yet.");
            agreed=null; pushing=null; keep(); waits=null; failure=null;  // the first save goes there
            return;
        }
        if (!now.all.isEmpty() && !now.all.same(mine)) keeper.keepOther(into -> copy(tree,now.all,into));
        put(tree,now,mine,true);
        handled=seen=before; waits=null; failure=null;
    }
    /** The folder's saves count: they replace the app's, which are kept first. The game must not be running. */
    void theirs(SaveTree tree,There asked) throws IOException {
        There now=scan(tree,false);
        if (!now.same(asked)) throw new Changed();
        if (now.unfinished()) throw new SaveArchive.Bad("The saves in the folder are not complete.");
        take(tree,now);
    }
    private void take(SaveTree tree,There there) throws IOException {
        Saves files=there.saves();
        if (!files.hasSlots()) throw new SaveArchive.Bad("There are no saves in the folder.");
        SaveKeeper.Staged s=keeper.stage(into -> copy(tree,files,into));
        try { if (!scan(tree,false).same(there)) throw new Changed(); }
        catch (IOException | RuntimeException e) { keeper.cancel(); throw e; }
        keeper.apply(s);
        waits=null; failure=null; seen=handled=null;
        agree(files,there);
    }
    /** The folder's files as they were seen, each checked, with their times. */
    private void copy(SaveTree tree,Saves files,File into) throws IOException {
        for (Map.Entry<String,Save> e:files.entrySet()) {
            byte[] data=tree.read(top+"/"+e.getKey());
            if (!sha(data).equals(e.getValue().sha)) throw new Changed();
            File to=new File(into,e.getKey());
            if (!to.getParentFile().isDirectory() && !to.getParentFile().mkdirs()) throw new IOException("Cannot make a folder for the saves");
            try (FileOutputStream out=new FileOutputStream(to)) { out.write(data); out.getFD().sync(); }
            to.setLastModified(e.getValue().time);
        }
    }

    // ---------------------------------------------------------------- after a save

    /** Called every few seconds: puts the saves into the folder when they changed and have been still for `quiet`. True when
     *  it tried. It only reads the app's saves. */
    boolean poll(SaveTree tree,long quiet) {
        long now=clock.getAsLong();
        try {
            String f=keeper.signature();
            if (f==null) { seen=null; return false; }
            if (!f.equals(seen)) { seen=f; changedAt=now; failedAt=0; }
            if (f.isEmpty() || f.equals(handled) || !SaveKeeper.passed(now,changedAt,quiet) || failedAt!=0 && !SaveKeeper.passed(now,failedAt,SaveKeeper.RETRY)) return false;
            Saves mine=here();
            if (!mine.hasSlots()) { handled=f; return false; }  // never an empty folder in place of saves
            There there=scan(tree,true);
            Next n=next(mine,there);
            if (n==Next.SAME && there.complete()) {
                if (pushing!=null || !mine.same(agreed)) agree(mine,there);
            } else if (n==Next.SAME || n==Next.PUSH) put(tree,there,mine,false);
            else {
                waits=n; failure=null;
                if (n==Next.UNFINISHED) failedAt=now; else handled=f;   // a copy under way may be whole in a minute
                return true;
            }
            waits=null; failure=null;
            if (f.equals(keeper.signature())) handled=f;
        } catch (Saving e) { seen=null; return false; }
        catch (Changed e) { stamps.clear(); seen=null; return false; }   // read whole at the next look
        catch (IOException | RuntimeException e) { failed(e); }
        return true;
    }
    void failed(Exception e) { failedAt=clock.getAsLong(); failure=words(e); }
    static String words(Throwable e) {
        String m=String.valueOf(e.getMessage());
        if (e instanceof SaveArchive.Bad || e instanceof Changed || e instanceof Saving) return m;
        if (m.contains("ENOSPC") || m.contains("No space")) return "The storage of the save folder is full.";
        if (e instanceof SaveStore.Unusable || e instanceof SecurityException || m.contains("EACCES") || m.contains("EPERM") || m.contains("EROFS")
                || e instanceof java.nio.file.AccessDeniedException)
            return "The save folder cannot be reached: a memory card that is out, or a folder that was moved?";
        return "The saves could not be put into the save folder ("+m+").";
    }

    /** Brings the folder to `want`. Safe to stop anywhere: no file is ever there in part, and the next call goes on.
     *  `all`: files the app does not know are replaced too (they were kept before). */
    private void put(SaveTree tree,There there,Saves want,boolean all) throws IOException {
        Saves base=new Saves();
        for (Map.Entry<String,Save> e:there.all.entrySet()) {
            String p=e.getKey();
            if (all || want.containsKey(p) || agreed!=null && agreed.containsKey(p) || pushing!=null && pushing.containsKey(p)) base.put(p,e.getValue());
        }
        TreeSet<String> replaced=new TreeSet<>();
        for (Map.Entry<String,Save> e:base.entrySet()) if (!e.getValue().same(want.get(e.getKey()))) replaced.add(e.getKey());
        // A file may have changed with the same size and time: what goes away is read first.
        for (String p:replaced) if (!sha(tree.read(top+"/"+p)).equals(base.get(p).sha)) throw new Changed();
        agreed=base; stamps=there.stamps; pushing=want;
        keep();
        stamps.keySet().removeAll(replaced);   // the new ones may get the old ones' size and time
        if (all && there.list) tree.remove(top+"/"+LIST);   // it is of saves that are going away
        for (Map.Entry<String,Save> e:want.entrySet()) {
            if (e.getValue().same(base.get(e.getKey()))) continue;
            byte[] data=Files.readAllBytes(new File(saves,e.getKey()).toPath());
            if (!sha(data).equals(e.getValue().sha)) throw new Saving();
            put(tree,top+"/"+e.getKey(),data);
        }
        for (String p:replaced) if (!want.containsKey(p)) tree.remove(top+"/"+p);
        put(tree,top+"/"+LIST,writeList(want));
        There now=scan(tree,true);
        if (!now.complete() || !now.listed.same(want)) throw new IOException("the folder does not hold what was written");
        putAt=clock.getAsLong();
        agree(want,now);
    }
    /** Beside the old file first, read back, then in its place. */
    private static void put(SaveTree tree,String path,byte[] data) throws IOException {
        String dir=SaveTree.parent(path), made="";
        for (String part:dir.split("/")) {
            made=SaveTree.in(made,part);
            if (tree.list(made)==null) tree.makeDir(made);
        }
        String fresh=dir+"/"+NEW;
        tree.write(fresh,data);
        if (!java.util.Arrays.equals(tree.read(fresh),data)) throw new IOException("the folder does not hold what was written");
        tree.rename(fresh,path.substring(path.lastIndexOf('/')+1));
    }
}
