// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Which release of the app may be taken, from GitHub's list of them, and from where (from the owner's P3R port,
 *  update/version.rs and releases.rs). What a release has to hold: docs/mt/update.md. No Android classes (tests/mt/update). */
final class UpdateRules {
    private UpdateRules() {}
    static final long LARGEST=1L<<30;
    private static final Pattern REPO=Pattern.compile("[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})/[A-Za-z0-9._-]{1,100}");
    private static final String NUMBERS="[vV]?(\\d{1,6})\\.(\\d{1,6})\\.(\\d{1,6})(?:\\.(\\d{1,6}))?";
    private static final Pattern TAG=Pattern.compile(NUMBERS), APP=Pattern.compile(NUMBERS+"(?!\\d).*",Pattern.DOTALL), SHA=Pattern.compile("(?i)sha256:([0-9a-f]{64})");
    /** Where GitHub keeps the files of releases; a download is sent there from github.com. */
    private static final String[] HOSTS={"objects.githubusercontent.com","release-assets.githubusercontent.com"};

    /** A newer release and its app file. */
    static final class Offer {
        final String version, name, url, sha256; final long size;
        Offer(String version,String name,String url,long size,String sha256) { this.version=version; this.name=name; this.url=url; this.size=size; this.sha256=sha256; }
        String text() { return version+"\t"+name+"\t"+url+"\t"+size+"\t"+sha256; }
        /** Null when it is none. */
        static Offer of(String text) {
            String[] p=text==null ? new String[0] : text.split("\t");
            try {
                if (p.length!=5 || version(p[0],false)==null || !p[4].matches("[0-9a-f]{64}") || Long.parseLong(p[3])<=0) return null;
                return new Offer(p[0],p[1],p[2],Long.parseLong(p[3]),p[4]);
            } catch (NumberFormatException e) { return null; }
        }
        boolean same(Offer o) { return o!=null && version.equals(o.version) && size==o.size && sha256.equals(o.sha256); }
    }
    /** `offer` null: nothing newer; `any`: there are releases at all. */
    static final class Found { final Offer offer; final boolean any; Found(Offer offer,boolean any) { this.offer=offer; this.any=any; } }

    static boolean repo(String repo) { return repo!=null && REPO.matcher(repo).matches() && !repo.contains(".."); }
    static String list(String repo) { return "https://api.github.com/repos/"+repo+"/releases?per_page=20"; }
    /** The name a release's app file has to have. */
    static String file(String version) { return Title.NAME+"-Android-"+version+".apk"; }

    /** A version as four numbers, null when the text is none: a tag is the version and nothing else (v0.9.24), an app's
     *  versionName may go on in words. */
    static int[] version(String text,boolean app) {
        Matcher m=(app ? APP : TAG).matcher(text==null ? "" : text.trim());
        if (!m.matches()) return null;
        int[] v=new int[4];
        for (int i=0;i<4;++i) v[i]=m.group(i+1)==null ? 0 : Integer.parseInt(m.group(i+1));
        return v;
    }
    static int compare(int[] a,int[] b) {
        for (int i=0;i<4;++i) if (a[i]!=b[i]) return a[i]<b[i] ? -1 : 1;
        return 0;
    }
    static String text(int[] v) { return v[0]+"."+v[1]+"."+v[2]+(v[3]==0 ? "" : "."+v[3]); }

    /** The highest release above the installed one whatever the list's order; drafts and pre-releases do not count. When
     *  something newer is there but none of it can be taken, that is said. */
    static Found newest(String json,String installed,String repo) throws UpdateProblem {
        int[] current=version(installed,true);
        if (current==null) throw new UpdateProblem(UpdateProblem.Why.LIST,"this app's version "+installed);
        Object root;
        try { root=MiniJson.parse(json); }
        catch (MiniJson.ParseException | StackOverflowError e) { throw new UpdateProblem(UpdateProblem.Why.LIST,String.valueOf(e)); }
        if (!(root instanceof List)) throw new UpdateProblem(UpdateProblem.Why.LIST,"not a list");
        Offer best=null; int[] high=null; boolean any=false;
        UpdateProblem problem=null; int[] refused=null;
        for (Object o:(List<?>)root) {
            if (!(o instanceof Map)) continue;
            Map<?,?> r=(Map<?,?>)o;
            if (Boolean.TRUE.equals(r.get("draft")) || Boolean.TRUE.equals(r.get("prerelease"))) continue;
            int[] v=version(string(r,"tag_name"),false);
            if (v==null) continue;
            any=true;
            if (compare(v,current)<=0) continue;
            try {
                Offer offer=app(r,text(v),repo);
                if (high==null || compare(v,high)>0) { best=offer; high=v; }
            } catch (UpdateProblem e) { if (refused==null || compare(v,refused)>0) { problem=e; refused=v; } }
        }
        if (best==null && problem!=null) throw problem;
        return new Found(best,any);
    }
    /** The one file of that name; other files of the release are nobody's business. */
    private static Offer app(Map<?,?> release,String version,String repo) throws UpdateProblem {
        String name=file(version);
        Object assets=release.get("assets");
        if (assets instanceof List) for (Object o:(List<?>)assets) {
            if (!(o instanceof Map)) continue;
            Map<?,?> a=(Map<?,?>)o;
            if (!name.equals(string(a,"name")) || a.get("state")!=null && !"uploaded".equals(a.get("state"))) continue;
            String url=string(a,"browser_download_url");
            if (!first(url,repo)) throw new UpdateProblem(UpdateProblem.Why.HOST,plain(url));
            long size=a.get("size") instanceof Long ? (Long)a.get("size") : 0;
            if (size<=0) continue;
            if (size>LARGEST) throw new UpdateProblem(UpdateProblem.Why.BIG,size+" bytes");
            Matcher sha=SHA.matcher(string(a,"digest").trim());
            if (!sha.matches()) throw new UpdateProblem(UpdateProblem.Why.CHECKSUM,name);
            return new Offer(version,name,url,size,sha.group(1).toLowerCase(Locale.ROOT));
        }
        throw new UpdateProblem(UpdateProblem.Why.NO_APP,name);
    }
    private static String string(Map<?,?> m,String key) { Object v=m.get(key); return v instanceof String ? (String)v : ""; }

    /** Whether a download may begin at this address: a release of that repository. */
    static boolean first(String url,String repo) {
        return repo(repo) && clean(url) && url.startsWith("https://github.com/"+repo+"/releases/download/") && !url.contains("/..") && !url.contains("%");
    }
    /** Whether it may be sent on to this address: that again, or GitHub's own hosts of release files. */
    static boolean allowed(String url,String repo) {
        if (first(url,repo)) return true;
        if (!clean(url)) return false;
        for (String h:HOSTS) if (url.startsWith("https://"+h+"/") || url.startsWith("https://"+h+":443/")) return true;
        return false;
    }
    private static boolean clean(String url) {
        if (url==null) return false;
        for (int i=0;i<url.length();++i) { char c=url.charAt(i); if (c<0x21 || c>0x7e || c=='\\') return false; }
        return true;
    }
    /** A location as an address of its own; null: another form. */
    static String resolve(String from,String to) {
        if (to==null) return null;
        to=to.trim();
        if (to.startsWith("//")) return "https:"+to;
        if (to.startsWith("/")) { int cut=from.indexOf('/',8); return (cut<0 ? from : from.substring(0,cut))+to; }
        return to.contains("://") ? to : null;
    }
    /** An address without its query, which may hold a signature: for the log. */
    static String plain(String url) { int q=url==null ? -1 : url.indexOf('?'); return q<0 ? url : url.substring(0,q); }
}
