// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** The CPU cores the game may use (metaphor.ini's thor_cpus, a taskset list; empty: all of them). No Android classes. */
final class CpuCores {
    private CpuCores() {}
    static final String KEY="thor_cpus";
    /** Snapdragon 8 Gen 2: three Cortex-A510, four Cortex-A715, one Cortex-X3. */
    static final String[] NAMES={"Core 0 \u00b7 efficiency A510 2.0 GHz","Core 1 \u00b7 efficiency A510 2.0 GHz",
        "Core 2 \u00b7 efficiency A510 2.0 GHz","Core 3 \u00b7 performance A715 2.8 GHz","Core 4 \u00b7 performance A715 2.8 GHz",
        "Core 5 \u00b7 performance A715 2.8 GHz","Core 6 \u00b7 performance A715 2.8 GHz","Core 7 \u00b7 prime X3 3.2 GHz"};

    /** A taskset list ("0-2,5", "3-7"); empty or without a core of this chip: every core. */
    static boolean[] parse(String list) {
        boolean[] on=new boolean[NAMES.length];
        boolean any=false;
        for (String part:(list==null ? "" : list).split(",")) {
            try {
                String[] range=part.trim().split("-");
                int from=Integer.parseInt(range[0].trim()), to=range.length>1 ? Integer.parseInt(range[1].trim()) : from;
                for (int i=Math.max(0,from);i<=Math.min(on.length-1,to);++i) any=on[i]=true;
            } catch (NumberFormatException ignored) {}
        }
        if (!any) java.util.Arrays.fill(on,true);
        return on;
    }
    static int count(boolean[] on) { int n=0; for (boolean b:on) if (b) ++n; return n; }
    /** The list for these cores: empty when it is all of them. */
    static String list(boolean[] on) {
        if (count(on)==on.length) return "";
        StringBuilder list=new StringBuilder();
        for (int i=0;i<on.length;++i) if (on[i]) list.append(list.length()>0 ? "," : "").append(i);
        return list.toString();
    }
    /** The setting with one core switched; the last core stays on. */
    static String flip(String list,int core) {
        boolean[] on=parse(list);
        on[core]=!on[core];
        if (count(on)==0) on[core]=true;
        return list(on);
    }
}
