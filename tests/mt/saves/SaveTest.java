// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

/** Desktop test of the app's save backups. The kills are real: a second JVM halts itself in the middle of the work.
 *  Arguments: a work folder; or "child <what> <work>". */
public final class SaveTest {
    static int checks, failed;
    static void check(boolean ok,String what) { ++checks; if (!ok) { ++failed; System.out.println("FAIL: "+what); } }

    static long now=1_700_000_000_000L;

    /** A folder that fails as a phone's does: after `room` bytes it is full; `refused`: the grant is gone;
     *  `halt`: the process dies after that many bytes. */
    static final class Faulty implements SaveStore {
        final SaveStore.Folder real; long room=Long.MAX_VALUE, halt=Long.MAX_VALUE; boolean refused, haltAtRename;
        Faulty(File dir) { real=new SaveStore.Folder(dir); }
        private void allowed() throws IOException { if (refused) throw new SaveStore.Unusable("permission denied"); }
        public List<String> names() throws IOException { allowed(); return real.names(); }
        public OutputStream create(String n) throws IOException {
            allowed();
            return new FilterOutputStream(real.create(n)) {
                long wrote;
                @Override public void write(int b) throws IOException { write(new byte[]{(byte)b},0,1); }
                @Override public void write(byte[] b,int o,int len) throws IOException {
                    if (wrote+len>halt) { out.write(b,o,(int)(halt-wrote)); out.flush(); Runtime.getRuntime().halt(7); }
                    if (wrote+len>room) { out.write(b,o,(int)(room-wrote)); wrote=room; throw new IOException("write failed: ENOSPC (No space left on device)"); }
                    out.write(b,o,len); wrote+=len;
                }
            };
        }
        public InputStream open(String n) throws IOException { allowed(); return real.open(n); }
        public void rename(String f,String t) throws IOException { allowed(); if (haltAtRename) Runtime.getRuntime().halt(7); real.rename(f,t); }
        public void delete(String n) throws IOException { allowed(); real.delete(n); }
    }

    static void put(File saves,String path,String text,long time) throws IOException {
        File f=new File(saves,path); f.getParentFile().mkdirs(); Files.write(f.toPath(),text.getBytes("UTF-8")); f.setLastModified(time);
    }
    static String get(File saves,String path) throws IOException {
        File f=new File(saves,path); return f.isFile() ? new String(Files.readAllBytes(f.toPath()),"UTF-8") : null;
    }
    static final String SLOT="1000/CUSA47038/slot0/data.bin", PARAM="1000/CUSA47038/slot0.sce_sys/param.bin", MEMORY="1000/CUSA47038.memory/memory.dat";
    /** A save of some size: random bytes, so that the zip does not shrink them away. */
    static String big(long seed) {
        byte[] b=new byte[40000]; new Random(seed).nextBytes(b);
        return java.util.Base64.getEncoder().encodeToString(b);
    }

    static final class Phone {
        final File root, saves, folder; final Faulty store; SaveKeeper keeper;
        Phone(File root,File folder) { this.root=root; saves=new File(root,"user/savedata"); this.folder=folder; store=new Faulty(folder); saves.mkdirs(); start(); }
        /** The app's process started (again). */
        void start() { keeper=new SaveKeeper(saves,new File(root,"state.properties"),() -> store,() -> now); keeper.recover(); }
        void save(String text) throws IOException { now+=10000; put(saves,SLOT,text,now); put(saves,PARAM,"p "+now,now); }
        /** Polls as the app does until the saves have been still long enough. */
        void settle() { for (int i=0;i<4;++i) { keeper.poll(SaveKeeper.QUIET); now+=2000; } }
        String[] zips() { return ls(".zip"); }
        String[] parts() { return ls(".part"); }
        private String[] ls(String end) { String[] n=folder.list((d,x) -> x.endsWith(end)); if (n==null) return new String[0]; Arrays.sort(n); return n; }
    }

    static int child(String what,File work) throws Exception {
        Process p=new ProcessBuilder(System.getProperty("java.home")+"/bin/java","-cp",System.getProperty("java.class.path"),
            SaveTest.class.getName(),"child",what,work.getPath()).inheritIO().start();
        return p.waitFor();
    }
    static void childMain(String what,File work) throws Exception {
        now+=1_000_000;
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        if (what.equals("backup")) { phone.store.halt=20000; phone.keeper.backupNow(); }
        else if (what.equals("rename")) { phone.store.haltAtRename=true; phone.keeper.backupNow(); }
        else { // restore<n>: dies before the n-th step
            SaveKeeper.Staged s=phone.keeper.stage(phone.keeper.backups().get(0));
            int[] left={Integer.parseInt(what.substring(7))};
            phone.keeper.betweenSteps=() -> { if (--left[0]==0) Runtime.getRuntime().halt(7); };
            phone.keeper.apply(s);
        }
        System.exit(1);
    }

    static void basics(File work) throws Exception {
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        phone.settle();
        check(phone.zips().length==0 && phone.keeper.failure()==null,"no saves, no backup, no failure");
        check("There are no saves yet.".equals(phone.keeper.backupNow()),"back up now without saves");

        phone.save("one");
        put(phone.saves,MEMORY,"mem",now);
        put(phone.saves,SLOT+".3.bbtmp","half",now);
        phone.settle();
        check(phone.zips().length==0,"nothing while the game is writing");
        new File(phone.saves,SLOT+".3.bbtmp").delete();
        phone.keeper.poll(SaveKeeper.QUIET);
        check(phone.zips().length==0,"nothing before the folder is still");
        phone.settle();
        check(phone.zips().length==1 && phone.parts().length==0 && phone.keeper.lastBackup()>0,"one backup after a save");
        phone.settle(); phone.start(); phone.settle();
        check(phone.zips().length==1,"an unchanged folder is not backed up again, also after a restart");

        // a temporary left by a kill long ago neither blocks nor goes in
        put(phone.saves,SLOT+".9.bbtmp","junk",now-3_600_000);
        phone.save("two"); phone.settle();
        check(phone.zips().length==2,"an old temporary does not block");
        SaveArchive.Contents c=SaveArchive.read(phone.store.open(phone.keeper.backups().get(0).name),null);
        check(c.files.size()==3,"slot, its parameters and the memory; no temporary");

        for (int i=0;i<15;++i) { phone.save("save "+i); phone.settle(); }
        check(phone.zips().length==SaveKeeper.KEEP,"the last few are kept: "+phone.zips().length);

        // restore the oldest: asks because the phone is newer
        List<SaveKeeper.Backup> all=phone.keeper.backups();
        SaveKeeper.Staged s=phone.keeper.stage(all.get(all.size()-1));
        check("save 14".equals(get(phone.saves,SLOT)),"staging changes nothing");
        check(phone.keeper.currentIsNewer(s),"a newer save on the phone is noticed");
        phone.keeper.cancel();
        check("save 14".equals(get(phone.saves,SLOT)),"cancel keeps the saves");
        s=phone.keeper.stage(all.get(all.size()-1));
        long when=s.contents.saved();
        phone.keeper.apply(s);
        check("save 5".equals(get(phone.saves,SLOT)),"restored: "+get(phone.saves,SLOT));
        check(new File(phone.saves,SLOT).lastModified()==when,"the save's time is kept");
        long safety=phone.keeper.backups().stream().filter(b -> b.safety).count();
        check(safety==1,"the replaced saves are in the folder");
        SaveKeeper.Staged newest=phone.keeper.stage(phone.keeper.backups().get(0));
        check(!phone.keeper.currentIsNewer(newest),"a newer backup needs no warning");
        phone.keeper.cancel();
        phone.settle();

        // a new install, the same folder
        Phone fresh=new Phone(new File(work,"phone2"),phone.folder);
        int before=fresh.zips().length;
        for (int i=0;i<15;++i) { fresh.save("new game "+i); fresh.settle(); }
        check(fresh.zips().length==before+SaveKeeper.KEEP,"a new install never pushes out the old backups");
    }

    static void full(File work) throws Exception {
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        phone.save(big(1)); phone.settle();
        String[] good=phone.zips(); long at=phone.keeper.lastBackup();
        phone.store.room=10000;
        phone.save(big(2)); phone.settle();
        check(Arrays.equals(good,phone.zips()) && phone.parts().length==0,"full storage: the old backup stays, no part left");
        check("The storage is full.".equals(phone.keeper.failure()) && phone.keeper.lastBackup()==at,"full storage is said: "+phone.keeper.failure());
        SaveArchive.read(phone.store.open(good[0]),null);
        phone.start();
        check(phone.keeper.failure()!=null,"the failure is remembered");
        phone.store.room=Long.MAX_VALUE;
        now+=SaveKeeper.RETRY; phone.settle();
        check(phone.zips().length==2 && phone.keeper.failure()==null,"tried again, and the failure gone");
    }

    static void denied(File work) throws Exception {
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        phone.save("one"); phone.settle();
        phone.store.refused=true;
        phone.save("two"); phone.settle();
        check(String.valueOf(phone.keeper.failure()).contains("Choose the folder again"),"refused folder: "+phone.keeper.failure());
        // a restore with the folder gone still keeps the replaced saves inside the app
        phone.store.refused=false;
        SaveKeeper.Staged s=phone.keeper.stage(phone.keeper.backups().get(0));
        phone.store.refused=true;
        phone.keeper.apply(s);
        String[] aside=phone.saves.getParentFile().list((d,n) -> n.startsWith("savedata.before-restore-"));
        check("one".equals(get(phone.saves,SLOT)) && aside.length==1 && "two".equals(get(new File(phone.saves.getParentFile(),aside[0]),SLOT)),
            "restore without the folder keeps a copy in the app");
        phone.keeper.folderChanged(); phone.store.refused=false; phone.settle();
        check(phone.keeper.failure()==null && phone.keeper.lastBackup()>0,"a chosen folder is backed up at once");

        // a folder that is not one (removed card): a file in its place
        File gone=new File(work,"gone"); Files.write(gone.toPath(),new byte[1]);
        SaveKeeper k=new SaveKeeper(phone.saves,new File(work,"s2"),() -> new SaveStore.Folder(new File(gone,"x")),() -> now);
        check(String.valueOf(k.backupNow()).contains("Choose the folder again"),"a folder that is gone: "+k.failure());
    }

    static void killed(File work) throws Exception {
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        phone.save(big(1)); phone.settle();
        String[] good=phone.zips();
        phone.save(big(2));
        check(child("backup",work)==7 && phone.parts().length==1,"killed while writing: a part is left");
        check(Arrays.equals(good,phone.zips()),"and the old backup is whole");
        check(child("rename",work)==7 && Arrays.equals(good,phone.zips()),"killed before the rename");
        now+=2_000_000;
        phone.start(); phone.settle();
        check(phone.zips().length==2 && phone.parts().length==0,"the next start backs up and clears the part");

        for (int step=1;step<=2;++step) {
            phone.start(); phone.save(big(3)); phone.settle();
            String want=get(phone.saves,SLOT);
            now+=2_000_000;
            phone.save("newest "+step);
            check(child("restore"+step,work)==7,"killed in a restore, step "+step);
            phone.start();
            check(want.equals(get(phone.saves,SLOT)),"the restore is finished at the next start, step "+step);
            check(!new File(phone.saves.getPath()+".ready").exists(),"nothing left, step "+step);
        }
        // killed while unpacking: the leftover is dropped, the saves stay
        put(new File(phone.saves.getPath()+".restoring"),SLOT,"half",now);
        String kept=get(phone.saves,SLOT);
        phone.start();
        check(kept.equals(get(phone.saves,SLOT)) && !new File(phone.saves.getPath()+".restoring").exists(),"a half unpacked backup is dropped");
    }

    static void files(File work) throws Exception {
        Phone phone=new Phone(new File(work,"phone"),new File(work,"shared"));
        phone.save(big(7)); put(phone.saves,MEMORY,"mem",now);
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        phone.keeper.export(out);
        byte[] zip=out.toByteArray();
        Phone other=new Phone(new File(work,"phone2"),new File(work,"shared2"));
        other.keeper.apply(other.keeper.stage(new ByteArrayInputStream(zip)));
        check(big(7).equals(get(other.saves,SLOT)) && "mem".equals(get(other.saves,MEMORY)),"export and import");

        other.save("mine");
        for (byte[] bad:new byte[][]{Arrays.copyOf(zip,zip.length/2),Arrays.copyOf(zip,100),new byte[]{1,2,3},flip(zip),foreign("../../x"),
                foreign("savedata/1000/CUSA47038/../../../x"),foreign("savedata/1000/CUSA00001/s/d")}) {
            try { other.keeper.apply(other.keeper.stage(new ByteArrayInputStream(bad))); check(false,"a bad file of "+bad.length+" bytes was taken"); }
            catch (SaveArchive.Bad e) { check("mine".equals(get(other.saves,SLOT)),"a bad file changes nothing"); }
        }
        check(!new File(work,"x").exists() && !new File(other.root,"x").exists(),"nothing written outside");

        File old=new File(work,"Metaphor-saves-old");
        put(new File(old,"savedata"),SLOT,"old",12345000);
        SaveKeeper.Staged s=other.keeper.stageFolder(old);
        check(other.keeper.currentIsNewer(s),"an older folder is noticed");
        other.keeper.apply(s);
        check("old".equals(get(other.saves,SLOT)),"import of a saves folder");

        // only the memory block on the phone (made at every start) is not a newer save
        Phone fresh=new Phone(new File(work,"phone3"),new File(work,"shared3"));
        put(fresh.saves,MEMORY,"zero",now+999999);
        check(!fresh.keeper.currentIsNewer(fresh.keeper.stage(new ByteArrayInputStream(zip))),"a fresh install's memory block is not newer");

        fresh.keeper.cancel(); fresh.keeper.setAutomatic(false); fresh.save("x"); fresh.settle();
        check(fresh.zips().length==0,"automatic backup off");

        File chosen=new File(work,"PS4"); File game=new File(chosen,"game/CUSA47038"); game.mkdirs();
        check(new File(chosen,"Metaphor saves").equals(SaveKeeper.defaultFolder(chosen,game)),"default folder, chosen");
        check(new File(chosen,"Metaphor saves").equals(SaveKeeper.defaultFolder(null,game)),"default folder from the game's");
        check(new File(chosen,"Metaphor saves").equals(SaveKeeper.defaultFolder(null,new File(chosen,"Metaphor unpacked/game"))),"default folder, unpacked");
    }
    private static byte[] flip(byte[] zip) { byte[] b=zip.clone(); b[b.length/3]^=0x55; return b; }
    private static byte[] foreign(String name) throws IOException {
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        try (java.util.zip.ZipOutputStream z=new java.util.zip.ZipOutputStream(out)) {
            z.putNextEntry(new java.util.zip.ZipEntry(name)); z.write(1); z.closeEntry();
        }
        return out.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        if (args[0].equals("child")) { childMain(args[1],new File(args[2])); return; }
        File work=new File(args[0]).getAbsoluteFile();
        basics(new File(work,"basics")); full(new File(work,"full")); denied(new File(work,"denied"));
        killed(new File(work,"killed")); files(new File(work,"files"));
        System.out.println(checks+" checks, "+failed+" failed");
        System.exit(failed==0 ? 0 : 1);
    }
}
