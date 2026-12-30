// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.List;

/** Desktop test of the player's own save folder (SaveFolder): two phones and a folder between them, every conflict, a
 *  stop at every step, a card that is out, clocks that go back. Made-up saves only. */
public final class FolderTest {
    static int checks, failed;
    static void check(boolean ok,String what) { ++checks; if (!ok) { ++failed; System.out.println("FAIL: "+what); } }

    static final String A="1000/CUSA47038/slot0/data.bin", B="1000/CUSA47038/slot1/data.bin", PARAM="1000/CUSA47038/slot0.sce_sys/param.bin",
        MEMORY="1000/CUSA47038.memory/memory.dat";
    static long now=1_700_000_000_000L;

    /** The app is killed here. */
    static final class Killed extends Error {}
    /** A folder that is as slow in its ways as Android's: no renaming over a file, times of two seconds; it can be gone, full,
     *  or the process dies at a step. */
    static final class Card implements SaveTree {
        final SaveTree.Folder real; final File dir; boolean gone; int left=-1, steps; long room=Long.MAX_VALUE;
        Card(File dir) { this.dir=dir; real=new SaveTree.Folder(dir); }
        private void step() throws IOException { reach(); ++steps; if (left>=0 && left--==0) throw new Killed(); }
        private void reach() throws IOException { if (gone) throw new SaveStore.Unusable("no card"); }
        public List<Item> list(String d) throws IOException { reach(); return real.list(d); }
        public byte[] read(String p) throws IOException { reach(); return real.read(p); }
        public void write(String p,byte[] data) throws IOException {
            step();
            if (data.length>room) { real.write(p,java.util.Arrays.copyOf(data,(int)room)); throw new IOException("write failed: ENOSPC"); }
            if (left==0) { left=-1; real.write(p,java.util.Arrays.copyOf(data,data.length/2)); throw new Killed(); }  // half of it
            real.write(p,data); new File(dir,p).setLastModified(now/2000*2000);
        }
        public void makeDir(String p) throws IOException { step(); real.makeDir(p); }
        public void remove(String p) throws IOException { step(); real.remove(p); }
        public void rename(String p,String n) throws IOException {
            String to=SaveTree.in(SaveTree.parent(p),n);
            if (new File(dir,to).exists()) { step(); real.remove(to); }
            step(); real.rename(p,n);
        }
    }
    static void put(File root,String path,String text,long time) throws IOException {
        File f=new File(root,path); f.getParentFile().mkdirs(); Files.write(f.toPath(),text.getBytes("UTF-8")); f.setLastModified(time);
    }
    static String get(File root,String path) throws IOException {
        File f=new File(root,path); return f.isFile() ? new String(Files.readAllBytes(f.toPath()),"UTF-8") : null;
    }

    static final class Phone {
        final File root, saves, backups; final Card card; SaveKeeper keeper; SaveFolder folder; boolean own;
        Phone(File root,Card card) { this.root=root; this.card=card; saves=new File(root,"user/savedata"); saves.mkdirs(); backups=new File(root,"backups"); start(); }
        void start() {
            keeper=new SaveKeeper(saves,new File(root,"state.properties"),() -> new SaveStore.Folder(backups),() -> now); keeper.recover();
            folder=new SaveFolder(keeper,saves,new File(root,"save-folder.state"),() -> now);
            folder.use(own ? "card" : "");
        }
        void choose(boolean mine) throws IOException {
            SaveFolder.Start l=folder.look(card);
            folder.use("card"); own=true;
            if (mine) folder.mine(card,l.there); else folder.theirs(card,l.there);
        }
        void save(String path,String text) throws IOException { now+=10_000; put(saves,path,text,now); }
        boolean settle() {
            boolean tried=folder.poll(card,SaveKeeper.QUIET); now+=SaveKeeper.QUIET;
            return tried|folder.poll(card,SaveKeeper.QUIET);
        }
        SaveFolder.Next launch() throws IOException { start(); return folder.start(card).what; }
        long kept() throws IOException { return keeper.backups().stream().filter(b -> b.safety).count(); }
        String aside(String kind,String path) throws IOException {
            String[] n=saves.getParentFile().list((d,x) -> x.startsWith("savedata."+kind+"-")); if (n==null || n.length==0) return null;
            java.util.Arrays.sort(n); return get(new File(saves.getParentFile(),n[n.length-1]),path);
        }
    }
    static File shared(Card c) { return new File(c.dir,"savedata"); }
    static Card card(File dir) { dir.mkdirs(); return new Card(dir); }

    static void together(File w) throws Exception {
        Card c=card(new File(w,"card"));
        Phone one=new Phone(new File(w,"one"),c), two=new Phone(new File(w,"two"),new Card(c.dir));
        check(!one.settle() && one.folder.waits()==null,"no folder, no save: nothing");
        one.save(A,"a1"); put(one.saves,PARAM,"p1",now); put(one.saves,MEMORY,"m1",now);
        one.choose(true);
        check("a1".equals(get(shared(c),A)) && "m1".equals(get(shared(c),MEMORY)) && get(shared(c),SaveFolder.LIST)!=null,"an empty folder gets the saves as plain files");
        int before=c.steps; one.settle(); one.settle();
        check(c.steps==before,"nothing is written when nothing changed");
        put(one.saves,A+".7.bbtmp","half",now); one.save(A,"a2"); one.settle();
        check("a1".equals(get(shared(c),A)),"nothing while the game is writing");
        new File(one.saves,A+".7.bbtmp").delete();
        one.folder.poll(c,SaveKeeper.QUIET);
        check("a1".equals(get(shared(c),A)),"nothing before the saves are still");
        one.settle();
        check("a2".equals(get(shared(c),A)) && one.folder.lastPut()>0,"after a save it is in the folder");

        // a second phone takes them, plays, the first takes them back
        put(two.saves,MEMORY,"fresh",now);
        SaveFolder.Start l=two.folder.look(two.card);
        check(l.what==SaveFolder.Next.ASK && l.here==0 && l.saved>0,"a folder with saves is asked about");
        two.choose(false);
        check("a2".equals(get(two.saves,A)) && "p1".equals(get(two.saves,PARAM)) && new File(two.saves,A).lastModified()==new File(one.saves,A).lastModified(),"use these: with their times");
        check("fresh".equals(two.aside("before-restore",MEMORY)),"what was there is kept");
        check(two.launch()==SaveFolder.Next.SAME,"the same at the next start");
        two.save(B,"b1"); two.settle();
        check(one.launch()==SaveFolder.Next.PULL && "b1".equals(get(one.saves,B)),"newer saves in the folder are taken at the start");
        check(one.kept()==1,"with a backup of those before");
        check(one.launch()==SaveFolder.Next.SAME,"once");

        // a slot deleted on one is deleted on the other, and kept
        new File(one.saves,B).delete(); one.save(A,"a3"); one.settle();
        check(get(shared(c),B)==null,"a deleted slot goes from the folder");
        check(two.launch()==SaveFolder.Next.PULL && get(two.saves,B)==null && "b1".equals(two.aside("before-restore",B)),"and from the other phone, kept there");

        // saves made without the folder reach it later
        one.card.gone=true; one.save(A,"a4"); one.settle();
        check(String.valueOf(one.folder.failure()).contains("cannot be reached"),"card out: said, "+one.folder.failure());
        boolean refused=false;
        try { one.launch(); } catch (IOException e) { refused=true; }
        check(refused && "a4".equals(get(one.saves,A)),"card out at the start: an error, the app's saves stay");
        one.settle(); one.card.gone=false; now+=SaveKeeper.RETRY; one.settle();
        check("a4".equals(get(shared(c),A)) && one.folder.failure()==null,"card back: put there, the failure gone");

        // all saves gone from the app: the folder is never emptied for it, and they come back
        SaveBackup.deleteTree(one.saves); one.saves.mkdirs(); put(one.saves,MEMORY,"m9",now); one.settle();
        check("a4".equals(get(shared(c),A)),"no saves in the app: the folder keeps its own");
        check(one.launch()==SaveFolder.Next.PULL && "a4".equals(get(one.saves,A)),"and they are taken again");
        // the folder emptied: filled again
        SaveBackup.deleteTree(shared(c));
        check(one.launch()==SaveFolder.Next.PUSH && "a4".equals(get(one.saves,A)),"an emptied folder deletes nothing in the app");
        one.settle(); check("a4".equals(get(shared(c),A)),"and is filled again");
        // the folder itself deleted: an error, not made again
        SaveBackup.deleteTree(c.dir); one.save(A,"a5"); one.settle();
        check(one.folder.failure()!=null && !c.dir.exists(),"a deleted folder is said, not made anew");
    }

    /** Two phones that both have what the folder has, then change it. */
    static Phone[] pair(File w) throws Exception {
        Card c=card(new File(w,"card"));
        Phone one=new Phone(new File(w,"one"),c), two=new Phone(new File(w,"two"),new Card(c.dir));
        one.save(A,"start"); one.choose(true); two.choose(false);
        return new Phone[]{one,two};
    }

    static void conflicts(File w) throws Exception {
        for (int answer=0;answer<2;++answer) {
            Phone[] p=pair(new File(w,"both"+answer)); Phone one=p[0], two=p[1]; File there=shared(one.card);
            two.save(A,"two"); two.settle();
            one.save(A,"one"); one.settle();
            check(one.folder.waits()==SaveFolder.Next.ASK && "two".equals(get(there,A)),"both changed: nothing is put over the other's");
            one.start(); SaveFolder.Start s=one.folder.start(one.card);
            check(s.what==SaveFolder.Next.ASK && s.here>s.saved && s.saved>0 && "one".equals(get(one.saves,A)),"asked, with both dates");
            if (answer==0) {
                one.folder.mine(one.card,s.there);
                check("one".equals(get(there,A)) && "two".equals(one.aside("from-folder",A)) && one.kept()==1,"mine: the folder's are kept, then replaced");
                check(one.launch()==SaveFolder.Next.SAME && two.launch()==SaveFolder.Next.PULL && "one".equals(get(two.saves,A)),"and the other phone takes them");
            } else {
                one.folder.theirs(one.card,s.there);
                check("two".equals(get(one.saves,A)) && "one".equals(one.aside("before-restore",A)) && one.kept()==1,"the folder's: the app's are kept, then replaced");
                check(one.launch()==SaveFolder.Next.SAME,"the same then");
            }
            check(one.folder.waits()==null,"nothing waits");
        }
        // the folder went back in time: older saves are not taken without a question
        Phone[] p=pair(new File(w,"older")); Phone one=p[0], two=p[1];
        one.save(A,"newer"); one.settle();
        check(two.launch()==SaveFolder.Next.PULL,"newer taken");
        now-=86_400_000; two.save(A,"clock back"); two.settle(); now+=86_400_000;
        check("clock back".equals(get(shared(one.card),A)),"a clock set back: still put into the folder");
        one.start(); SaveFolder.Start s=one.folder.start(one.card);
        check(s.what==SaveFolder.Next.ASK && "newer".equals(get(one.saves,A)),"older by its date: asked, not taken");
        // the same time, another content
        p=pair(new File(w,"sametime")); one=p[0]; two=p[1];
        put(two.saves,A,"START",new File(one.saves,A).lastModified()); two.settle();
        check("START".equals(get(shared(one.card),A)),"same size and time, other content: seen when the app looks anew");
        one.start(); s=one.folder.start(one.card);
        check(s.what==SaveFolder.Next.ASK && "start".equals(get(one.saves,A)),"the same time: asked");
        // changed between the question and the answer
        put(shared(one.card),B,"late",now);
        for (int i=0;i<2;++i) {
            boolean refused=false;
            try { if (i==0) one.folder.mine(one.card,s.there); else one.folder.theirs(one.card,s.there); } catch (SaveFolder.Changed e) { refused=true; }
            check(refused && "start".equals(get(one.saves,A)) && "START".equals(get(shared(one.card),A)),"changed after the question: nothing is done");
        }
        // a file changed by something that keeps size and time: read before it is replaced
        p=pair(new File(w,"stamp")); one=p[0];
        File f=new File(shared(one.card),A); long t=f.lastModified();
        put(shared(one.card),A,"other",t); // the size of "start"
        one.save(A,"next"); one.settle(); one.settle();
        check("other".equals(get(shared(one.card),A)) && one.folder.waits()!=null,"an unseen change is not written over");
        // what the app remembers is lost: a difference is asked about
        p=pair(new File(w,"forgot")); one=p[0]; one.save(A,"x");
        Files.write(new File(one.root,"save-folder.state").toPath(),new byte[200]);
        check(one.launch()==SaveFolder.Next.ASK,"nothing remembered: asked");
        // clock set back on the app's side while it waits for the saves to be still
        p=pair(new File(w,"back")); one=p[0]; one.save(A,"y"); one.folder.poll(one.card,SaveKeeper.QUIET); now-=3_600_000; one.folder.poll(one.card,SaveKeeper.QUIET); now+=3_600_000;
        check("y".equals(get(shared(one.card),A)),"a clock set back does not stop the copies");
    }

    static void unfinished(File w) throws Exception {
        Phone[] p=pair(new File(w,"sync")); Phone one=p[0], two=p[1]; File there=shared(one.card);
        String oldA=get(there,A), oldList=get(there,SaveFolder.LIST);
        two.save(A,"two"); two.save(B,"two b"); two.settle();
        String newList=get(there,SaveFolder.LIST);
        // a sync app brings the files one by one: files first, then the list; or the list first
        for (int order=0;order<2;++order) {
            put(there,A,order==0 ? "two" : oldA,now); new File(there,B).delete(); put(there,SaveFolder.LIST,order==0 ? oldList : newList,now);
            check(one.launch()==SaveFolder.Next.UNFINISHED && "start".equals(get(one.saves,A)),"a half brought set is not taken, order "+order);
            one.settle(); check("start".equals(get(one.saves,A)) && one.folder.waits()==SaveFolder.Next.UNFINISHED,"nor written over");
            boolean refused=false;
            try { one.folder.theirs(one.card,one.folder.look(one.card).there); } catch (SaveArchive.Bad e) { refused=true; }
            check(refused,"nor on demand");
        }
        // half a file, a cut list
        put(there,A,"two",now); put(there,B,"two",now); put(there,SaveFolder.LIST,newList,now);
        check(one.launch()==SaveFolder.Next.UNFINISHED,"half a file is noticed");
        put(there,B,"two b",now); put(there,SaveFolder.LIST,newList.substring(0,newList.lastIndexOf("end")),now);
        check(one.launch()==SaveFolder.Next.UNFINISHED,"a cut list is noticed");
        // a new slot arrives before its list, and the app is about to put one of that name there
        put(there,A,oldA,now); put(there,SaveFolder.LIST,oldList,now); one.save(B,"one b"); one.settle();
        check("two b".equals(get(there,B)) && one.folder.waits()==SaveFolder.Next.UNFINISHED,"a slot of somebody else is not written over");
        new File(one.saves,B).delete();
        put(there,A,"two",now); put(there,SaveFolder.LIST,newList,now);
        put(there,"1000/CUSA47038/slot0/data (conflict).bin","junk",now); put(there,"1000/CUSA47038/slot1/.metaphor-new","half",now);
        check(one.launch()==SaveFolder.Next.PULL && "two b".equals(get(one.saves,B)) && one.saves.getParentFile().exists()
            && get(one.saves,"1000/CUSA47038/slot0/data (conflict).bin")==null,"whole: taken, without a sync app's doubles");
        one.save(A,"on"); one.settle();
        check("on".equals(get(there,A)) && "junk".equals(get(there,"1000/CUSA47038/slot0/data (conflict).bin")),"unknown files are left alone");

        // put there by hand, without a list
        Card c=card(new File(w,"hand")); put(shared(c),A,"hand",now-5000);
        Phone three=new Phone(new File(w,"three"),c); three.save(A,"mine");
        check(three.folder.look(c).what==SaveFolder.Next.ASK,"saves without a list are asked about");
        three.choose(false); check("hand".equals(get(three.saves,A)),"and can be taken");
        three.settle(); check(get(shared(c),SaveFolder.LIST)!=null,"they get a list");
        new File(shared(c),SaveFolder.LIST).delete(); put(shared(c),A,"hand 2",now+5000);
        check(three.launch()==SaveFolder.Next.ASK && "hand".equals(get(three.saves,A)),"never by themselves");
        // replace a broken set
        put(shared(c),SaveFolder.LIST,"rubbish",now); three.start();
        three.folder.mine(c,three.folder.look(c).there);
        check("hand".equals(get(shared(c),A)) && "hand 2".equals(three.aside("from-folder",A)) && three.launch()==SaveFolder.Next.SAME,"a broken set can be replaced, and is kept");
        // the folder of the saves itself
        boolean refused=false;
        try { three.folder.look(new Card(shared(c))); } catch (SaveArchive.Bad e) { refused=true; }
        check(refused,"the savedata folder itself is refused");
        put(shared(c),"x/readme","1",now); put(c.dir,"photo.jpg","1",now); three.save(A,"z"); three.settle();
        check("z".equals(get(shared(c),A)) && get(c.dir,"photo.jpg")!=null && get(shared(c),"x/readme")!=null,"other files are nobody's business");
    }

    /** The app killed at every step of a copy into the folder: what is there is whole or known, and the next start mends it. */
    static void killed(File w) throws Exception {
        for (int kind=0;kind<2;++kind) for (int n=0;;++n) {
            File at=new File(w,kind+"-"+n);
            Phone[] p=pair(at); Phone one=p[0], two=p[1]; File there=shared(one.card);
            one.save(B,"b"); one.settle();
            two.launch();
            if (kind==1) { two.save(A,"two"); two.settle(); }
            one.save(A,"changed"); new File(one.saves,B).delete(); put(one.saves,PARAM,"new file",now);
            boolean dead=false;
            one.card.left=n;
            try {
                if (kind==0) one.settle(); else one.folder.mine(one.card,one.folder.look(one.card).there);
            } catch (Killed e) { dead=true; }
            one.card.left=-1;
            if (!dead) { check(n>5,"steps of a copy: "+n); check("changed".equals(get(there,A)),"done"); break; }
            // meanwhile the other phone must not take half of it
            String before=get(two.saves,A);
            SaveFolder.Next other=two.launch();
            check(other!=SaveFolder.Next.PULL && before.equals(get(two.saves,A)) || other==SaveFolder.Next.PULL && "changed".equals(get(two.saves,A)) && "new file".equals(get(two.saves,PARAM)) && get(two.saves,B)==null,
                "killed at "+kind+"/"+n+": the other phone takes all or nothing ("+other+")");
            if (kind==1) check("two".equals(one.aside("from-folder",A)),"the replaced ones were kept first");
            SaveFolder.Next mine=one.launch();
            check("changed".equals(get(one.saves,A)),"killed at "+kind+"/"+n+": the app's saves stay");
            if (mine==SaveFolder.Next.ASK || mine==SaveFolder.Next.UNFINISHED) one.folder.mine(one.card,one.folder.look(one.card).there);
            else { check(mine==SaveFolder.Next.PUSH || mine==SaveFolder.Next.SAME,"goes on by itself"); one.settle(); }
            if (kind==0) check(mine==SaveFolder.Next.PUSH || mine==SaveFolder.Next.SAME,"killed at "+n+": no question for the app's own copy");
            check("changed".equals(get(there,A)) && "new file".equals(get(there,PARAM)) && get(there,B)==null && one.launch()==SaveFolder.Next.SAME,"killed at "+kind+"/"+n+": whole after the next start");
        }
        Phone[] p=pair(new File(w,"full")); Phone one=p[0];
        one.card.room=3; one.save(A,"longer than that"); one.settle();
        check("start".equals(get(shared(one.card),A)) && String.valueOf(one.folder.failure()).contains("full"),"a full folder keeps the old file, and it is said");
        one.card.room=Long.MAX_VALUE; now+=SaveKeeper.RETRY; one.settle();
        check("longer than that".equals(get(shared(one.card),A)) && one.folder.failure()==null,"then it goes on");
    }

    static void stopped(File w) throws Exception {
        Phone[] p=pair(new File(w,"stop")); Phone one=p[0];
        one.folder.forget(); one.own=false; one.save(A,"alone"); one.start();
        check("start".equals(get(shared(one.card),A)),"stopped: the files stay there");
        SaveFolder.Start l=one.folder.look(one.card);
        check(l.what==SaveFolder.Next.ASK,"chosen again: asked");
        // the folder of the backups may be the same one, and old folders are still looked into
        File flat=one.card.dir;
        SaveKeeper k=new SaveKeeper(one.saves,new File(one.root,"k.properties"),new SaveKeeper.Place() {
            public SaveStore open() { return new SaveStore.Folder(flat,false); }
            public List<SaveStore> before() { return java.util.Arrays.asList(new SaveStore.Folder(new File(w,"nowhere"),false),new SaveStore.Folder(one.backups,false)); }
        },() -> now);
        one.keeper.backupNow(); now+=1000; k.backupNow();
        check(k.backups().size()==2 && k.stage(k.backups().get(1)).contents.hasSlots() && !new File(w,"nowhere").exists(),"backups of the folder before are listed and open");
        check(one.folder.look(one.card).what==SaveFolder.Next.ASK,"backups in the folder are no saves");
        SaveKeeper gone=new SaveKeeper(one.saves,new File(one.root,"g.properties"),() -> new SaveStore.Folder(new File(w,"nowhere"),false),() -> now);
        check(gone.backupNow()!=null && !new File(w,"nowhere").exists(),"a missing save folder is not made for a backup");
        // the clock set back: the backup just made is not the one that is thrown away
        for (int i=0;i<12;++i) { one.save(A,"s"+i); k.backupNow(); }
        now-=86_400_000; one.save(A,"early"); k.backupNow(); now+=86_400_000;
        boolean found=false;
        for (SaveKeeper.Backup b:k.backups()) { SaveKeeper.Staged s=k.stage(b); found|="early".equals(get(new File(one.saves.getPath()+".restoring"),A)); }
        k.cancel(); check(found,"a backup made with the clock set back is kept");
    }

    public static void main(String[] args) throws Exception {
        File w=new File(args[0]).getAbsoluteFile();
        together(new File(w,"together")); conflicts(new File(w,"conflicts")); unfinished(new File(w,"unfinished")); killed(new File(w,"killed")); stopped(new File(w,"stopped"));
        System.out.println(checks+" checks of the save folder, "+failed+" failed");
        System.exit(failed==0 ? 0 : 1);
    }
}
