// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.function.BiConsumer;
import java.util.function.UnaryOperator;

/** The side menu's Debug page: settings for tests, not for play. No Android classes (tests/mt/menu). */
final class DebugPage {
    private DebugPage() {}

    /** The menu's second line. */
    static String summary(UnaryOperator<String> get) {
        int n=CpuCores.count(CpuCores.parse(get.apply(CpuCores.KEY)));
        return n==CpuCores.NAMES.length ? "All CPU cores" : n+" of "+CpuCores.NAMES.length+" CPU cores";
    }
    /** "Core 3 · performance": the name without the core's model and speed, which the help line says. */
    static String label(int core) { return CpuCores.NAMES[core].replaceFirst(" [AX]\\d+ .*$",""); }
    /** The page: `set` stores a setting and tells the game, `back` returns to the menu. */
    static MtPage page(UnaryOperator<String> get,BiConsumer<String,String> set,Runnable back) {
        MtPage p=new MtPage(); p.title="Debug"; p.prefer=label(0);
        p.entry("Back",null,back);
        p.add(MtPage.HEADING,"CPU cores the game may use");
        String now=get.apply(CpuCores.KEY);
        boolean[] on=CpuCores.parse(now);
        for (int i=0;i<on.length;++i) {
            final int core=i;
            MtPage.Row r=p.add(MtPage.SWITCH,label(i));
            r.on=on[i]; r.help="Cortex-"+CpuCores.NAMES[i].substring(label(i).length()+1)+". Applies at once. At least one core stays on."; r.act=() -> set.accept(CpuCores.KEY,CpuCores.flip(now,core));
        }
        return p;
    }
}
