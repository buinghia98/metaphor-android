// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

/** The other title's graphics settings: which take effect while the game runs, which need a restart, and the file the
 *  running game reads (metaphor/graphics.state, gpu/shim/bbport_live.h). No Android classes. */
final class GraphicsRule {
    private GraphicsRule() {}
    /** metaphor.ini's keys that the game takes at once, with their values when the file lacks them. */
    static final String[][] LIVE={{"show_fps","0"},{"upscaler","off"},{"preset","3"},{"sharpen","0"},{"sharpness","0.50"},
        {"effects","full"},{"smaa","1"},{"aa",""},{"soft_half","1"},{"submit_within_frame","1"},
        {"fps_limit","30"},{"vsync","0"},{"thor_cpus",""},{"texture_quality","auto"},{"distant_models","exact"},
        {"output_res","1920x1080"},{"screen_shape","1"}};
    /** The keys read when the game starts. */
    static final String[][] RESTART={{"aspect_ratio","16:9"},{"frame_generation","0"},{"gpu_driver","auto"}};

    private static String value(Map<String,String> m,String[] key) {
        String v=m.get(key[0]);
        return v==null ? key[1] : v;
    }
    /** The keys that differ from what the running game was started with and take effect only at its next start; none
     *  without a running game (running null). */
    static Set<String> pending(Map<String,String> running,Map<String,String> now) {
        Set<String> out=new LinkedHashSet<>();
        if (running!=null) for (String[] key:RESTART) if (!value(running,key).equals(value(now,key))) out.add(key[0]);
        // On a screen that is not 16:9 the game is started for its picture's shape: from native to a fixed size (16:9)
        // or back, the cameras and shaders change with it.
        if (running!=null && "1".equals(running.get(DISPLAY_SHAPED)) && shaped(running)!=shaped(now)) out.add("output_res");
        if (nativeWaits(running,now)) out.add(MODEL);
        return out;
    }
    // ---- PORT-PAD3 Native FG (docs/mt/framegen.md): a model of the Bloodframe page, but an engine of the game's own library ----
    private static final String MODEL="lsfg_model";
    static final String NATIVE="native";
    /** Native FG is the model and frame generation is on. */
    static boolean nativeFg(Map<String,String> ini) {
        String times=ini.get("lsfg_multiplier");
        return NATIVE.equals(ini.get(MODEL)) && times!=null && times.matches("[234]");
    }
    /** Chosen in a game that was started without it: the figures' motion and the cache of its own are made at the start
     *  (run-metaphor.sh), so it waits for the next one. Off, and on again in a game started with it, are live. */
    static boolean nativeWaits(Map<String,String> running,Map<String,String> now) {
        return running!=null && nativeFg(now) && !nativeFg(running);
    }
    /** The screen shows this many pictures for one of the game's (ready: the model's files are there; Native FG needs none). */
    static int pictures(Map<String,String> ini,boolean ready) {
        if (nativeFg(ini)) return 2;
        String times=ini.get("lsfg_multiplier");
        if (times!=null && times.matches("[234]") && ready && !NATIVE.equals(ini.get(MODEL))) return Integer.parseInt(times);
        return "1".equals(ini.get("frame_generation")) ? 2 : 1;
    }
    /** What of Native FG does not apply with these settings, in the player's words; empty when all of it does. */
    static String nativeLimits(Map<String,String> ini) {
        String upscaler=ini.get("upscaler"), size=ini.get("output_res");
        java.util.regex.Matcher m=java.util.regex.Pattern.compile("(\\d+)x(\\d+)").matcher(size==null || size.isEmpty() ? "1920x1080" : size);
        if (upscaler==null || upscaler.isEmpty() || upscaler.equals("off")) {
            if ("taa".equals(ini.get("aa")))
                return "Without Snapdragon GSR 1, speech bubbles and floating words stay in the scene: they are generated with it and may tear.";
            if (m.matches() && Integer.parseInt(m.group(2))<1080)
                return "Upscaling is off: below 1080p output Native FG then generates nothing yet. Choose the 1080p output, or Snapdragon GSR 1, on the Graphics page.";
            if ("native".equals(size) && !"0".equals(ini.get("screen_shape")))
                return "Upscaling is off: with the Display native output on a screen that is not 16:9, Native FG then generates nothing. 1080p does.";
            return "Upscaling is off: Native FG without an upscaler is new and has not been tried on a device yet. If no frames are generated, choose Snapdragon GSR 1 on the Graphics page.";
        }
        if (m.matches() && Integer.parseInt(m.group(2))<1080)
            return "Below 1080p output the interface, speech bubbles and floating words are not kept apart: they may tear while you turn.";
        if ("native".equals(size) && !"0".equals(ini.get("screen_shape")))
            return "With the Display native output on a screen that is not 16:9, speech bubbles and floating words stay in the scene and may tear. 1080p keeps them apart.";
        if (!upscaler.equals("sgsr1"))
            return "Without Snapdragon GSR 1, speech bubbles and floating words stay in the scene: they go through the upscaler and are generated with it, and may tear.";
        if ("0".equals(ini.get("preset")))
            return "At the Native render resolution, speech bubbles and floating words stay in the scene and may tear.";
        return "";
    }
    // ---- The screen's shape (docs/mt/screen-shape.md; the same rules as src/screen_shape.h) ----
    /** Shapes past these get bars. */
    static final double NARROWEST=3.0/4, WIDEST=32.0/9;
    /** Put into what the running game was started with when the display is not 16:9 (not a key of metaphor.ini). */
    static final String DISPLAY_SHAPED="display_shaped";
    /** Whether these settings give the picture the screen's own shape: the native output, unless screen_shape=0. */
    static boolean shaped(Map<String,String> ini) {
        return "native".equals(ini.get("output_res")) && !"0".equals(ini.get("screen_shape"));
    }
    /** The shape shown on a screen of w x h: its own within the limits, 16/9 exactly within 1 % and for no size. */
    static double shapeOf(int w,int h) {
        if (w<=0 || h<=0) return 16/9.0;
        double shape=Math.max(NARROWEST,Math.min(WIDEST,(double)w/h));
        return Math.abs(shape/(16/9.0)-1)<0.01 ? 16/9.0 : shape;
    }
    /** The shape the game is started for on a screen of w x h: the screen's, or that of screen_override=WxH in
     *  metaphor.ini (to look at another screen's picture on this one; shown with bars). */
    static double shapeFor(Map<String,String> ini,int w,int h) {
        String o=ini.get("screen_override");
        if (o!=null && o.matches("\\d{3,5}x\\d{3,5}")) {
            int x=o.indexOf('x');
            return shapeOf(Integer.parseInt(o.substring(0,x)),Integer.parseInt(o.substring(x+1)));
        }
        return shapeOf(w,h);
    }
    /** The largest picture of this shape inside w x h, even numbers where it is smaller than the screen. */
    static int[] fit(double shape,int w,int h) {
        int fw=w, fh=h;
        if (fw>fh*shape) fw=(int)Math.round(fh*shape); else fh=(int)Math.round(fw/shape);
        return new int[]{Math.max(1,Math.min(w,fw)),Math.max(1,Math.min(h,fh))};
    }

    /** Of those, what the Graphics page answers for: not Native FG, which the Bloodframe page asked about. */
    static Set<String> onGraphicsPage(Set<String> pending) {
        Set<String> out=new LinkedHashSet<>(pending);
        out.remove(MODEL);
        return out;
    }
    static String button(Set<String> pending) { return pending.isEmpty() ? "Done" : "Apply & restart"; }

    /** The second line's mark of a side menu row whose page holds such a change, else null. */
    static final String MENU_MARK="After a restart";
    /** The GPU driver row (driver true) or the Graphics row (any other key). */
    static String menuMark(Set<String> pending,boolean driver) {
        for (String key:pending) if (!key.equals(MODEL) && key.equals("gpu_driver")==driver) return MENU_MARK;
        return null;
    }
    /** The same for the Bloodframe row. */
    static String frameGenMark(Set<String> pending) { return pending.contains(MODEL) ? MENU_MARK : null; }

    /** The Anti-aliasing row's value: the key aa when it names one, else what smaa=0/1 of an older file says
     *  (gpu/shim/bbport_live.h follows the same rule). */
    static String aa(String aa,String smaa) {
        if ("off".equals(aa) || "smaa".equals(aa) || "taa".equals(aa)) return aa;
        return "0".equals(smaa) ? "off" : "smaa";
    }

    /** The final picture's pixel size for output_res on a surface of fitW x fitH: the surface's own for "native", else
     *  the chosen height with the surface's shape, even numbers. */
    static int[] screen(String outputRes,int fitW,int fitH) {
        int[] own={fitW,fitH};
        if (outputRes==null || !outputRes.matches("\\d{3,4}x\\d{3,4}")) return outputRes==null ? screen("1920x1080",fitW,fitH) : own;
        int h=Integer.parseInt(outputRes.substring(outputRes.indexOf('x')+1));
        if (h<180 || h>2304 || fitW<=0 || fitH<=0) return own;
        int w=(int)Math.round((double)h*fitW/fitH);
        return new int[]{Math.max(320,Math.min(4096,w&~1)),h&~1};
    }
    /** graphics.state for these settings, on a surface of fitW x fitH. */
    static String state(Map<String,String> ini,int fitW,int fitH) { return state(ini,fitW,fitH,null,null); }
    /** The same for the game started with `running`. `before` is the file as it is: lines of keys the app does not know, written
     *  by hand while testing (docs/mt/upscale.md), stay. */
    static String state(Map<String,String> ini,int fitW,int fitH,Map<String,String> running,String before) {
        StringBuilder b=new StringBuilder();
        Set<String> own=new LinkedHashSet<>(java.util.Arrays.asList("screen","native_fg","end"));
        for (String[] key:LIVE) own.add(key[0]);
        int[] size=screen(value(ini,new String[]{"output_res","1920x1080"}),fitW,fitH);
        for (String[] key:LIVE) {
            if (key[0].equals("output_res")) { b.append("screen=").append(size[0]).append('x').append(size[1]).append('\n'); continue; }
            String v=value(ini,key).replace('\n',' ');
            if (key[0].equals("upscaler") && v.equals("taa")) v="taau";
            b.append(key[0]).append('=').append(v).append('\n');
        }
        boolean generates=nativeFg(ini) && !nativeWaits(running,ini);
        b.append("native_fg=").append(generates ? 1 : 0).append('\n');
        if (running!=null && nativeFg(running)) {
            // What the start turned on for Native FG goes with it: another model or none is to look as without it. Back on, the
            // lines are gone and the start's values hold again. While it stays on, a line by hand stays too.
            boolean was=before!=null && ("\n"+before).contains("\nnative_fg=1\n");
            if (!generates || !was) { own.add("native_fg_world"); own.add("object_motion"); }
            if (!generates) {
                b.append("native_fg_world=0\n");
                if (!"1".equals(ini.get("object_motion"))) b.append("object_motion=0\n");
            }
        }
        if (before!=null) for (String line:before.split("\n")) {
            int eq=line.indexOf('=');
            // (The game reads 2048 bytes; without its last line the file counts for nothing.)
            if (eq>0 && !own.contains(line.substring(0,eq)) && b.length()+line.length()<1900) b.append(line).append('\n');
        }
        return b.append("end=1\n").toString();
    }
}
