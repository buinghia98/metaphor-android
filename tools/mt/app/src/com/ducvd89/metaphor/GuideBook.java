// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.Map;

/** A day guide file (p3r-android's "schedule" form): its entries in the calendar's order. */
final class GuideBook {
    static final class Action {
        final String text; final List<String> highlight;
        Action(String text,List<String> highlight) { this.text=text; this.highlight=highlight; }
    }
    static final class Period {
        final String time; final List<Action> actions=new ArrayList<>();
        Period(String time) { this.time=time; }
    }
    static final class Entry {
        String key,label; int from,to;       // a date is month*100+day
        final List<Period> periods=new ArrayList<>();
    }
    final List<Entry> entries=new ArrayList<>();
    String title="",author="";

    /** "MM-DD" as month*100+day, -1 when it is none. */
    static int date(String s) {
        if (s==null || !s.matches("\\d\\d-\\d\\d")) return -1;
        return Integer.parseInt(s.substring(0,2))*100+Integer.parseInt(s.substring(3));
    }
    static String shown(int date) { return date/100+"/"+date%100; }

    /** null when the text is no guide. */
    static GuideBook read(String text) {
        Map<?,?> g=GuideJson.map(GuideJson.parse(text));
        Map<?,?> schedule=g==null ? null : GuideJson.map(g.get("schedule"));
        if (schedule==null) return null;
        GuideBook b=new GuideBook();
        b.title=GuideJson.text(g.get("title")); b.author=GuideJson.text(g.get("author"));
        for (Map.Entry<?,?> s:schedule.entrySet()) {
            Map<?,?> d=GuideJson.map(s.getValue());
            if (d==null) continue;
            Entry e=new Entry();
            e.key=String.valueOf(s.getKey()); e.label=GuideJson.text(d.get("label"));
            String[] range=e.key.split("_");
            e.from=date(d.get("from") instanceof String ? (String)d.get("from") : range[0]);
            e.to=date(d.get("to") instanceof String ? (String)d.get("to") : range[range.length-1]);
            if (e.from<0) continue;
            if (e.to<e.from) e.to=e.from;
            for (Object po:GuideJson.list(d.get("periods"))) {
                Map<?,?> p=GuideJson.map(po);
                if (p==null) continue;
                Period period=new Period(GuideJson.text(p.get("time")));
                for (Object ao:GuideJson.list(p.get("actions"))) {
                    Map<?,?> a=GuideJson.map(ao);
                    if (a==null) continue;
                    List<String> marked=new ArrayList<>();
                    for (Object h:GuideJson.list(a.get("highlight"))) marked.add(GuideJson.text(h));
                    period.actions.add(new Action(GuideJson.text(a.get("text")),marked));
                }
                e.periods.add(period);
            }
            b.entries.add(e);
        }
        if (b.entries.isEmpty()) return null;
        Collections.sort(b.entries,Comparator.comparingInt((Entry e) -> e.from));
        return b;
    }

    /** The entry that holds the date, else the last one before it, else the first. */
    int find(int date) {
        int at=0;
        for (int i=0;i<entries.size() && entries.get(i).from<=date;++i) at=i;
        return at;
    }
}
