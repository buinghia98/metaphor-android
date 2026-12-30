// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import com.ducvd89.metaphor.UpdateProblem.Why;
import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;

/** Desktop test of the app's update: versions, the list of releases, the addresses, and the download with a made-up GitHub
 *  (nothing goes to the network). */
public final class UpdateTest {
    static int checks, failed;
    static void check(boolean ok,String what) { ++checks; if (!ok) { ++failed; System.out.println("FAIL: "+what); } }

    static final String REPO="some-one/some-app", DOWN="https://github.com/"+REPO+"/releases/download/", SHA="sha256:"+"ab".repeat(32);

    static int compare(String a,String b) { return UpdateRules.compare(UpdateRules.version(a,false),UpdateRules.version(b,false)); }
    static void versions() {
        check(compare("0.9.24","0.9.23")>0 && compare("0.9.9","0.9.10")<0 && compare("0.10.0","0.9.99")>0 && compare("1.0.0","0.99.99")>0,"numbers, not letters");
        check(compare("v0.9.24","0.9.24")==0 && compare("0.9.24.1","0.9.24")>0 && compare("0.9.24.0","0.9.24")==0,"a v, a fourth number");
        for (String s:new String[]{"","0.9","v0.9.24-rc1","0.9.24 ","android-0.9.24","0.9.24.1.2","1234567.0.0","v","0.9.x","release"})
            check(s.endsWith(" ") ? UpdateRules.version(s,false)!=null : UpdateRules.version(s,false)==null,"tag \""+s+"\"");
        check(UpdateRules.version("0.9.23-debug",true)!=null && UpdateRules.version("next",true)==null && UpdateRules.version(null,true)==null,"the app's own version");
        check(UpdateRules.text(UpdateRules.version("v0.9.24.0",false)).equals("0.9.24"),"as text");
    }

    static String asset(String name,String url,long size,String digest) {
        return "{\"name\":\""+name+"\",\"state\":\"uploaded\",\"browser_download_url\":\""+url+"\",\"size\":"+size+",\"digest\":"+(digest==null ? "null" : "\""+digest+"\"")+"}";
    }
    static String good(String v) { return asset("Metaphor-Android-"+v+".apk",DOWN+"v"+v+"/Metaphor-Android-"+v+".apk",1000,SHA); }
    static String release(String tag,String more,String... assets) { return "{\"tag_name\":\""+tag+"\""+more+",\"assets\":["+String.join(",",assets)+"]}"; }
    static UpdateRules.Found find(String... releases) throws UpdateProblem { return UpdateRules.newest("["+String.join(",",releases)+"]","0.9.23",REPO); }
    static Why why(String... releases) { try { find(releases); return null; } catch (UpdateProblem e) { return e.why; } }

    static void list() throws Exception {
        UpdateRules.Found f=find();
        check(f.offer==null && !f.any,"no release yet: an answer, no error");
        f=find(release("v0.9.23","",good("0.9.23")),release("v0.9.1","",good("0.9.1")));
        check(f.offer==null && f.any,"nothing newer: never the same, never an older one");
        f=find(release("v0.9.24","",good("0.9.24")),release("v0.9.100","",good("0.9.100")),release("v0.9.99","",good("0.9.99")));
        check(f.offer.version.equals("0.9.100") && f.offer.size==1000 && f.offer.sha256.equals("ab".repeat(32)) && f.offer.name.equals("Metaphor-Android-0.9.100.apk"),"the highest, whatever the order");
        f=find(release("v1.0.0",",\"draft\":true",good("1.0.0")),release("v0.9.99",",\"prerelease\":true",good("0.9.99")));
        check(f.offer==null && !f.any,"drafts and pre-releases do not count");
        f=find(release("driver-7","",good("7.0.0")),release("v0.9.24","",asset("Other.apk",DOWN+"v0.9.24/Other.apk",5,SHA),good("0.9.24"),asset("notes.txt",DOWN+"x",5,null)));
        check(f.offer.version.equals("0.9.24") && f.offer.name.startsWith("Metaphor-Android"),"only the file of that name, only tags that are versions");
        String n="Metaphor-Android-0.9.24.apk", u=DOWN+"v0.9.24/"+n;
        check(why(release("v0.9.24","",asset(n,u,1000,null)))==Why.CHECKSUM && why(release("v0.9.24","",asset(n,u,1000,"md5:00")))==Why.CHECKSUM
            && why(release("v0.9.24","",asset(n,u,1000,SHA+"0")))==Why.CHECKSUM,"no checksum, no update, and it is said");
        check(why(release("v0.9.24",""))==Why.NO_APP && why("{\"tag_name\":\"v0.9.24\"}")==Why.NO_APP && why(release("v0.9.24","",good("0.9.25")))==Why.NO_APP,"no app file, or one of another version");
        check(why(release("v0.9.24","",asset(n,u,0,SHA)))==Why.NO_APP && why(release("v0.9.24","",asset(n,u,2L<<30,SHA)))==Why.BIG,"sizes");
        for (String bad:new String[]{"http://github.com/"+REPO+"/releases/download/v0.9.24/"+n,"https://github.com/other/app/releases/download/v0.9.24/"+n,"https://example.com/"+n,
                "https://github.com.example.com/"+REPO+"/releases/download/"+n,"https://objects.githubusercontent.com/"+n,"https://github.com@example.com/"+REPO+"/releases/download/"+n,
                DOWN+"../../../../other/app/releases/download/v1/"+n,DOWN+"%2e%2e/"+n})
            check(why(release("v0.9.24","",asset(n,bad,1000,SHA)))==Why.HOST,"refused: "+bad);
        f=find(release("v0.9.25","",asset("Metaphor-Android-0.9.25.apk",u,1000,null)),release("v0.9.24","",good("0.9.24")));
        check(f.offer.version.equals("0.9.24"),"the best one that can be taken");
        for (String bad:new String[]{"","{}","[","<html>","{\"message\":\"Not Found\"}","[".repeat(200000)}) {
            Why w=null; try { UpdateRules.newest(bad,"0.9.23",REPO); } catch (UpdateProblem e) { w=e.why; }
            check(w==Why.LIST,"not a list: "+bad.substring(0,Math.min(20,bad.length())));
        }
        check(find("1","null","\"x\"","{\"tag_name\":5,\"assets\":5}").offer==null,"rubbish in the list");
        UpdateRules.Offer o=find(release("v0.9.24","",good("0.9.24"))).offer;
        check(o.same(UpdateRules.Offer.of(o.text())) && UpdateRules.Offer.of("x")==null && UpdateRules.Offer.of(null)==null && UpdateRules.Offer.of("0.9.24\tn\tu\t-1\t"+"ab".repeat(32))==null,"kept as text");

        check(UpdateRules.repo("ducvd89/metaphor-android") && !UpdateRules.repo("") && !UpdateRules.repo(null) && !UpdateRules.repo("a/b/c") && !UpdateRules.repo("a/..") && !UpdateRules.repo("a b/c")
            && !UpdateRules.repo("a/b?x"),"the setting");
        check(!UpdateRules.first(DOWN+"x",""),"no source, no address");
        check(UpdateRules.allowed("https://release-assets.githubusercontent.com/a?sig=1",REPO) && UpdateRules.allowed(u,REPO) && !UpdateRules.allowed("https://github.com/login",REPO)
            && !UpdateRules.allowed("http://objects.githubusercontent.com/a",REPO) && !UpdateRules.allowed("https://objects.githubusercontent.com.evil.com/a",REPO)
            && !UpdateRules.allowed("https://objects.githubusercontent.com:8443/a",REPO) && !UpdateRules.allowed("https://raw.githubusercontent.com/a",REPO),"where a redirect may go");
    }

    // ---------------------------------------------------------------- the download

    static final class Fake implements UpdateDownload.Web, UpdateDownload.Device {
        byte[] file; String etag="\"one\""; long free=Long.MAX_VALUE; Why network; int cutAt=-1, code; String location, type="application/octet-stream", range;
        boolean ranges=true, stopped; int stopAfter=-1; long extra;
        final List<String> asked=new ArrayList<>(); long slept;
        Fake(byte[] file) { this.file=file; }
        public UpdateDownload.Answer get(String url,long from,String tag) throws UpdateProblem {
            asked.add(url.substring(0,Math.min(url.length(),30))+"|"+from+"|"+tag);
            Map<String,String> h=new HashMap<>();
            boolean hop=url.startsWith("https://github.com/") && location!=null;
            boolean part=from>0 && ranges && (tag==null || tag.equals(etag));
            int c=hop ? 302 : code!=0 ? code : part ? (from>=file.length ? 416 : 206) : 200;
            if (hop) h.put("Location",location);
            h.put("ETag",etag); h.put("Content-Type",type);
            if (c==206) h.put("Content-Range",range!=null ? range : "bytes "+from+"-"+(file.length-1)+"/"+file.length);
            byte[] body=c==206 ? Arrays.copyOfRange(file,(int)from,file.length) : c==200 ? Arrays.copyOf(file,(int)(file.length+extra)) : new byte[0];
            int cut=cutAt; if (c<300) cutAt=-1;
            return new UpdateDownload.Answer() {
                int at;
                public int code() { return c; }
                public String header(String n) { return h.get(n); }
                public int read(byte[] b) throws UpdateProblem {
                    if (cut>=0 && at>=cut) throw new UpdateProblem(Why.SLOW,"the line broke");
                    if (stopAfter>=0 && at>=stopAfter) stopped=true;
                    int n=Math.min(Math.min(b.length,1000),(cut>=0 ? Math.min(cut,body.length) : body.length)-at);
                    if (n<=0) return -1;
                    System.arraycopy(body,at,b,0,n); at+=n; return n;
                }
                public void close() {}
            };
        }
        public long free() { return free; }
        public void network() throws UpdateProblem { if (network!=null) throw new UpdateProblem(network,""); }
        public void sleep(long ms) { slept+=ms; }
        public boolean stopped() { return stopped; }
        public void progress(long done,long total) {}
    }
    static byte[] bytes(int n,long seed) { byte[] b=new byte[n]; new Random(seed).nextBytes(b); return b; }
    static UpdateRules.Offer offer(byte[] file,String v,File w) throws Exception {
        File f=new File(w,"sum"); f.getParentFile().mkdirs(); Files.write(f.toPath(),file); String sha=UpdateDownload.hash(f); f.delete();
        String n=UpdateRules.file(v);
        return new UpdateRules.Offer(v,n,DOWN+"v"+v+"/"+n,file.length,sha);
    }
    static Why run(File dir,UpdateRules.Offer o,Fake f) {
        try { File apk=new UpdateDownload(dir,o,REPO,f,f).run(); return Arrays.equals(Files.readAllBytes(apk.toPath()),f.file) && UpdateDownload.ready(dir,o) ? null : Why.WRITE; }
        catch (UpdateProblem e) { return e.why; } catch (java.io.IOException e) { throw new IllegalStateException(e); }
    }

    static void download(File w) throws Exception {
        byte[] file=bytes(50_000,1), other=bytes(50_000,2);
        UpdateRules.Offer o=offer(file,"0.9.24",w);
        File d=new File(w,"plain"); Fake f=new Fake(file); f.location="https://objects.githubusercontent.com/x?sig=1";
        check(run(d,o,f)==null && f.asked.size()==2 && f.asked.get(1).startsWith("https://objects."),"over GitHub's redirect");
        check(run(d,o,f)==null && f.asked.size()==2,"what is there is not asked for again");
        check(UpdateDownload.verify(d,o).isFile(),"checked again before the install");
        Files.write(new File(d,"update.apk").toPath(),other);
        Why w1=null; try { UpdateDownload.verify(d,o); } catch (UpdateProblem e) { w1=e.why; }
        check(w1==Why.MISMATCH && !UpdateDownload.ready(d,o),"changed on the way to the installer: refused and deleted");

        d=new File(w,"line"); f=new Fake(file); f.cutAt=20_000;
        check(run(d,o,f)==null && f.asked.size()==2 && f.asked.get(1).endsWith("|20000|\"one\"") && f.slept>0,"a broken line: goes on where it stopped, "+f.asked);
        d=new File(w,"stop"); f=new Fake(file); f.stopAfter=10_000;
        check(run(d,o,f)==Why.STOPPED && new File(d,"update.part").length()>=10_000 && !UpdateDownload.ready(d,o),"stopped: what is there stays");
        long had=new File(d,"update.part").length();
        Fake g=new Fake(file); check(run(d,o,g)==null && g.asked.get(0).endsWith("|"+had+"|\"one\""),"and goes on in another run of the app");

        d=new File(w,"etag"); f=new Fake(file); f.stopAfter=10_000; run(d,o,f); g=new Fake(file); g.etag="\"two\"";
        check(run(d,o,g)==null,"the server's file is another: from the start");
        d=new File(w,"noranges"); f=new Fake(file); f.stopAfter=10_000; run(d,o,f); g=new Fake(file); g.ranges=false;
        check(run(d,o,g)==null,"a server that gives no parts");
        d=new File(w,"range"); f=new Fake(file); f.stopAfter=10_000; run(d,o,f); g=new Fake(file); g.range="bytes 5-49999/50000";
        check(run(d,o,g)==null && g.asked.size()==2,"another part than asked for: from the start");
        d=new File(w,"broken"); f=new Fake(file); f.stopAfter=10_000; run(d,o,f);
        byte[] part=Files.readAllBytes(new File(d,"update.part").toPath()); part[5]^=1; Files.write(new File(d,"update.part").toPath(),part);
        g=new Fake(file); check(run(d,o,g)==null && g.asked.size()==2 && g.asked.get(1).contains("|0|"),"a damaged part: the whole file once more");
        UpdateRules.Offer next=offer(other,"0.9.25",w);
        d=new File(w,"newer"); f=new Fake(file); f.stopAfter=10_000; run(d,o,f); g=new Fake(other);
        check(run(d,next,g)==null && g.asked.get(0).contains("|0|"),"a part of another release is not used");

        d=new File(w,"wrong"); check(run(d,o,new Fake(other))==Why.MISMATCH && d.list().length==0,"another SHA-256: refused, nothing kept");
        f=new Fake(file); f.extra=10; check(run(d,o,f)==Why.MISMATCH,"longer than the release says");
        f=new Fake(Arrays.copyOf(file,40_000)); check(run(d,o,f)!=null && !UpdateDownload.ready(d,o) && f.asked.size()<=8,"shorter: not taken, no endless tries: "+f.asked.size());
        d=new File(w,"answers");
        for (int code:new int[]{404,403,500,418}) { f=new Fake(file); f.code=code; Why y=run(d,o,f); check(y==(code==404 ? Why.GONE : code==403 ? Why.BUSY : Why.SERVER),"HTTP "+code+": "+y); check(f.asked.size()==(code>=418 ? 4 : 1),"tries for "+code+": "+f.asked.size()); }
        f=new Fake(file); f.type="text/html; charset=utf-8"; check(run(d,o,f)==Why.HOST,"a sign-in page of a Wi-Fi");
        for (String to:new String[]{"https://example.com/a.apk","http://objects.githubusercontent.com/a","https://github.com/other/app/releases/download/a","javascript:1"}) {
            f=new Fake(file); f.location=to; check(run(d,o,f)==Why.HOST && f.asked.size()==1,"sent to "+to);
        }
        f=new Fake(file); f.location="/"+REPO+"/releases/download/v0.9.24/x"; check(run(d,o,f)==Why.SERVER,"a circle of redirects ends");
        f=new Fake(file); f.free=100_000; check(run(d,o,f)==Why.SPACE && f.asked.isEmpty(),"too little room: said before anything is asked for");
        f=new Fake(file); f.network=Why.METERED; check(run(d,o,f)==Why.METERED && f.asked.isEmpty(),"a network that costs money");
        UpdateRules.Offer foreign=new UpdateRules.Offer("0.9.24",o.name,"https://github.com/other/app/releases/download/v0.9.24/"+o.name,o.size,o.sha256);
        f=new Fake(file); check(run(d,foreign,f)==Why.HOST && f.asked.isEmpty(),"another repository");
    }

    public static void main(String[] args) throws Exception {
        versions(); list(); download(new File(args[0]).getAbsoluteFile());
        System.out.println(checks+" checks of the update, "+failed+" failed");
        System.exit(failed==0 ? 0 : 1);
    }
}
