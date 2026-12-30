// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import com.ducvd89.metaphor.UpdateProblem.Why;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

/** An update's file in a folder of its own: "update.part" while it comes, "update.apk" once its size and SHA-256 are the
 *  release's, and "update.txt", which release they are of. A download that stopped goes on where it stopped; one of another
 *  release is deleted. A file is only ever handed out checked. From the owner's P3R port (update/download.rs).
 *  No Android classes (tests/mt/update). */
final class UpdateDownload {
    /** Android copies the whole file when it installs: that room, and this much more. */
    static final long MARGIN=64L<<20;
    private static final int REDIRECTS=5, TRIES=4;

    /** One HTTP answer, its redirects not followed. */
    interface Answer extends java.io.Closeable {
        int code();
        String header(String name);
        /** -1 at the end. */
        int read(byte[] into) throws UpdateProblem;
        @Override void close();
    }
    interface Web { Answer get(String url,long from,String etag) throws UpdateProblem; }
    interface Device {
        long free();
        /** Fails when this network may not be used; asked before each connection. */
        void network() throws UpdateProblem;
        void sleep(long ms);
        boolean stopped();
        void progress(long done,long total);
    }

    private final File dir, part, apk, meta;
    private final UpdateRules.Offer want;
    private final String repo;
    private final Web web;
    private final Device device;

    UpdateDownload(File dir,UpdateRules.Offer want,String repo,Web web,Device device) {
        this.dir=dir; this.want=want; this.repo=repo; this.web=web; this.device=device;
        part=new File(dir,"update.part"); apk=new File(dir,"update.apk"); meta=new File(dir,"update.txt");
    }

    /** The whole file is there (its bytes are checked by run and verify). */
    static boolean ready(File dir,UpdateRules.Offer want) {
        UpdateDownload d=new UpdateDownload(dir,want,"",null,null);
        return want.same(d.kept()) && d.apk.length()==want.size;
    }
    static void clear(File dir) { File[] all=dir.listFiles(); if (all!=null) for (File f:all) f.delete(); }

    private String[] record() {
        try { String s=SafeWrite.readText(meta); return s==null ? new String[]{"",""} : (s+"\n").split("\n",-1); }
        catch (IOException e) { return new String[]{"",""}; }
    }
    private UpdateRules.Offer kept() { return UpdateRules.Offer.of(record()[0]); }
    private String etag() { String e=record()[1]; return e.isEmpty() ? null : e; }
    private void write(String etag) throws UpdateProblem {
        try { SafeWrite.write(meta,want.text()+"\n"+(etag==null || etag.startsWith("W/") ? "" : etag.replaceAll("[\r\n]"," "))+"\n"); }
        catch (IOException e) { throw full(e); }
    }
    private static UpdateProblem full(IOException e) {
        String m=String.valueOf(e.getMessage());
        return new UpdateProblem(m.contains("ENOSPC") || m.contains("No space") ? Why.SPACE : Why.WRITE,m);
    }

    /** The release's file, downloaded and checked; what is there already is used. */
    File run() throws UpdateProblem {
        if (!UpdateRules.first(want.url,repo)) throw new UpdateProblem(Why.HOST,UpdateRules.plain(want.url));
        if (want.size<=0 || want.size>UpdateRules.LARGEST) throw new UpdateProblem(Why.BIG,want.size+" bytes");
        if (!dir.isDirectory() && !dir.mkdirs()) throw new UpdateProblem(Why.WRITE,"cannot make "+dir);
        if (!want.same(kept())) clear(dir);
        if (apk.isFile()) {
            if (apk.length()==want.size && want.sha256.equals(hash(apk))) return apk;
            apk.delete();
        }
        if (part.length()>want.size) part.delete();
        long need=want.size-part.length()+want.size+MARGIN;
        if (device.free()<need) throw new UpdateProblem(Why.SPACE,"needs "+need);
        write(etag());
        // Bytes of an earlier run: a wrong checksum may be theirs, so the whole file is asked for once more.
        boolean resumed=part.length()>0;
        while (true) {
            fetch();
            if (want.sha256.equals(hash(part))) break;
            part.delete(); write(null);
            if (!resumed) { clear(dir); throw new UpdateProblem(Why.MISMATCH,"another SHA-256"); }
            resumed=false;
        }
        if (!part.renameTo(apk)) throw new UpdateProblem(Why.WRITE,"cannot rename");
        return apk;
    }
    /** Read again just before it goes to the installer: a file that was checked may have changed since. */
    static File verify(File dir,UpdateRules.Offer want) throws UpdateProblem {
        File apk=new File(dir,"update.apk");
        if (!ready(dir,want) || !want.sha256.equals(hash(apk))) { clear(dir); throw new UpdateProblem(Why.MISMATCH,"changed since it was checked"); }
        return apk;
    }

    private void stop() throws UpdateProblem { if (device.stopped()) throw new UpdateProblem(Why.STOPPED,""); }
    private void fetch() throws UpdateProblem {
        long most=part.length();
        for (int tries=0;part.length()<want.size;) {
            stop();
            device.network();
            if (tries>0) { device.sleep(1000L<<(tries-1)); stop(); }
            UpdateProblem last;
            try { once(); last=new UpdateProblem(Why.SLOW,"the answer ended at "+part.length()+" of "+want.size); }
            catch (UpdateProblem e) {
                if (e.why!=Why.SERVER && e.why!=Why.SLOW && e.why!=Why.OFFLINE) throw e;
                last=e;
            }
            if (part.length()>=want.size) break;
            // Only tries that bring nothing new count.
            tries=part.length()>most ? 1 : tries+1;
            most=Math.max(most,part.length());
            if (tries>=TRIES) throw last;
        }
        if (part.length()!=want.size) throw new UpdateProblem(Why.MISMATCH,part.length()+" bytes of "+want.size);
    }
    /** One connection: the redirects, then the body into the part. */
    private void once() throws UpdateProblem {
        long from=part.length();
        String url=want.url, etag=etag();
        for (int hop=0;hop<=REDIRECTS;++hop) {
            if (!UpdateRules.allowed(url,repo)) throw new UpdateProblem(Why.HOST,UpdateRules.plain(url));
            try (Answer a=web.get(url,from,from>0 ? etag : null)) {
                int code=a.code();
                if (code==301 || code==302 || code==303 || code==307 || code==308) {
                    url=UpdateRules.resolve(url,a.header("Location"));
                    if (url==null) throw new UpdateProblem(Why.HOST,"a location that is no address");
                    continue;
                }
                if (code==416 && from>0) { again(); return; }
                if (code==403 || code==429) throw new UpdateProblem(Why.BUSY,"HTTP "+code);
                if (code==404 || code==410) throw new UpdateProblem(Why.GONE,"HTTP "+code);
                if (code!=200 && code!=206) throw new UpdateProblem(Why.SERVER,"HTTP "+code);
                String type=a.header("Content-Type");
                if (type!=null && type.toLowerCase(java.util.Locale.ROOT).startsWith("text/html")) throw new UpdateProblem(Why.HOST,"a page, not a file");
                if (code==206) {
                    String range=a.header("Content-Range");
                    // Another part, or of another file: from the start.
                    if (range==null || !range.trim().startsWith("bytes "+from+"-") || !range.trim().endsWith("/"+want.size)) { again(); return; }
                } else from=0;
                String tag=a.header("ETag");
                if (tag==null ? etag!=null : !tag.equals(etag)) write(tag);
                copy(a,from);
                return;
            }
        }
        throw new UpdateProblem(Why.SERVER,"too many redirects");
    }
    private void again() throws UpdateProblem { part.delete(); write(null); }
    private void copy(Answer a,long from) throws UpdateProblem {
        long done=from, shown=from;
        byte[] b=new byte[1<<16];
        device.progress(done,want.size);
        boolean over=false;
        try (FileOutputStream out=new FileOutputStream(part,from>0)) {
            try {
                for (int n; (n=a.read(b))>0;) {
                    stop();
                    if (done+n>want.size) { over=true; break; }
                    out.write(b,0,n); done+=n;
                    if (done-shown>=256<<10) { shown=done; device.progress(done,want.size); }
                }
            } finally { out.getFD().sync(); }
        } catch (UpdateProblem e) { throw e; }
        catch (IOException e) { throw full(e); }
        if (over) { part.delete(); throw new UpdateProblem(Why.MISMATCH,"more than "+want.size+" bytes"); }
        device.progress(done,want.size);
    }

    static String hash(File f) {
        try (InputStream in=new FileInputStream(f)) {
            MessageDigest d=MessageDigest.getInstance("SHA-256");
            byte[] b=new byte[1<<16];
            for (int n; (n=in.read(b))>0;) d.update(b,0,n);
            StringBuilder s=new StringBuilder();
            for (byte x:d.digest()) s.append(Character.forDigit(x>>4&15,16)).append(Character.forDigit(x&15,16));
            return s.toString();
        } catch (IOException e) { return ""; }
        catch (NoSuchAlgorithmException e) { throw new IllegalStateException(e); }
    }
}
