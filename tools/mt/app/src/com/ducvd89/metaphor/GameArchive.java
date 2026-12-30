// SPDX-License-Identifier: GPL-3.0-or-later
// The formats follow the owner's own Metaphor readers (CRI archive, picture pack, rectangle table).
package com.ducvd89.metaphor;

import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/** The game's own archive (CRI CPK) and the few things in it the app's pages need. No Android classes: the test on the
 *  computer reads made-up files with it. Every bad byte is an IOException. Nothing is decrypted: the PS4 archives'
 *  tables are only scrambled with the fixed pattern CRI's tools use for every archive. */
final class GameArchive implements Closeable {
    private static final int TABLE_MOST=32<<20, FILE_MOST=32<<20;
    private final RandomAccessFile file;
    private final Map<String,long[]> files=new HashMap<>();          // name in lower case: place, held, size

    GameArchive(File f) throws IOException {
        file=new RandomAccessFile(f,"r");
        boolean ok=false;
        try {
            Table head=table(0,"CPK ");
            long toc=head.number(0,"TocOffset"), base=Math.min(toc,head.number(0,"ContentOffset"));
            Table t=table(toc,"TOC ");
            for (int r=0;r<t.rows;++r)
                files.put((t.text(r,"DirName")+"/"+t.text(r,"FileName")).toLowerCase(Locale.ROOT),
                    new long[]{base+t.number(r,"FileOffset"),t.number(r,"FileSize"),t.number(r,"ExtractSize")});
            ok=true;
        } catch (RuntimeException e) { throw new IOException("not a readable archive",e); }
        finally { if (!ok) file.close(); }
    }
    @Override public void close() throws IOException { file.close(); }
    boolean has(String name) { return files.containsKey(name.toLowerCase(Locale.ROOT)); }

    byte[] read(String name) throws IOException {
        long[] e=files.get(name.toLowerCase(Locale.ROOT));
        if (e==null) throw new IOException("no file "+name);
        if (e[1]<0 || e[1]>FILE_MOST || e[2]<0 || e[2]>FILE_MOST) throw new IOException(name+" is too large");
        byte[] held=bytes(e[0],(int)e[1]);
        return e[1]==e[2] ? held : unpack(held,(int)e[2]);
    }
    private byte[] bytes(long at,int n) throws IOException {
        if (at<0 || at>file.length()-n) throw new IOException("the archive ends early");
        byte[] b=new byte[n];
        file.seek(at); file.readFully(b);
        return b;
    }

    /** A CRI "@UTF" table: big-endian, a value per column that is absent, shared by all rows, or a row's own. */
    private static final class Table {
        final ByteBuffer d; final int rows, rowSize, rowsAt, textAt;
        final Map<String,int[]> columns=new HashMap<>();             // kind, place, shared
        Table(byte[] data) throws IOException {
            if (data.length<32) throw new IOException("a table that ends early");
            if (data[0]!='@') { int with=0x5f; for (int i=0;i<data.length;++i) { data[i]^=(byte)with; with=with*0x15&255; } }
            if (data[0]!='@' || data[1]!='U' || data[2]!='T' || data[3]!='F') throw new IOException("the archive's table is not readable");
            d=ByteBuffer.wrap(data);
            rowsAt=(d.getShort(10)&0xffff)+8; textAt=d.getInt(12)+8;
            int count=d.getShort(24)&0xffff;
            rowSize=d.getShort(26)&0xffff; rows=d.getInt(28);
            if (rows<0 || rows>1<<20) throw new IOException("an impossible table");
            for (int i=0,q=32,inRow=0;i<count;++i) {
                int flags=d.get(q)&255, kind=flags&15;
                String name=string(d.getInt(q+1));
                q+=5;
                if (flags>>4==3 || flags>>4==7) { columns.put(name,new int[]{kind,q,1}); q+=width(kind); }
                else if (flags>>4==5) { columns.put(name,new int[]{kind,inRow,0}); inRow+=width(kind); }
            }
        }
        static int width(int kind) throws IOException {
            if (kind<=1) return 1;
            if (kind<=3) return 2;
            if (kind<=5 || kind==8 || kind==10) return 4;
            if (kind<=11) return 8;
            throw new IOException("column kind "+kind);
        }
        private String string(int at) throws IOException {
            int from=textAt+at, to=from;
            if (at<0 || from<0 || from>=d.limit()) throw new IOException("a name is outside the table");
            while (to<d.limit() && d.get(to)!=0) ++to;
            return new String(d.array(),from,to-from,StandardCharsets.UTF_8);
        }
        private long value(int row,int[] c) throws IOException {
            int at=c[2]!=0 ? c[1] : rowsAt+row*rowSize+c[1], n=width(c[0]);
            long v=0;
            for (int i=0;i<n;++i) v=v<<8|(d.get(at+i)&255);
            return v;
        }
        private int[] column(String name) throws IOException {
            int[] c=columns.get(name);
            if (c==null) throw new IOException("the table has no "+name);
            return c;
        }
        long number(int row,String name) throws IOException {
            int[] c=column(name);
            if (c[0]>7) throw new IOException(name+" is not a number");
            return value(row,c);
        }
        String text(int row,String name) throws IOException {
            int[] c=column(name);
            if (c[0]!=10) throw new IOException(name+" is not a text");
            return string((int)value(row,c));
        }
    }
    private Table table(long at,String magic) throws IOException {
        byte[] head=bytes(at,16);
        long size=le(head).getLong(8);
        if (!new String(head,0,4,StandardCharsets.US_ASCII).equals(magic) || size<0 || size>TABLE_MOST) throw new IOException("not the expected archive");
        return new Table(bytes(at+16,(int)size));
    }
    private static ByteBuffer le(byte[] d) { return ByteBuffer.wrap(d).order(ByteOrder.LITTLE_ENDIAN); }

    /** CRI's packing: "CRILAYLA", the size without the first 256 bytes, the packed length, the packed part, then those
     *  256 bytes. The packed part is read as bits from its end backwards and gives the file from its end backwards. */
    static byte[] unpack(byte[] d,int size) throws IOException {
        if (d.length<16 || !new String(d,0,8,StandardCharsets.US_ASCII).equals("CRILAYLA")) throw new IOException("packed in an unknown way");
        int rest=le(d).getInt(8), packed=le(d).getInt(12);
        if (rest<0 || size<256 || rest!=size-256 || packed<0 || packed>d.length-16-256) throw new IOException("a packed file is not whole");
        byte[] out=new byte[size];
        System.arraycopy(d,16+packed,out,0,256);
        Bits bits=new Bits(d,16,16+packed);
        for (int to=size;to>256;) {
            if (bits.take(1)==0) { out[--to]=(byte)bits.take(8); continue; }
            int far=bits.take(13)+3, run=3;
            for (int step=0;;++step) {
                int width=step==0 ? 2 : step==1 ? 3 : step==2 ? 5 : 8, more=bits.take(width);
                run+=more;
                if (more!=(1<<width)-1 || run>size) break;
            }
            if (run>to-256 || to-1+far>=size) throw new IOException("a packed file points outside itself");
            for (int i=0;i<run;++i) { --to; out[to]=out[to+far]; }
        }
        return out;
    }
    private static final class Bits {
        final byte[] d; final int from; int next, held, have;
        Bits(byte[] d,int from,int end) { this.d=d; this.from=from; next=end; }
        int take(int n) throws IOException {
            while (have<n) {
                if (next<=from) throw new IOException("a packed file ends early");
                held=held<<8|(d[--next]&255); have+=8;
            }
            have-=n;
            return held>>have&((1<<n)-1);
        }
    }

    /** An LZ4 block that unpacks to exactly `size` bytes. */
    static byte[] lz4(byte[] d,int from,int length,int size) throws IOException {
        if (from<0 || length<0 || from>d.length-length || size<0 || size>FILE_MOST) throw new IOException("packed data that ends early");
        byte[] out=new byte[size];
        int q=from, end=from+length, n=0;
        try {
            while (q<end) {
                int token=d[q++]&255, run=token>>4;
                if (run==15) { int more; do { more=d[q++]&255; run+=more; } while (more==255 && run<=size); }
                if (run>end-q || run>size-n) throw new IOException("packed data of another size than said");
                System.arraycopy(d,q,out,n,run); q+=run; n+=run;
                if (q>=end) break;
                if (end-q<2) throw new IOException("packed data that ends early");
                int back=(d[q]&255)|(d[q+1]&255)<<8;
                q+=2;
                int copy=(token&15)+4;
                if ((token&15)==15) { int more; do { more=d[q++]&255; copy+=more; } while (more==255 && copy<=size); }
                if (back==0 || back>n || copy>size-n) throw new IOException("packed data of another size than said");
                for (int i=0;i<copy;++i,++n) out[n]=out[n-back];
            }
            if (q>end) throw new IOException("packed data that ends early");
        } catch (IndexOutOfBoundsException e) { throw new IOException("packed data that ends early",e); }
        if (n!=size) throw new IOException("packed data of another size than said");
        return out;
    }

    /** The files of a picture pack ("PACK"), unpacked: a 16-byte head, then 288 bytes a file (name, size at 256, place
     *  at 280). A "ZZZ0" body has its unpacked size at 12, packed size at 32 and the data's start at 36. */
    static Map<String,byte[]> pack(byte[] d) throws IOException {
        if (d.length<16 || !new String(d,0,4,StandardCharsets.US_ASCII).equals("PACK")) throw new IOException("not a picture pack");
        ByteBuffer b=le(d);
        int count=b.getInt(8);
        if (count<0 || count>(d.length-16)/288) throw new IOException("too many files");
        Map<String,byte[]> out=new LinkedHashMap<>();
        for (int i=0;i<count;++i) {
            int at=16+288*i, size=b.getInt(at+256), from=b.getInt(at+280), end=at;
            if (size<0 || from<0 || from>d.length-size) throw new IOException("a file of the pack ends early");
            while (end<at+256 && d[end]!=0) ++end;
            byte[] body=java.util.Arrays.copyOfRange(d,from,from+size);
            if (body.length>=40 && body[0]=='Z' && body[1]=='Z' && body[2]=='Z' && body[3]=='0') {
                ByteBuffer z=le(body);
                body=lz4(body,z.getInt(36),z.getInt(32),z.getInt(12));
            }
            out.put(new String(d,at,end-at,StandardCharsets.UTF_8),body);
        }
        return out;
    }

    /** A named rectangle of a picture, in parts of it: left, top, right, bottom. */
    static final class Rect {
        final String name; final float left, top, right, bottom;
        Rect(String name,float left,float top,float right,float bottom) { this.name=name; this.left=left; this.top=top; this.right=right; this.bottom=bottom; }
    }
    /** "ui/uv/*.bin": count+2, count, a place for each (from this table's end), then 8 numbers and a name. */
    static List<Rect> rects(byte[] d) throws IOException {
        ByteBuffer b=le(d);
        if (d.length<8) throw new IOException("not a table of rectangles");
        int count=b.getInt(4);
        if (count<0 || count>d.length/37 || b.getInt(0)!=count+2) throw new IOException("not a table of rectangles");
        List<Rect> out=new ArrayList<>();
        for (int i=0;i<count;++i) {
            long at=8+4L*count+b.getInt(8+4*i);
            if (at<0 || at>d.length-33) throw new IOException("a rectangle past the end");
            int a=(int)at, end=a+32;
            while (end<d.length && d[end]!=0) ++end;
            out.add(new Rect(new String(d,a+32,end-a-32,StandardCharsets.UTF_8),b.getFloat(a),b.getFloat(a+4),b.getFloat(a+24),b.getFloat(a+28)));
        }
        return out;
    }

    /** A part of a picture: red, green, blue, alpha as ARGB ints. */
    static final class Picture {
        final int width, height; final int[] argb;
        Picture(int width,int height,int[] argb) { this.width=width; this.height=height; this.argb=argb; }
    }
    /** The rectangle cut out of a BC7 "DDS" picture (DX10 head); only its own blocks are decoded. */
    static Picture cut(byte[] dds,Rect r) throws IOException {
        if (dds.length<148 || dds[0]!='D' || dds[1]!='D' || dds[2]!='S' || dds[84]!='D' || dds[85]!='X' || dds[86]!='1' || dds[87]!='0') throw new IOException("not a BC7 picture");
        ByteBuffer b=le(dds);
        int height=b.getInt(12), width=b.getInt(16), format=b.getInt(128);
        if (format!=98 && format!=99 || width<1 || height<1 || width>8192 || height>8192) throw new IOException("not a BC7 picture");
        int across=(width+3)/4;
        if ((long)across*((height+3)/4)*16>dds.length-148) throw new IOException("a picture that ends early");
        int x0=Math.round(r.left*width), y0=Math.round(r.top*height), x1=Math.round(r.right*width), y1=Math.round(r.bottom*height);
        if (!(x0>=0 && y0>=0 && x1>x0 && y1>y0 && x1<=width && y1<=height && x1-x0<=1024 && y1-y0<=1024)) throw new IOException("a rectangle outside its picture");
        int[] out=new int[(x1-x0)*(y1-y0)], block=new int[16];
        for (int by=y0/4;by*4<y1;++by) for (int bx=x0/4;bx*4<x1;++bx) {
            GameBc7.decode(dds,148+(by*across+bx)*16,block);
            for (int p=0;p<16;++p) {
                int x=bx*4+p%4, y=by*4+p/4;
                if (x>=x0 && x<x1 && y>=y0 && y<y1) out[(y-y0)*(x1-x0)+x-x0]=block[p];
            }
        }
        return new Picture(x1-x0,y1-y0,out);
    }
}
