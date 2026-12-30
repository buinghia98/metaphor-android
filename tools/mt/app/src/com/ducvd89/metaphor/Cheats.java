// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.List;
import java.util.function.BiConsumer;
import java.util.function.UnaryOperator;

/** The side menu's cheats: their settings (metaphor.ini), their page, and what the running game reads (game-cheats.state,
 *  src/runtime_cheats.c). No Android classes (tests/mt/menu). */
final class Cheats {
    private Cheats() {}
    static final String FILE="game-cheats.state", EXP="cheat_exp", ARCHETYPE="cheat_archetype_exp", MONEY="cheat_money", MAG="cheat_mag";
    static final String[] KEYS={EXP,ARCHETYPE,MONEY,MAG};
    static final int[] TIMES={1,2,5,10,20};

    /** A setting as a times value of the list; anything else is 1. */
    static int times(String value) {
        for (int t:TIMES) if (String.valueOf(t).equals(value==null ? "" : value.trim())) return t;
        return 1;
    }
    private static boolean on(String value) { return value!=null && "1".equals(value.trim()); }
    private static String name(int times) { return times==1 ? "Normal" : "x"+times; }

    /** What the game reads: whole only with its last line. */
    static String state(UnaryOperator<String> get) {
        return "exp="+times(get.apply(EXP))+"\narchetype_exp="+times(get.apply(ARCHETYPE))+"\nmoney="+(on(get.apply(MONEY)) ? 1 : 0)
            +"\nmag="+(on(get.apply(MAG)) ? 1 : 0)+"\nend=1\n";
    }
    /** The menu's second line. */
    static String summary(UnaryOperator<String> get) {
        List<String> all=new ArrayList<>();
        if (times(get.apply(EXP))>1) all.add("EXP "+name(times(get.apply(EXP))));
        if (times(get.apply(ARCHETYPE))>1) all.add("Archetype "+name(times(get.apply(ARCHETYPE))));
        if (on(get.apply(MONEY))) all.add("Money");
        if (on(get.apply(MAG))) all.add("MAG");
        return all.isEmpty() ? "None on" : String.join(", ",all);
    }
    /** The page: `set` stores a setting and tells the game, `back` returns to the menu. */
    static MtPage page(UnaryOperator<String> get,BiConsumer<String,String> set,Runnable back) {
        MtPage p=new MtPage(); p.title="Cheats"; p.prefer="EXP";
        p.entry("Back",null,back);
        times(p,"EXP",EXP,"What the party earns from battles and items. Applies at once.",get,set);
        times(p,"Archetype EXP",ARCHETYPE,"What Archetypes earn from battles. Applies at once.",get,set);
        held(p,"Maximum money",MONEY,"Held at 9,999,999. The money stays when this is switched off.",get,set);
        held(p,"Maximum MAG",MAG,"Held at 9,999,999. The MAG stays when this is switched off.",get,set);
        MtPage.Row note=p.add(MtPage.TEXT,"Saving keeps what you gained. Make a backup under Saves first if you want to go back.");
        note.tone=MtPage.PLAIN;
        return p;
    }
    private static void times(MtPage p,String label,String key,String help,UnaryOperator<String> get,BiConsumer<String,String> set) {
        int now=times(get.apply(key));
        MtPage.Row r=p.add(MtPage.CHOICE,label);
        r.value=name(now); r.help=help; r.options=new ArrayList<>();
        for (int t:TIMES) r.options.add(new MtPage.Option(name(t),"",t==now,true,() -> set.accept(key,String.valueOf(t))));
    }
    private static void held(MtPage p,String label,String key,String help,UnaryOperator<String> get,BiConsumer<String,String> set) {
        boolean now=on(get.apply(key));
        MtPage.Row r=p.add(MtPage.SWITCH,label);
        r.on=now; r.help=help; r.act=() -> set.accept(key,now ? "0" : "1");
    }
}
