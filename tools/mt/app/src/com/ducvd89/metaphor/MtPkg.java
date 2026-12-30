// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CancellationException;
import java.util.concurrent.TimeUnit;
import java.util.function.BooleanSupplier;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The player's PKG files (game, 1.09 update, add-ons), unpacked with ps4-pkg-tool. Packages made from a dump ("fake" PKGs)
 *  can be unpacked; a retail PKG is still encrypted and is refused by the tool. The game and the update go into two folders
 *  under the chosen one (nothing is merged, so no file is written twice), add-ons straight to where the runtime looks.
 *  A stopped unpacking goes on where it was. No Android classes (tests/mt/app). */
final class MtPkg {
    private MtPkg() {}
    static final String GAME_FOLDER="game", UPDATE_FOLDER="update";
    /** Written into a finished folder: which PKG it came from. */
    private static final String MARK=".mt-pkg";

    static final class Problem extends Exception { Problem(String m) { super(m); } }

    static final class Pkg {
        final File file; final String title, category, version, contentId; final long size;
        Pkg(File file,String title,String category,String version,String contentId,long size) {
            this.file=file; this.title=title; this.category=category; this.version=version; this.contentId=contentId; this.size=size;
        }
        String identity() { return contentId+" "+category+" "+version+" "+file.length()+"\n"; }
        String name() { return "gd".equals(category) ? "the game" : "gp".equals(category) ? "the update" : "add-on "+MtDump.label(contentId); }
    }

    private static long be32(byte[] d,int at) { return (d[at]&0xffL)<<24|(d[at+1]&0xffL)<<16|(d[at+2]&0xffL)<<8|(d[at+3]&0xffL); }

    /** The unencrypted header: content id, size and param.sfo. */
    static Pkg read(File file) throws Problem {
        try (RandomAccessFile f=new RandomAccessFile(file,"r")) {
            byte[] head=new byte[0x440];
            if (f.length()<head.length) throw new Problem(file.getName()+" is not a complete PS4 PKG.");
            f.readFully(head);
            if (head[0]!=0x7f || head[1]!='C' || head[2]!='N' || head[3]!='T') throw new Problem(file.getName()+" is not a PS4 PKG.");
            int end=0x40; while (end<0x64 && head[end]!=0) ++end;
            String content=new String(head,0x40,end-0x40,StandardCharsets.ISO_8859_1);
            long size=be32(head,0x430)<<32|be32(head,0x434);
            if (size>f.length()) throw new Problem(file.getName()+" is incomplete: it should have "+size+" bytes and has "+f.length()+". Copy it again.");
            long count=be32(head,0x10), table=be32(head,0x18);
            for (long i=0;i<Math.min(count,4096);++i) {
                byte[] e=new byte[32];
                f.seek(table+i*32); f.readFully(e);
                long id=be32(e,0), off=be32(e,16), n=be32(e,20);
                if (id==0x1000 && n>0 && n<=1<<20) {
                    byte[] data=new byte[(int)n];
                    f.seek(off); f.readFully(data);
                    Map<String,Object> sfo=Sfo.parse(data);
                    return new Pkg(file,Sfo.text(sfo,"TITLE_ID"),Sfo.text(sfo,"CATEGORY"),Sfo.text(sfo,"APP_VER"),content,size);
                }
            }
            throw new Problem(file.getName()+" has no param.sfo.");
        } catch (IOException | Sfo.Invalid | RuntimeException e) {
            throw new Problem(file.getName()+" cannot be read: "+e.getMessage());
        }
    }

    /** The PKGs to unpack, the game first, then the update, then add-ons. */
    static List<Pkg> plan(List<File> files) throws Problem {
        List<Pkg> games=new ArrayList<>(), updates=new ArrayList<>(), addons=new ArrayList<>();
        for (File f:files) {
            Pkg p=read(f);
            if (!MtDump.TITLE.equals(p.title)) throw new Problem(f.getName()+" is for "+p.title+", not Metaphor: ReFantazio ("+MtDump.TITLE+").");
            if ("gd".equals(p.category)) games.add(p);
            else if ("gp".equals(p.category)) updates.add(p);
            else if ("ac".equals(p.category) && MtDump.label(p.contentId)!=null) addons.add(p);
            else throw new Problem(f.getName()+" is neither the game, the update nor an add-on.");
        }
        if (games.isEmpty()) throw new Problem("The game's PKG is missing (the big one).");
        if (games.size()>1) throw new Problem("There are two game PKGs ("+games.get(0).file.getName()+", "+games.get(1).file.getName()+"): keep one.");
        if (updates.size()>1) throw new Problem("There are two update PKGs: keep the one for version 1.09.");
        Pkg top=updates.isEmpty() ? games.get(0) : updates.get(0);
        if (!Title.VERSION.equals(top.version))
            throw new Problem(updates.isEmpty() ? "The update PKG for version 1.09 is missing: the game PKG is version "+top.version+"."
                : "The update PKG is version "+top.version+"; version 1.09 is needed.");
        List<Pkg> all=new ArrayList<>(games); all.addAll(updates); all.addAll(addons);
        return all;
    }

    /** Where a PKG's files end up. */
    static File target(Pkg p,File dest,File user) {
        return "gd".equals(p.category) ? new File(dest,GAME_FOLDER) : "gp".equals(p.category) ? new File(dest,UPDATE_FOLDER)
            : MtDump.addonDir(user,MtDump.label(p.contentId));
    }
    private static File staging(Pkg p,File target) { return new File(target.getParentFile(),".unpack-"+MtDump.label(p.contentId)+"-"+p.category); }

    static boolean done(Pkg p,File target) {
        try { return new String(Files.readAllBytes(new File(target,MARK).toPath()),StandardCharsets.UTF_8).equals(p.identity()); }
        catch (IOException e) { return false; }
    }

    /** `progress <bytes done> <bytes total> <text>`. */
    interface Progress { void progress(long done,long total,String text); }

    private static final Pattern BYTES=Pattern.compile("Progress-bytes: (\\d+) (\\d+)");

    /** Unpacks one PKG to its target (skipped when done). `tool` is ps4-pkg-tool. */
    static void unpack(File tool,Pkg p,File target,Progress progress,BooleanSupplier cancelled) throws Problem, IOException {
        if (done(p,target)) return;
        File stage=staging(p,target), mark=new File(stage,MARK);
        // What is left of another PKG (or of an unknown one) is not continued.
        if (stage.exists() && !done(p,stage)) FsUtil.deleteTree(stage);
        if (!stage.isDirectory() && !stage.mkdirs()) throw new Problem("Cannot create "+stage+". Choose a folder the app may write to.");
        Files.write(mark.toPath(),p.identity().getBytes(StandardCharsets.UTF_8));
        ProcessBuilder b=new ProcessBuilder(tool.getPath(),p.file.getPath(),stage.getPath()).redirectErrorStream(true);
        b.environment().remove("LD_LIBRARY_PATH"); b.environment().remove("LD_PRELOAD");
        b.environment().put("BB_PKG_RESUME","1");
        Process process=b.start();
        Thread watch=new Thread(() -> {
            try {
                while (process.isAlive()) {
                    if (cancelled.getAsBoolean()) {
                        process.destroy();
                        if (!process.waitFor(5,TimeUnit.SECONDS)) process.destroyForcibly();
                        return;
                    }
                    Thread.sleep(200);
                }
            } catch (InterruptedException e) { process.destroyForcibly(); }
        });
        watch.setDaemon(true); watch.start();
        String last="", retail=null, noSpace=null;
        int code;
        try (BufferedReader r=new BufferedReader(new InputStreamReader(process.getInputStream(),StandardCharsets.UTF_8))) {
            long had=MtDump.bytes(stage);
            boolean checked=false;
            for (String line; (line=r.readLine())!=null;) {
                Matcher m=BYTES.matcher(line);
                if (m.matches()) {
                    long have=Long.parseLong(m.group(1)), total=Long.parseLong(m.group(2));
                    if (!checked && total>0) {
                        checked=true;
                        long need=total-had+(512L<<20), free=stage.getUsableSpace();
                        if (free<need) {
                            noSpace="Not enough free space to unpack "+p.name()+": "+(need>>20)+" MB are needed, "+(free>>20)+" MB are free.";
                            process.destroyForcibly();
                        }
                    }
                    progress.progress(have,total,"Unpacking "+p.name());
                    continue;
                }
                if (line.contains("RETAIL:")) retail=line;
                if (!line.trim().isEmpty()) last=line.trim();
            }
        } finally {
            try { code=process.waitFor(); }
            catch (InterruptedException e) { process.destroyForcibly(); Thread.currentThread().interrupt(); throw new CancellationException(); }
            watch.interrupt();
        }
        if (cancelled.getAsBoolean()) throw new CancellationException();
        if (noSpace!=null) throw new Problem(noSpace);
        if (retail!=null) {
            FsUtil.deleteTree(stage);
            throw new Problem(p.file.getName()+" is encrypted for a retail PS4 and cannot be read. This app does not decrypt it: you need the "
                +"decrypted dump of your own game (an extracted folder, or PKGs made from your dump).");
        }
        if (code!=0) throw new Problem("Unpacking "+p.name()+" failed"+(last.isEmpty() ? " (status "+code+")" : ": "+last)+". What was unpacked is kept: try again to go on.");
        File root=new File(stage,MtDump.TITLE);
        if (!root.isDirectory()) throw new Problem("The PKG tool left no "+MtDump.TITLE+" folder.");
        Files.write(new File(root,MARK).toPath(),p.identity().getBytes(StandardCharsets.UTF_8));
        FsUtil.deleteTree(target);
        if (!root.renameTo(target)) throw new Problem("Cannot write "+target);
        FsUtil.deleteTree(stage);
    }
}
