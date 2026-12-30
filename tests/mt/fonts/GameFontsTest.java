// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;

/** The archive, the picture pack and the numerals, all made up here: nothing of the game. */
public final class GameFontsTest {
    static int checks;
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); ++checks; }

    static byte[] ascii(String s) { return s.getBytes(StandardCharsets.US_ASCII); }
    static ByteBuffer le(int n) { return ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN); }

    /** A "@UTF" table; a column is texts (kind 10) or 8-byte numbers (kind 6), one value a row. */
    static byte[] utf(String[] names,Object[][] rows) {
        ByteArrayOutputStream text=new ByteArrayOutputStream();
        text.write(0);
        Map<String,Integer> at=new LinkedHashMap<>();
        java.util.function.Function<String,Integer> put=s -> at.computeIfAbsent(s,k -> {
            int p=text.size(); byte[] b=ascii(k); text.write(b,0,b.length); text.write(0); return p; });
        int rowSize=0;
        for (Object v:rows[0]) rowSize+=v instanceof String ? 4 : 8;
        ByteBuffer columns=ByteBuffer.allocate(5*names.length), data=ByteBuffer.allocate(rowSize*rows.length);
        for (int c=0;c<names.length;++c) columns.put((byte)(0x50|(rows[0][c] instanceof String ? 10 : 6))).putInt(put.apply(names[c]));
        for (Object[] row:rows) for (Object v:row) if (v instanceof String) data.putInt(put.apply((String)v)); else data.putLong((Long)v);
        int rowsAt=32+columns.capacity(), textAt=rowsAt+data.capacity();
        ByteBuffer t=ByteBuffer.allocate(textAt+text.size());
        t.put(ascii("@UTF")).putInt(t.capacity()-8).putShort((short)0).putShort((short)(rowsAt-8)).putInt(textAt-8);
        t.position(24);
        t.putShort((short)names.length).putShort((short)rowSize).putInt(rows.length);
        t.put(columns.array()).put(data.array()).put(text.toByteArray());
        return t.array();
    }
    static byte[] scrambled(byte[] d) {
        byte[] o=d.clone();
        for (int i=0,w=0x5f;i<o.length;++i,w=w*0x15&255) o[i]^=(byte)w;
        return o;
    }
    static byte[] chunk(String magic,byte[] table) {
        ByteBuffer b=le(16+table.length);
        b.put(ascii(magic)).putInt(0).putLong(table.length).put(table);
        return b.array();
    }
    /** CRI's packing with literals only, but for one run of the last 60 bytes before the open part when they repeat. */
    static byte[] packed(byte[] plain) {
        StringBuilder bits=new StringBuilder();
        for (int i=plain.length-1;i>=256;--i) bits.append('0').append(Integer.toBinaryString(256|(plain[i]&255)).substring(1));
        while (bits.length()%8!=0) bits.append('0');
        int n=bits.length()/8;
        ByteBuffer b=le(16+n+256);
        b.put(ascii("CRILAYLA")).putInt(plain.length-256).putInt(n);
        for (int i=n-1;i>=0;--i) b.put((byte)Integer.parseInt(bits.substring(8*i,8*i+8),2));
        b.put(plain,0,256);
        return b.array();
    }
    /** An archive as the game's: tables at 2048 boundaries, scrambled or not; names ending in "!" are stored packed. */
    static byte[] cpk(Map<String,byte[]> files,boolean scramble) {
        List<Object[]> rows=new ArrayList<>();
        ByteArrayOutputStream body=new ByteArrayOutputStream();
        for (Map.Entry<String,byte[]> f:files.entrySet()) {
            boolean pack=f.getKey().endsWith("!");
            String name=pack ? f.getKey().substring(0,f.getKey().length()-1) : f.getKey();
            byte[] held=pack ? packed(f.getValue()) : f.getValue();
            int slash=name.lastIndexOf('/');
            rows.add(new Object[]{name.substring(0,slash),name.substring(slash+1),(long)held.length,(long)f.getValue().length,(long)body.size()});
            body.write(held,0,held.length);
        }
        String[] names={"DirName","FileName","FileSize","ExtractSize","FileOffset"};
        byte[] toc=utf(names,rows.toArray(new Object[0][]));
        long tocAt=2048, content=tocAt+16+toc.length;
        // the offsets count from the table of contents, so the bytes' places are moved past it
        for (Object[] r:rows) r[4]=(Long)r[4]+content-tocAt;
        toc=utf(names,rows.toArray(new Object[0][]));
        byte[] head=utf(new String[]{"TocOffset","ContentOffset"},new Object[][]{{tocAt,content}});
        if (scramble) { toc=scrambled(toc); head=scrambled(head); }
        ByteBuffer out=ByteBuffer.allocate((int)content+body.size());
        out.put(chunk("CPK ",head));
        out.position((int)tocAt);
        out.put(chunk("TOC ",toc));
        out.put(body.toByteArray());
        return out.array();
    }

    static byte[] lz4Literals(byte[] d) {
        ByteArrayOutputStream o=new ByteArrayOutputStream();
        o.write(Math.min(15,d.length)<<4);
        if (d.length>=15) { int rest=d.length-15; while (rest>=255) { o.write(255); rest-=255; } o.write(rest); }
        o.write(d,0,d.length);
        return o.toByteArray();
    }
    static byte[] pack(String name,byte[] body) {
        byte[] small=lz4Literals(body);
        ByteBuffer z=le(48+small.length);
        z.put(ascii("ZZZ0"));
        z.putInt(12,body.length).putInt(32,small.length).putInt(36,48);
        z.position(48); z.put(small);
        ByteBuffer b=le(16+288+z.capacity());
        b.put(ascii("PACK")).putInt(8,1);
        b.position(16); b.put(ascii(name));
        b.putInt(16+256,z.capacity()).putInt(16+280,16+288);
        b.position(16+288); b.put(z.array());
        return b.array();
    }
    /** A BC7 block of mode 6 with one colour: opaque white, or nothing. */
    static void block(ByteBuffer b,boolean white) {
        long low=1L<<6, high=0;
        if (white) {
            for (int i=0;i<8;++i) low|=0x7fL<<(7+7*i);     // bit 63 is the first low bit
            low|=1L<<63; high=1;
        }
        b.putLong(low).putLong(high);
    }
    static final int CELLS=23, CELL=8;
    static byte[] sheet() {
        ByteBuffer b=le(148+CELLS*2*2*16);
        b.put(ascii("DDS "));
        b.putInt(12,CELL).putInt(16,CELLS*CELL).putInt(128,98);
        b.position(84); b.put(ascii("DX10"));
        b.position(148);
        for (int row=0;row<2;++row) for (int c=0;c<CELLS;++c) { block(b,true); block(b,false); }
        return b.array();
    }
    static byte[] rects() {
        List<String> names=new ArrayList<>();
        for (int i=0;i<10;++i) names.add("field/date_day_0"+i);
        for (int i=1;i<=12;++i) names.add(String.format("field/date_month_%02d",i));
        names.add("field/date_month_slash");
        ByteArrayOutputStream body=new ByteArrayOutputStream();
        ByteBuffer head=le(8+4*CELLS);
        head.putInt(CELLS+2).putInt(CELLS);
        for (int i=0;i<CELLS;++i) {
            head.putInt(body.size());
            float l=i/(float)CELLS, r=(i+1)/(float)CELLS;
            ByteBuffer e=le(32+names.get(i).length()+1);
            for (float v:new float[]{l,0, l,1, r,0, r,1}) e.putFloat(v);
            e.put(ascii(names.get(i)));
            body.write(e.array(),0,e.capacity());
        }
        ByteArrayOutputStream o=new ByteArrayOutputStream();
        o.write(head.array(),0,head.capacity());
        byte[] rest=body.toByteArray();
        o.write(rest,0,rest.length);
        return o.toByteArray();
    }
    static byte[] ttf(int seed,int size) {
        byte[] d=new byte[size];
        new Random(seed).nextBytes(d);
        d[0]=0; d[1]=1; d[2]=0; d[3]=0;
        return d;
    }
    interface Call { void run() throws IOException; }
    static boolean fails(Call c) { try { c.run(); return false; } catch (IOException e) { return true; } }

    public static void main(String[] args) throws Exception {
        File work=new File(args[0]), game=new File(work,"game"), update=new File(work,"update"), cache=new File(work,"cache");
        game.mkdirs(); update.mkdirs();

        // ---- the pieces
        byte[] repeat=new byte[256+3+10];
        for (int i=0;i<256;++i) repeat[i]=(byte)i;
        check(Arrays.equals(GameArchive.unpack(packed(ttf(1,600)),600),ttf(1,600)),"packed literals");
        StringBuilder run=new StringBuilder();
        for (char c:new char[]{'z','y','x'}) run.append('0').append(Integer.toBinaryString(256|c).substring(1));
        run.append('1').append("0000000000000").append("11").append("111").append("11111").append("00000110");
        while (run.length()%8!=0) run.append('0');
        ByteBuffer p=le(16+run.length()/8+256);
        p.put(ascii("CRILAYLA")).putInt(53).putInt(run.length()/8);
        for (int i=run.length()/8-1;i>=0;--i) p.put((byte)Integer.parseInt(run.substring(8*i,8*i+8),2));
        byte[] out=GameArchive.unpack(p.array(),309);
        check(out[308]=='z' && out[306]=='x' && out[256+2]==out[256+5],"a packed run");
        byte[] broken=p.array();
        for (int n=0;n<broken.length;++n) { byte[] cut=Arrays.copyOf(broken,n); check(fails(() -> GameArchive.unpack(cut,309)),"cut packed "+n); }
        byte[] lz={0x32,'a','b','c',3,0};      // three letters, then six from three back
        check(new String(GameArchive.lz4(lz,0,lz.length,9),"US-ASCII").equals("abcabcabc"),"lz4 match");
        check(fails(() -> GameArchive.lz4(lz,0,lz.length,8)) && fails(() -> GameArchive.lz4(lz,0,5,9)),"lz4 bad");
        int[] points=new int[16];
        GameBc7.decode(new byte[16],0,points);
        check(points[0]==0,"a reserved block");
        Random random=new Random(7);
        byte[] noise=new byte[16];
        for (int i=0;i<100000;++i) { random.nextBytes(noise); GameBc7.decode(noise,0,points); }

        // ---- the archives: the text fonts scrambled as the PS4's, one packed; the update's goes first
        Map<String,byte[]> files=new LinkedHashMap<>();
        for (int i=0;i<GameFonts.NAMES.length;++i) files.put("en/font/"+GameFonts.NAMES[i]+".ttf"+(i==0 ? "!" : ""),ttf(10+i,700+i));
        files.put("common/ui/ss/field.apk",pack("field.dds",sheet()));
        files.put("common/ui/uv/fielduv.bin!",pad(rects()));
        Files.write(new File(game,"initial.cpk").toPath(),cpk(files,true));
        Map<String,byte[]> patch=new LinkedHashMap<>();
        patch.put("EN/Font/c.ttf",ttf(99,400));
        Files.write(new File(update,"patch.cpk").toPath(),cpk(patch,false));

        GameFonts.Found f=GameFonts.load(game,update,cache);
        check(f.missing.isEmpty(),"nothing missing: "+f.missing);
        check(Arrays.equals(Files.readAllBytes(f.fonts[0].toPath()),ttf(10,700)),"the packed font");
        check(Arrays.equals(Files.readAllBytes(f.fonts[GameFonts.TEXT].toPath()),ttf(99,400)),"the update's file first");
        check(f.numerals!=null,"numerals");

        // ---- the numerals
        check(GameFonts.Numerals.draws("07") && GameFonts.Numerals.draws("12.") && !GameFonts.Numerals.draws("13.")
            && !GameFonts.Numerals.draws("7") && !GameFonts.Numerals.draws("Memorandum") && !GameFonts.Numerals.draws("00."),"which texts");
        List<GameFonts.Placed> placed=new ArrayList<>();
        float w=f.numerals.place("07",100,placed);
        check(placed.size()==2 && w==f.numerals.place("07",100,null),"a day: two pictures, measured the same");
        GameFonts.Placed one=placed.get(0);
        check(Math.abs(one.h-74)<0.01f && Math.abs(one.y+74)<0.01f && Math.abs(one.w-74)<0.01f && Math.abs(w-78)<0.01f,"size "+one.h+" "+w);
        check(one.picture.argb[0]==0xffffffff && one.picture.argb[7]==0,"the cell cut out");
        placed.clear();
        check(f.numerals.place("06.",50,placed)>0 && placed.size()==2,"a month with its slash");

        // ---- kept, and what goes wrong
        File keptFont=f.fonts[1];
        long when=keptFont.lastModified();
        keptFont.setLastModified(when-10000);
        check(GameFonts.load(game,update,cache).fonts[1].lastModified()<when,"the same archives: not read again");
        check(GameFonts.load(null,null,cache).numerals!=null,"the dump out of reach: what was kept");
        files.remove("en/font/b.ttf");
        files.remove("common/ui/ss/field.apk");
        files.put("en/font/a_italic.ttf",ascii("not a font at all"));
        Files.write(new File(game,"initial.cpk").toPath(),cpk(files,true));
        f=GameFonts.load(game,null,cache);
        check(f.fonts[0]!=null && f.fonts[GameFonts.BOLD]==null && f.fonts[GameFonts.DISPLAY_ITALIC]==null && f.numerals==null,"the rest is left out");
        check(f.missing.contains("b.ttf") && f.missing.contains("numerals"),"and named: "+f.missing);
        Files.write(new File(game,"initial.cpk").toPath(),ascii("rubbish"));
        f=GameFonts.load(game,null,cache);
        check(f.fonts[0]!=null && !f.missing.isEmpty(),"an unreadable archive keeps what was there");
        f=GameFonts.load(new File(work,"nowhere"),null,new File(work,"none"));
        check(!f.any() && !f.missing.isEmpty(),"no archive");
        byte[] whole=cpk(files,true);
        File bad=new File(work,"bad.cpk");
        for (int i=0;i<600;++i) {
            byte[] d=whole.clone();
            for (int k=0;k<3;++k) { int at=random.nextInt(d.length); if (k==0) at=random.nextInt(2048+200); d[Math.min(at,d.length-1)]^=(byte)(1+random.nextInt(255)); }
            if (i%3==0) d=Arrays.copyOf(d,random.nextInt(d.length));
            Files.write(bad.toPath(),d);
            try (GameArchive a=new GameArchive(bad)) { for (String n:files.keySet()) try { a.read(n.replace("!","")); } catch (IOException ignored) {} }
            catch (IOException ignored) {}
            ++checks;
        }
        byte[] packBytes=pack("field.dds",sheet()), table=rects();
        for (int i=0;i<600;++i) {
            byte[] d=packBytes.clone(), t=table.clone();
            d[random.nextInt(400)]^=(byte)(1+random.nextInt(255)); t[random.nextInt(t.length)]^=(byte)(1+random.nextInt(255));
            try { for (byte[] b:GameArchive.pack(d).values()) for (GameArchive.Rect r:GameArchive.rects(t)) GameArchive.cut(b,r); }
            catch (IOException ignored) {}
            ++checks;
        }
        System.out.println("PASS: game fonts ("+checks+" checks)");
    }
    /** A packed file has 256 open bytes first, so a short one is filled up. */
    static byte[] pad(byte[] d) { return d.length>=264 ? d : Arrays.copyOf(d,264); }
}
