// SPDX-License-Identifier: GPL-3.0-or-later
// The reading of the page follows p3r-android's walkthrough.rs (the owner's own P3R port, GPL-3.0).
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Makes the day guide from the walkthrough's web page, which the player's own device loads. The page is a paragraph
 *  for each date ("MM/DD", or "MM/DD - MM/DD"), then a list: a time of day with the list of what to do in it. Bold and
 *  coloured words are shown highlighted. The page's text goes nowhere but into the player's file. */
final class GuideMaker {
    static final String PAGE="https://www.powerpyx.com/metaphor-refantazio-100-walkthrough/", SITE="PowerPyx";
    /** Fewer days than this: not the page, or it has changed. */
    static final int FEWEST_DAYS=40;
    private static final List<String> TIMES=Arrays.asList("early morning","morning","daytime","afternoon","evening","night","late night");

    private static final class Line {
        final StringBuilder text=new StringBuilder();
        boolean gap;
        final List<Integer> marks=new ArrayList<>();   // where each open span or bold began; -1: not highlighted
        final List<int[]> highlight=new ArrayList<>();
        int bold;          // where the bold words the line starts with end
        void push(String raw) {
            for (char c:decode(raw).toCharArray()) {
                if (Character.isWhitespace(c) || c=='\u00a0') { gap=true; continue; }
                if (gap && text.length()>0) text.append(' ');
                gap=false;
                text.append(c);
            }
        }
        void open(boolean marked) { marks.add(marked ? text.length() : -1); }
        void close(boolean strong) {
            if (marks.isEmpty()) return;
            int from=marks.remove(marks.size()-1);
            if (from<0) return;
            if (strong && from==0) bold=text.length();
            if (text.length()>from) highlight.add(new int[]{from,text.length()});
        }
        /** The action from `skip` on: {"text":..., "highlight":[...]}. */
        Map<String,Object> action(int skip) {
            String rest=text.substring(Math.min(skip,text.length())).replaceFirst("^[\\s:\\-\u2013\u2014]+","");
            List<Object> marked=new ArrayList<>();
            for (int[] h:highlight) {
                if (h[1]<=skip) continue;
                String word=text.substring(Math.max(h[0],skip),h[1]).trim();
                if (!word.isEmpty() && rest.contains(word) && !marked.contains(word)) marked.add(word);
            }
            Map<String,Object> a=new LinkedHashMap<>();
            a.put("text",rest); a.put("highlight",marked);
            return a;
        }
    }

    private static final class Entry {
        String label,from,to;
        final List<Map<String,Object>> periods=new ArrayList<>();
    }

    private final List<Entry> entries=new ArrayList<>();
    private final List<Map<String,Object>> loose=new ArrayList<>();   // paragraphs since the last list
    private Line line=new Line();
    private int lists;

    private void time(String time) {
        if (entries.isEmpty()) return;
        Map<String,Object> p=new LinkedHashMap<>();
        p.put("time",time.replaceFirst(":$","").trim()); p.put("actions",new ArrayList<>());
        entries.get(entries.size()-1).periods.add(p);
    }
    @SuppressWarnings("unchecked")
    private void act(Map<String,Object> action) {
        if (entries.isEmpty() || ((String)action.get("text")).isEmpty()) return;
        Entry e=entries.get(entries.size()-1);
        if (e.periods.isEmpty()) time("");
        ((List<Object>)e.periods.get(e.periods.size()-1).get("actions")).add(action);
    }
    private static boolean isTime(String t) { return TIMES.contains(t.replaceFirst(":$","").trim().toLowerCase(Locale.ROOT)); }
    private void settle() {
        for (Map<String,Object> a:loose) if (isTime((String)a.get("text"))) time((String)a.get("text")); else act(a);
        loose.clear();
    }
    /** The line read so far is over. */
    private void flush() {
        Line l=line;
        line=new Line();
        line.marks.addAll(l.marks);
        for (int i=0;i<line.marks.size();++i) if (line.marks.get(i)>0) line.marks.set(i,0);
        if (l.text.length()==0) return;
        if (lists==0) {
            Entry e=entry(l.text.toString());
            if (e!=null) { settle(); entries.add(e); }
            else if (!entries.isEmpty()) loose.add(l.action(0));
        } else if (lists==1) {
            settle();
            if (isTime(l.text.toString())) time(l.text.toString());
            else if (l.bold>0 && isTime(l.text.substring(0,l.bold))) { time(l.text.substring(0,l.bold)); act(l.action(l.bold)); }
            else act(l.action(0));
        } else act(l.action(0));
    }

    private static final Pattern DATE=Pattern.compile("^(\\d{1,2})/(\\d{1,2})(?!\\d)");
    /** "MM-DD" of "M/D" at the start of a text, else null. */
    private static String date(String text) {
        Matcher m=DATE.matcher(text);
        if (!m.find()) return null;
        int month=Integer.parseInt(m.group(1)), day=Integer.parseInt(m.group(2));
        return month<1 || month>12 || day<1 || day>40 ? null : String.format(Locale.ROOT,"%02d-%02d",month,day);
    }
    private static Entry entry(String text) {
        String from=date(text);
        if (from==null || text.length()>48) return null;
        Entry e=new Entry();
        e.label=text; e.from=e.to=from;
        Matcher m=Pattern.compile("[\\-\u2013\u2014~]\\s*(\\d{1,2}/\\d{1,2})").matcher(text);
        if (m.find()) { String to=date(m.group(1)); if (to!=null && to.compareTo(from)>0) e.to=to; }
        return e;
    }

    private static final Map<String,String> ENTITIES=new java.util.HashMap<>();
    static {
        String[] pairs={"amp","&","lt","<","gt",">","quot","\"","apos","'","nbsp","\u00a0","ndash","\u2013","mdash","\u2014",
            "hellip","\u2026","rsquo","\u2019","lsquo","\u2018","rdquo","\u201d","ldquo","\u201c","times","\u00d7"};
        for (int i=0;i<pairs.length;i+=2) ENTITIES.put(pairs[i],pairs[i+1]);
    }
    static String decode(String raw) {
        if (raw.indexOf('&')<0) return raw;
        Matcher m=Pattern.compile("&(#x?[0-9a-fA-F]{1,6}|[a-zA-Z]{2,8});").matcher(raw);
        StringBuffer out=new StringBuffer();
        while (m.find()) {
            String n=m.group(1), v=null;
            try {
                if (n.startsWith("#x")) v=new String(Character.toChars(Integer.parseInt(n.substring(2),16)));
                else if (n.startsWith("#")) v=new String(Character.toChars(Integer.parseInt(n.substring(1))));
                else v=ENTITIES.get(n);
            } catch (IllegalArgumentException ignored) {}
            m.appendReplacement(out,Matcher.quoteReplacement(v!=null ? v : m.group()));
        }
        m.appendTail(out);
        return out.toString();
    }

    private void read(String html) {
        int from=html.indexOf("entry-content");
        from=from<0 ? 0 : html.indexOf('>',from)+1;
        int to=html.length();
        for (String end:new String[]{"</article","<footer","id=\"comments\""}) {
            int i=html.indexOf(end,from);
            if (i>=0 && i<to) to=i;
        }
        int at=from;
        while (at<to) {
            int open=html.indexOf('<',at);
            if (open<0 || open>=to) break;
            line.push(html.substring(at,open));
            if (html.startsWith("<!--",open)) { int e=html.indexOf("-->",open); at=e<0 ? to : e+3; continue; }
            int close=html.indexOf('>',open);
            if (close<0) { at=to; break; }
            String inside=html.substring(open+1,close);
            at=close+1;
            boolean closes=inside.startsWith("/");
            if (closes) inside=inside.substring(1);
            int cut=0;
            while (cut<inside.length() && Character.isLetterOrDigit(inside.charAt(cut))) ++cut;
            String name=inside.substring(0,cut).toLowerCase(Locale.ROOT);
            if (!closes && (name.equals("script") || name.equals("style"))) {
                int e=html.indexOf("</"+name,at); at=e<0 ? to : e; continue;
            }
            switch (name) {
                case "ul": case "ol": flush(); lists=Math.max(0,lists+(closes ? -1 : 1)); break;
                case "li": case "p": case "div": case "h1": case "h2": case "h3": case "h4": case "h5": case "h6": flush(); break;
                case "br": line.gap=true; break;
                case "strong": case "b": if (closes) line.close(true); else line.open(true); break;
                case "span": case "font": if (closes) line.close(false); else line.open(inside.contains("color")); break;
                default: break;
            }
        }
        if (at<to) line.push(html.substring(at,to));
        flush();
    }

    /** Further parts of a guide in several pages: the addresses <page>2/, <page>3/ ... the page links to. */
    static List<String> parts(String html,String page) {
        List<String> found=new ArrayList<>();
        for (int i=2;i<=20 && html.contains("href=\""+page+i+"/\"");++i) found.add(page+i+"/");
        return found;
    }

    /** The guide file's text for the pages of the walkthrough; null when they hold too few days (the page changed). */
    static String make(List<String> pages) {
        Map<String,Object> byDate=new LinkedHashMap<>(), schedule=new LinkedHashMap<>();
        int days=0;
        for (String html:pages) {
            GuideMaker r=new GuideMaker();
            r.read(html);
            for (Entry e:r.entries) {
                boolean something=false;
                for (Map<String,Object> p:e.periods) something|=!((List<?>)p.get("actions")).isEmpty();
                String key=e.from.equals(e.to) ? e.from : e.from+"_"+e.to;
                if (!something || schedule.containsKey(key)) continue;
                Map<String,Object> d=new LinkedHashMap<>();
                d.put("label",e.label); d.put("from",e.from); d.put("to",e.to); d.put("periods",e.periods);
                schedule.put(key,d);
                byDate.put(e.from,key); byDate.put(e.to,key);
                ++days;
            }
        }
        if (days<FEWEST_DAYS) return null;
        Map<String,Object> g=new LinkedHashMap<>();
        g.put("title","Metaphor: ReFantazio"); g.put("game","Metaphor: ReFantazio");
        g.put("author","Walkthrough by "+SITE+" (powerpyx.com)");
        g.put("by_date",byDate); g.put("schedule",schedule);
        return GuideJson.write(g);
    }
}
