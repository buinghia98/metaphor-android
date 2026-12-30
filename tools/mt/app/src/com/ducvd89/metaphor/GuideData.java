// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** What the runtime says about the running game: metaphor/guide.state and metaphor/guide/enemies.json. */
final class GuideData {
    static final class Foe { String id=""; int level=-1,hp=-1,maxhp=-1; boolean alive=true; }
    static final class State {
        String mode="other",weekday="",time="",seq="";   // weekday and time: the game's words
        int date=-1;                          // month*100+day
        int timeAt=-1;                        // the time of day's place in the game's list, 0 dawn to 6 midnight
        int fight;                            // 0 none (or not said), 1 one begins, 2 its enemies are there
        boolean signed;                       // the runtime tells of fights
        final List<Foe> foes=new ArrayList<>();
    }
    static final class Enemy {
        String name=""; int level=-1,hp=-1,mp=-1;
        final Map<String,String> affinity=new LinkedHashMap<>();
        final List<String> skills=new ArrayList<>();
    }

    private static int number(String s) {
        if (s==null) return -1;
        try { return Integer.parseInt(s.trim()); } catch (NumberFormatException e) { return -1; }
    }

    /** enemies.json's "weekdays" or "times": the game's words, by their place. */
    static List<String> words(String text,String list) {
        List<String> out=new ArrayList<>();
        Map<?,?> root=GuideJson.map(GuideJson.parse(text));
        if (root!=null) for (Object o:GuideJson.list(root.get(list))) out.add(GuideJson.text(o));
        return out;
    }
    /** guide.state gives weekday and time as places in those lists. */
    static void name(State s,List<String> weekdays,List<String> times) {
        s.weekday=word(s.weekday,weekdays); s.time=word(s.time,times);
    }
    private static String word(String value,List<String> words) {
        int i=number(value);
        return value.matches("\\d+") ? i>=0 && i<words.size() ? words.get(i) : "" : value;
    }

    static State state(String text) {
        Map<String,String> keys=new LinkedHashMap<>();
        for (String line:text.split("\n")) {
            int eq=line.indexOf('=');
            if (eq>0) keys.put(line.substring(0,eq).trim(),line.substring(eq+1).trim());
        }
        State s=new State();
        s.seq=keys.getOrDefault("seq","");
        s.mode=keys.getOrDefault("mode","other");
        s.weekday=keys.getOrDefault("weekday","");
        s.time=keys.getOrDefault("time","");
        int time=number(keys.get("time"));
        s.timeAt=time>=0 && time<=6 ? time : -1;
        s.fight=Math.max(0,Math.min(2,number(keys.get("fight"))));
        s.signed=keys.containsKey("fight");
        int month=number(keys.get("month")), day=number(keys.get("day"));
        if (month>=1 && month<=12 && day>=1 && day<=40) s.date=month*100+day;
        for (Map.Entry<String,String> e:keys.entrySet()) {
            if (!e.getKey().matches("enemy\\d+")) continue;
            String[] f=e.getValue().split(",",-1);
            if (f[0].trim().isEmpty()) continue;
            Foe foe=new Foe();
            foe.id=f[0].trim();
            if (f.length>1) foe.level=number(f[1]);
            if (f.length>2) foe.hp=number(f[2]);
            if (f.length>3) foe.maxhp=number(f[3]);
            if (f.length>4) foe.alive=!"0".equals(f[4].trim());
            s.foes.add(foe);
        }
        return s;
    }

    static Map<String,Enemy> enemies(String text) {
        Map<String,Enemy> out=new LinkedHashMap<>();
        Map<?,?> root=GuideJson.map(GuideJson.parse(text));
        Map<?,?> list=root==null ? null : GuideJson.map(root.get("enemies"));
        if (list==null) return out;
        for (Map.Entry<?,?> e:list.entrySet()) {
            Map<?,?> m=GuideJson.map(e.getValue());
            if (m==null) continue;
            Enemy x=new Enemy();
            x.name=GuideJson.text(m.get("name"));
            x.level=GuideJson.number(m.get("level"),-1); x.hp=GuideJson.number(m.get("hp"),-1); x.mp=GuideJson.number(m.get("mp"),-1);
            Map<?,?> aff=GuideJson.map(m.get("aff"));
            if (aff!=null) for (Map.Entry<?,?> a:aff.entrySet()) x.affinity.put(String.valueOf(a.getKey()),GuideJson.text(a.getValue()));
            for (Object k:GuideJson.list(m.get("skills"))) {
                Map<?,?> km=GuideJson.map(k);
                String name=km!=null ? GuideJson.text(km.get("name")) : k instanceof String ? (String)k : "";
                if (!name.isEmpty()) x.skills.add(name);
            }
            out.put(String.valueOf(e.getKey()),x);
        }
        return out;
    }
}
