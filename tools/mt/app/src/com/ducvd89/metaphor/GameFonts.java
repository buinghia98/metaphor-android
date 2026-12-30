// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** The game's own letters for the app's pages, taken on the device from the player's own files and kept in the app's
 *  private folder; nothing of them is in the app. The game's text fonts are TrueType files in its archive; the great
 *  numerals of the date in its field screen are no font but pictures, cut out of that screen's picture pack. */
final class GameFonts {
    /** TT Jenevers (the display serif), its italic, More Pro Condensed bold, medium and medium italic, by the names the
     *  game has them under. */
    static final String[] NAMES={"a","a_italic","b","c","c_italic"};
    static final int DISPLAY=0, DISPLAY_ITALIC=1, BOLD=2, TEXT=3, TEXT_ITALIC=4;
    private static final int DAYS=10, MONTHS=12, PICTURES=DAYS+MONTHS+1, SLASH=PICTURES-1, VERSION=1;

    /** What was found: a font file or null for each of NAMES, and the numerals or null. */
    static final class Found {
        final File[] fonts=new File[NAMES.length];
        Numerals numerals;
        String missing="";
        boolean any() { for (File f:fonts) if (f!=null) return true; return numerals!=null; }
    }

    /** One picture placed for a text: from the pen on the base line. */
    static final class Placed {
        final GameArchive.Picture picture; final float x,y,w,h;
        Placed(GameArchive.Picture picture,float x,float y,float w,float h) { this.picture=picture; this.x=x; this.y=y; this.w=w; this.h=h; }
    }

    /** The date's numerals: ten digits for the day, a picture for each month, the slash between them. */
    static final class Numerals {
        private final GameArchive.Picture[] all;
        private final int[][] ink=new int[PICTURES][];          // left, top, right, bottom of what is seen
        Numerals(GameArchive.Picture[] all) throws IOException {
            this.all=all;
            for (int i=0;i<PICTURES;++i) ink[i]=ink(all[i]);
        }
        private static int[] ink(GameArchive.Picture p) throws IOException {
            int left=p.width, top=p.height, right=0, bottom=0;
            for (int y=0;y<p.height;++y) for (int x=0;x<p.width;++x) if (p.argb[y*p.width+x]>>>24>=64) {
                left=Math.min(left,x); right=Math.max(right,x+1); top=Math.min(top,y); bottom=Math.max(bottom,y+1);
            }
            if (right<=left) throw new IOException("an empty numeral");
            return new int[]{left,top,right,bottom};
        }
        /** True for the texts the game writes with these pictures: a day as "05", a month as "06.". */
        static boolean draws(String s) { return s.matches("[0-9]{2}") || s.matches("(0[1-9]|1[0-2])\\."); }
        /** The pictures for such a text at a letter size, added to `out` (null: only measured); returns the advance. */
        float place(String s,float size,List<Placed> out) {
            boolean month=s.length()==3;
            // All pictures of a set share the base line and the height, as their cells do.
            int first=month ? DAYS : 0, count=month ? MONTHS : DAYS, top=Integer.MAX_VALUE, base=0;
            for (int i=first;i<first+count;++i) { top=Math.min(top,ink[i][1]); base=Math.max(base,ink[i][3]); }
            float k=size*0.74f/(base-top), pen=0;
            if (!month) {
                for (int c=0;c<2;++c) {
                    int i=s.charAt(c)-'0';
                    pen=put(i,pen,k,base,out)+size*0.02f;
                }
                return pen;
            }
            pen=put(DAYS+Integer.parseInt(s.substring(0,2))-1,0,k,base,out);
            // The slash is taller than the month's figures and reaches below their line.
            int[] slash=ink[SLASH];
            float h=(slash[3]-slash[1])*k;
            // room after it: the page lays the month a little over the day's first figure
            return put(SLASH,pen+size*0.04f,k,slash[3]-h*0.2f/k,out)+size*0.26f;
        }
        private float put(int i,float pen,float k,float base,List<Placed> out) {
            GameArchive.Picture p=all[i];
            int[] b=ink[i];
            if (out!=null) out.add(new Placed(p,pen-b[0]*k,-base*k,p.width*k,p.height*k));
            return pen+(b[2]-b[0])*k;
        }
    }

    private static final String LANGUAGE="en/font/";
    private static final String FIELD="common/ui/ss/field.apk", FIELD_RECTS="common/ui/uv/fielduv.bin";

    /** The archives to look in, the update's first. */
    private static List<File> archives(File game,File update) {
        List<File> out=new ArrayList<>();
        if (update!=null && new File(update,"patch.cpk").isFile()) out.add(new File(update,"patch.cpk"));
        for (String name:new String[]{"initial.cpk","base.cpk"}) if (game!=null && new File(game,name).isFile()) out.add(new File(game,name));
        return out;
    }
    private static String stamp(List<File> archives) {
        StringBuilder b=new StringBuilder("v"+VERSION+"\n");
        for (File f:archives) b.append(f.getPath()).append(' ').append(f.length()).append(' ').append(f.lastModified()).append('\n');
        return b.toString();
    }

    /** From the private folder when it was filled from the same files, else read out of the game's archives and kept.
     *  Never fails: what cannot be had is left out and named in `missing`. */
    static Found load(File game,File update,File cache) {
        List<File> from=archives(game,update);
        File stampFile=new File(cache,"stamp");
        String stamp=stamp(from), kept=null;
        try { if (stampFile.isFile()) kept=new String(Files.readAllBytes(stampFile.toPath()),StandardCharsets.UTF_8); }
        catch (IOException ignored) {}
        // With the dump out of reach (a card taken out) what was kept still serves.
        if (from.isEmpty()) { Found f=kept(cache); if (!f.any()) f.missing="no game archive"; return f; }
        if (stamp.equals(kept)) return kept(cache);

        StringBuilder missing=new StringBuilder();
        List<GameArchive> open=new ArrayList<>();
        try {
            for (File f:from) try { open.add(new GameArchive(f)); } catch (IOException e) { missing.append(f.getName()+": "+e.getMessage()+"; "); }
            // Nothing readable: what was kept before stays, and the next start tries again.
            if (open.isEmpty()) { Found f=kept(cache); f.missing=missing.toString(); return f; }
            cache.mkdirs();
            stampFile.delete();
            for (String n:NAMES) new File(cache,n+".ttf").delete();
            new File(cache,"numerals.bin").delete();
            for (String n:NAMES) try {
                byte[] ttf=read(open,LANGUAGE+n+".ttf");
                if (ttf.length<12 || ttf[0]!=0 || ttf[1]!=1 || ttf[2]!=0 || ttf[3]!=0) throw new IOException(n+" is not a TrueType font");
                write(new File(cache,n+".ttf"),ttf);
            } catch (IOException | RuntimeException e) { missing.append(e.getMessage()).append("; "); }
            try { write(new File(cache,"numerals.bin"),numerals(read(open,FIELD),read(open,FIELD_RECTS))); }
            catch (IOException | RuntimeException e) { missing.append("numerals: ").append(e.getMessage()).append("; "); }
            try { write(stampFile,stamp.getBytes(StandardCharsets.UTF_8)); } catch (IOException ignored) {}
        } finally {
            for (GameArchive a:open) try { a.close(); } catch (IOException ignored) {}
        }
        Found found=kept(cache);
        found.missing=missing.toString();
        return found;
    }

    private static byte[] read(List<GameArchive> open,String name) throws IOException {
        for (GameArchive a:open) if (a.has(name)) return a.read(name);
        throw new IOException("no file "+name);
    }
    private static void write(File f,byte[] data) throws IOException {
        File part=new File(f.getPath()+".part");
        try (FileOutputStream out=new FileOutputStream(part)) { out.write(data); out.getFD().sync(); }
        if (!part.renameTo(f)) { part.delete(); throw new IOException("cannot keep "+f.getName()); }
    }

    /** The numerals' pictures cut out of the field screen's sheet, as the kept file has them. */
    private static byte[] numerals(byte[] pack,byte[] table) throws IOException {
        byte[] sheet=null;
        for (Map.Entry<String,byte[]> e:GameArchive.pack(pack).entrySet()) if (e.getKey().equals("field.dds")) sheet=e.getValue();
        if (sheet==null) throw new IOException("the field screen has no sheet");
        List<GameArchive.Rect> rects=GameArchive.rects(table);
        java.io.ByteArrayOutputStream bytes=new java.io.ByteArrayOutputStream();
        DataOutputStream out=new DataOutputStream(bytes);
        for (int i=0;i<PICTURES;++i) {
            String name="field/date_"+(i<DAYS ? String.format(java.util.Locale.ROOT,"day_%02d",i)
                : i<SLASH ? String.format(java.util.Locale.ROOT,"month_%02d",i-DAYS+1) : "month_slash");
            GameArchive.Rect rect=null;
            for (GameArchive.Rect r:rects) if (r.name.equals(name)) rect=r;
            if (rect==null) throw new IOException("no "+name);
            GameArchive.Picture p=GameArchive.cut(sheet,rect);
            out.writeInt(p.width); out.writeInt(p.height);
            for (int v:p.argb) out.writeInt(v);
        }
        return bytes.toByteArray();
    }
    private static Found kept(File cache) {
        Found found=new Found();
        for (int i=0;i<NAMES.length;++i) { File f=new File(cache,NAMES[i]+".ttf"); if (f.isFile()) found.fonts[i]=f; }
        File f=new File(cache,"numerals.bin");
        if (f.isFile()) try (DataInputStream in=new DataInputStream(new BufferedInputStream(new FileInputStream(f)))) {
            GameArchive.Picture[] all=new GameArchive.Picture[PICTURES];
            for (int i=0;i<PICTURES;++i) {
                int w=in.readInt(), h=in.readInt();
                if (w<1 || h<1 || w>1024 || h>1024) throw new IOException("bad numerals");
                int[] argb=new int[w*h];
                for (int p=0;p<argb.length;++p) argb[p]=in.readInt();
                all[i]=new GameArchive.Picture(w,h,argb);
            }
            found.numerals=new Numerals(all);
        } catch (IOException ignored) {}
        return found;
    }
}
