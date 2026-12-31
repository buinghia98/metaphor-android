// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/** Desktop test of a test build beside the other app: whatever is done in it, a folder with the other app's backups or saves
 *  stays as it was, to the byte and the time. Made-up saves only. */
public final class BesideTest {
    static int checks, failed;
    static void check(boolean ok,String what) { ++checks; if (!ok) { ++failed; System.out.println("FAIL: "+what); } }
    static final String SLOT=SaveTest.SLOT, PARAM=SaveTest.PARAM;
    static long now=1_700_000_000_000L;

    /** Every file and folder below, with size, time and content. */
    static String all(File dir) throws IOException {
        StringBuilder s=new StringBuilder();
        File[] in=dir.listFiles();
        if (in==null) return "none";
        Arrays.sort(in);
        for (File f:in) s.append(f.getName()).append(' ').append(f.lastModified()).append(' ')
            .append(f.isDirectory() ? "{"+all(f)+"}" : f.length()+" "+Arrays.hashCode(Files.readAllBytes(f.toPath()))).append('\n');
        return s.toString();
    }
    static final class App {
        final File root, saves; final SaveKeeper keeper; final SaveFolder folder; SaveStore store; List<SaveStore> before=Collections.emptyList();
        App(File root,SaveStore store,boolean beside) {
            this.root=root; this.store=store; saves=new File(root,"user/savedata"); saves.mkdirs();
            keeper=new SaveKeeper(saves,new File(root,"state.properties"),new SaveKeeper.Place() {
                @Override public SaveStore open() { return App.this.store; }
                @Override public List<SaveStore> before() { return before; }
            },() -> now,beside);
            folder=new SaveFolder(keeper,saves,new File(root,"save-folder.state"),() -> now,beside);
        }
        void save(String text) throws IOException { now+=10_000; SaveTest.put(saves,SLOT,text,now); SaveTest.put(saves,PARAM,"p "+now,now); }
        void settle() { for (int i=0;i<4;++i) { keeper.poll(SaveKeeper.QUIET); now+=2000; } }
    }
    interface Work { void run() throws IOException; }
    static void refused(Work w,String what) {
        try { w.run(); check(false,what+": not refused"); }
        catch (SaveArchive.Bad e) { check(SaveGuard.WHY.equals(e.getMessage()),what+": "+e.getMessage()); }
        catch (IOException e) { check(false,what+": "+e); }
    }

    static void run(File work) throws Exception {
        check(SaveGuard.FOLDER.equals(SaveFolder.TOP+"-test") && SaveGuard.theirs(Collections.singletonList(SaveFolder.TOP)),"the names");
        File theirs=new File(work,"shared/Metaphor saves"), ours=new File(work,"shared/Metaphor Test saves");
        App release=new App(new File(work,"release"),new SaveStore.Folder(theirs),false);
        for (int i=0;i<13;++i) { release.save("release "+i); release.settle(); }
        check(theirs.list().length==SaveKeeper.KEEP,"the release's own backups");
        SaveTest.put(theirs,"Metaphor-saves-20231114-000000-auto-12345678.zip.part","half",now-5000);   // it is writing just now
        String was=all(theirs);

        // the test app offers and restores one of them; many saves later the release's list is whole
        App test=new App(new File(work,"test"),new SaveStore.Folder(ours),true);
        test.before=Collections.singletonList(new SaveStore.Folder(theirs,false));
        List<SaveKeeper.Backup> found=test.keeper.backups();
        check(found.size()==SaveKeeper.KEEP,"it sees the release's");
        String line=found.get(0).line;
        test.keeper.apply(test.keeper.stage(found.get(0)));
        check("release 12".equals(SaveTest.get(test.saves,SLOT)),"and restores one");
        for (int i=0;i<15;++i) { test.save("test "+i); test.settle(); }
        String[] own=ours.list();
        check(own.length==SaveKeeper.KEEP,"its own are thinned out: "+own.length);
        for (String n:own) check(n.startsWith("Metaphor-Test-saves-") && !n.contains(line),"a name and a line of its own: "+n);
        check(was.equals(all(theirs)),"nothing in the release's folder changed");
        // its own line goes on after restoring one of its own
        List<SaveKeeper.Backup> both=test.keeper.backups();
        check(both.size()==2*SaveKeeper.KEEP && both.get(0).test && !both.get(both.size()-1).test,"both kinds are offered");
        test.keeper.apply(test.keeper.stage(both.get(3)));
        test.save("on"); test.settle();
        check(Arrays.stream(ours.list()).filter(n -> n.contains("-auto-")).count()==SaveKeeper.KEEP,"its line goes on");
        check(Arrays.stream(ours.list()).map(n -> n.substring(n.length()-12)).distinct().count()==1,"one line");

        // pointed at the release's folder all the same: refused in words, before anything is written, thinned out or cleaned up
        test.store=new SaveStore.Folder(theirs);
        test.keeper.folderChanged();
        check(SaveGuard.WHY.equals(test.keeper.backupNow()),"back up now is refused");
        test.save("again"); test.settle();
        check(SaveGuard.WHY.equals(test.keeper.failure()),"and the automatic one, with the reason");
        test.keeper.apply(test.keeper.stage(both.get(1)));   // (its safety copy goes to the folder too)
        check(was.equals(all(theirs)),"the release's folder as it was");

        // the save folder: the release's saves as plain files
        File shared=new File(work,"player");
        shared.mkdirs();
        SaveTree tree=new SaveTree.Folder(shared);
        release.folder.use("x");
        release.folder.mine(tree,release.folder.look(tree).there);
        check(new File(shared,"savedata/files.txt").isFile(),"the release's save folder");
        String player=all(shared);
        test.folder.use("x");
        refused(() -> test.folder.look(tree),"choosing it");
        refused(() -> test.folder.start(tree),"a start with it");
        SaveFolder.Start asked=new App(new File(work,"third"),new SaveStore.Folder(ours),false).folder.look(tree);
        refused(() -> test.folder.mine(tree,asked.there),"the app's saves over it");
        refused(() -> test.folder.theirs(tree,asked.there),"its saves into the app");
        test.save("more"); test.folder.poll(tree,0); now+=70_000; test.folder.poll(tree,0);
        check(SaveGuard.WHY.equals(test.folder.failure()),"after a save: "+test.folder.failure());
        check(player.equals(all(shared)),"the release's save folder as it was");

        // a folder of its own works, and is left alone from the moment the release moves in; the release does not see its files
        File mixed=new File(work,"mixed");
        mixed.mkdirs();
        SaveTree m=new SaveTree.Folder(mixed);
        test.store=new SaveStore.Folder(mixed); test.keeper.folderChanged();
        test.folder.mine(m,test.folder.look(m).there);
        check(test.keeper.backupNow()==null && new File(mixed,"savedata-test/files.txt").isFile() && !new File(mixed,"savedata").exists(),"a new folder is taken");
        test.save("next"); now+=5000; test.folder.poll(m,0);
        check("next".equals(SaveTest.get(new File(mixed,"savedata-test"),SLOT)) && test.folder.failure()==null,"and follows the saves");
        String mine=all(mixed);
        App second=new App(new File(work,"second"),new SaveStore.Folder(mixed),false);
        check(second.keeper.backups().isEmpty() && second.folder.look(m).what==SaveFolder.Next.PUSH,"the release finds nothing of its own there");
        second.save("release"); check(second.keeper.backupNow()==null,"it moves in");
        for (String l:mine.split("\n")) check(all(mixed).contains(l),"and touches nothing");
        String then=all(mixed);
        test.save("late"); now+=70_000; test.settle(); test.folder.poll(m,0);
        check(SaveGuard.WHY.equals(test.keeper.failure()) && SaveGuard.WHY.equals(test.folder.failure()) && then.equals(all(mixed)),"from then on it is refused");

        // before the first byte into a picked folder
        File empty=new File(work,"empty"), below=new File(shared,"savedata/1000"), inside=new File(theirs,"sub"), bare=new File(work,"other/Metaphor saves");
        empty.mkdirs(); bare.mkdirs();
        check(!SaveGuard.theirs(empty) && !SaveGuard.theirs(ours) && !SaveGuard.theirs(new File(work,"shared")),"an empty one, its own, and the one around both");
        check(SaveGuard.theirs(theirs) && SaveGuard.theirs(shared) && SaveGuard.theirs(new File(shared,"savedata")) && SaveGuard.theirs(below)
            && SaveGuard.theirs(new File(below,"CUSA47038")) && SaveGuard.theirs(inside) && SaveGuard.theirs(bare),"the release's, in it and below it");
        File zip=new File(work,"one"); SaveTest.put(zip,"metaphor-saves-20240101-000000-safety-0123abcd.zip","z",now);
        check(SaveGuard.theirs(zip),"one backup is enough");
        check(SaveGuard.theirs("primary:Metaphor/Metaphor saves/x") && SaveGuard.theirs("1A2B-3C4D:savedata") && !SaveGuard.theirs("primary:Metaphor/Metaphor Test saves"),"by a document's path");
        check(was.equals(all(theirs)) && player.equals(all(shared)),"looking changes nothing");
    }

    public static void main(String[] args) throws Exception {
        run(new File(args[0]).getAbsoluteFile());
        System.out.println(checks+" checks, "+failed+" failed");
        System.exit(failed==0 ? 0 : 1);
    }
}
