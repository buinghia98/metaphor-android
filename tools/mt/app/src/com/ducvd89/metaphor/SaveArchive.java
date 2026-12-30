// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.regex.Pattern;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** One backup of the save folder: a zip of savedata/ with a list of its files (size, checksum, time) as the LAST entry,
 *  so a cut file has no list and is refused. The times are kept: the game orders its saves by them.
 *  No Android classes (tests/mt/saves). */
final class SaveArchive {
    private SaveArchive() {}
    static final String LIST="files.txt", HEAD="metaphor-saves 1", ROOT="savedata/";
    /** What the runtime writes beside a file before renaming it over (src/runtime_file.c, runtime_savedata.c). */
    static final String TEMPORARY=".bbtmp";
    private static final long MOST=512L<<20;
    /** <user id>/<title>/... ; only this game's title. */
    private static final Pattern PATH=Pattern.compile("[0-9]+/"+Title.TITLES[0]+"(\\.memory)?(/[^/\\\\\\x00-\\x1f]+)+");

    /** Why a backup is refused; the text is for the player. */
    static final class Bad extends IOException {
        Bad(String why) { super(why); }
    }
    static final class Entry {
        final String path; final long size, time, crc;
        Entry(String path,long size,long time,long crc) { this.path=path; this.size=size; this.time=time; this.crc=crc; }
    }
    static final class Contents {
        final List<Entry> files=new ArrayList<>();
        /** Whether there is a save slot: the game's memory block alone is made at every start. */
        boolean hasSlots() { for (Entry e:files) if (slot(e.path)) return true; return false; }
        /** When the newest save was made: of the slots, else of anything. */
        long saved() {
            boolean slots=hasSlots(); long t=0;
            for (Entry e:files) if (!slots || slot(e.path)) t=Math.max(t,e.time);
            return t;
        }
        /** The same for the same bytes, whatever the times. */
        String hash() {
            try {
                MessageDigest d=MessageDigest.getInstance("SHA-256");
                for (Entry e:files) d.update((e.path+"\t"+e.size+"\t"+e.crc+"\n").getBytes("UTF-8"));
                StringBuilder s=new StringBuilder();
                for (byte b:d.digest()) s.append(String.format("%02x",b));
                return s.toString();
            } catch (NoSuchAlgorithmException | java.io.UnsupportedEncodingException e) { throw new IllegalStateException(e); }
        }
    }
    private static boolean slot(String path) { return path.split("/")[1].equals(Title.TITLES[0]); }

    static boolean valid(String path) {
        if (!PATH.matcher(path).matches()) return false;
        for (String part:path.split("/")) if (part.equals(".") || part.equals("..")) return false;
        return true;
    }

    /** The save files under dir as sorted paths, without the temporaries of a save being written. */
    static List<String> list(File dir) throws IOException {
        List<String> out=new ArrayList<>();
        walk(dir,"",out);
        Collections.sort(out);
        return out;
    }
    private static void walk(File dir,String prefix,List<String> out) throws IOException {
        if (!dir.exists()) return;
        File[] all=dir.listFiles();
        if (all==null) throw new IOException("Cannot read the save folder");
        for (File f:all) {
            String path=prefix+f.getName();
            if (f.isDirectory()) walk(f,path+"/",out);
            else if (!f.getName().endsWith(TEMPORARY) && valid(path)) out.add(path);
        }
    }

    /** Writes the backup into out (not closed) and returns what went in. */
    static Contents write(File dir,OutputStream out) throws IOException {
        Contents c=new Contents();
        ZipOutputStream zip=new ZipOutputStream(new FilterOutputStream(out) {
            @Override public void write(byte[] b,int o,int n) throws IOException { this.out.write(b,o,n); }
            @Override public void close() throws IOException { flush(); }
        });
        StringBuilder list=new StringBuilder(HEAD).append('\n');
        byte[] buffer=new byte[1<<16];
        for (String path:list(dir)) {
            File f=new File(dir,path);
            long time=f.lastModified(), size=0;
            CRC32 crc=new CRC32();
            ZipEntry z=new ZipEntry(ROOT+path); z.setTime(time);
            zip.putNextEntry(z);
            try (InputStream in=new FileInputStream(f)) {
                for (int n; (n=in.read(buffer))>0;) { zip.write(buffer,0,n); crc.update(buffer,0,n); size+=n; }
            }
            zip.closeEntry();
            c.files.add(new Entry(path,size,time,crc.getValue()));
            list.append(time).append('\t').append(size).append('\t').append(crc.getValue()).append('\t').append(path).append('\n');
        }
        zip.putNextEntry(new ZipEntry(LIST));
        zip.write(list.toString().getBytes("UTF-8"));
        zip.closeEntry();
        zip.close();
        return c;
    }

    /** Reads a backup, checks every file against its list, and writes the files into `into` (null: check only). */
    static Contents read(InputStream in,File into) throws IOException {
        Set<String> seen=new HashSet<>();
        List<Entry> got=new ArrayList<>();
        String list=null;
        long total=0;
        byte[] buffer=new byte[1<<16];
        try (ZipInputStream zip=new ZipInputStream(new BufferedInputStream(in))) {
            for (ZipEntry z; (z=zip.getNextEntry())!=null;) {
                if (z.isDirectory()) continue;
                if (z.getName().equals(LIST)) {
                    ByteArrayOutputStream text=new ByteArrayOutputStream();
                    for (int n; (n=zip.read(buffer))>0;) { text.write(buffer,0,n); if (text.size()>8<<20) throw damaged(); }
                    list=text.toString("UTF-8");
                    continue;
                }
                String path=z.getName().startsWith(ROOT) ? z.getName().substring(ROOT.length()) : null;
                if (path==null || !valid(path) || !seen.add(path)) throw new Bad("This is not a backup of this game's saves.");
                CRC32 crc=new CRC32();
                long size=0;
                File to=into==null ? null : new File(into,path);
                if (to!=null && !to.getParentFile().isDirectory() && !to.getParentFile().mkdirs()) throw new IOException("Cannot make a folder for the saves");
                try (FileOutputStream out=to==null ? null : new FileOutputStream(to)) {
                    for (int n; (n=zip.read(buffer))>0;) {
                        total+=n; size+=n;
                        if (total>MOST) throw new Bad("This file is too large to be a backup of saves.");
                        crc.update(buffer,0,n);
                        if (out!=null) out.write(buffer,0,n);
                    }
                    if (out!=null) out.getFD().sync();
                }
                got.add(new Entry(path,size,0,crc.getValue()));
            }
        } catch (java.util.zip.ZipException | java.io.EOFException | IllegalArgumentException e) { throw damaged(); }
        if (list==null) throw seen.isEmpty() ? new Bad("This is not a backup of this game's saves.") : damaged();
        String[] lines=list.split("\n");
        if (!lines[0].equals(HEAD)) throw new Bad("This backup was made by another version of the app.");
        Contents c=new Contents();
        try {
            for (int i=1;i<lines.length;++i) {
                String[] p=lines[i].split("\t",4);
                c.files.add(new Entry(p[3],Long.parseLong(p[1]),Long.parseLong(p[0]),Long.parseLong(p[2])));
            }
        } catch (RuntimeException e) { throw damaged(); }
        if (c.files.size()!=got.size()) throw damaged();
        for (Entry want:c.files) {
            boolean found=false;
            for (Entry e:got) if (e.path.equals(want.path)) { found=e.size==want.size && e.crc==want.crc; break; }
            if (!found) throw damaged();
            if (into!=null) new File(into,want.path).setLastModified(want.time);
        }
        if (c.files.isEmpty()) throw new Bad("This backup holds no saves.");
        return c;
    }
    private static Bad damaged() { return new Bad("This backup is damaged or incomplete."); }
}
