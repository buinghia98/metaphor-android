// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.LinkedHashMap;
import java.util.Map;

public final class GraphicsRuleTest {
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); }
    static Map<String,String> ini(String... pairs) {
        Map<String,String> m=new LinkedHashMap<>();
        for (String p:pairs) m.put(p.substring(0,p.indexOf('=')),p.substring(p.indexOf('=')+1));
        return m;
    }
    /** args: a folder with NAME.ini and the NAME.state the launch script made of it (test_run_script.sh, MT_STATES). */
    static void nativeFg(String[] args) {
        Map<String,String> off=ini("lsfg_multiplier=0","lsfg_model=native"), lsfg=ini("lsfg_multiplier=3","lsfg_model=lsfg"),
            on=ini("lsfg_multiplier=2","lsfg_model=native","upscaler=sgsr1");
        check(!GraphicsRule.nativeFg(new LinkedHashMap<>()) && !GraphicsRule.nativeFg(off) && !GraphicsRule.nativeFg(lsfg) && GraphicsRule.nativeFg(on),"Native FG chosen");
        check(GraphicsRule.pictures(on,true)==2 && GraphicsRule.pictures(ini("lsfg_multiplier=4","lsfg_model=native"),true)==2,"always two pictures");
        check(GraphicsRule.pictures(lsfg,true)==3 && GraphicsRule.pictures(lsfg,false)==1 && GraphicsRule.pictures(off,true)==1
            && GraphicsRule.pictures(ini("frame_generation=1"),false)==2,"the others as before");
        check(GraphicsRule.state(new LinkedHashMap<>(),1920,1080).contains("native_fg=0\nend=1\n"),"off as shipped");
        check(GraphicsRule.state(on,1920,1080).contains("upscaler=sgsr1\n") && GraphicsRule.state(on,1920,1080).contains("native_fg=1\n"),"told to the game");
        // chosen in a game started without it: waits, and only the Bloodframe row says so
        java.util.Set<String> waits=GraphicsRule.pending(lsfg,on);
        check(GraphicsRule.frameGenMark(waits)!=null && GraphicsRule.menuMark(waits,false)==null && GraphicsRule.menuMark(waits,true)==null,"after a restart");
        check(GraphicsRule.state(on,1920,1080,lsfg,null).contains("native_fg=0\n") && !GraphicsRule.state(on,1920,1080,lsfg,null).contains("native_fg_world"),"not before it");
        check(GraphicsRule.pending(on,off).isEmpty() && GraphicsRule.pending(on,on).isEmpty() && GraphicsRule.pending(on,lsfg).isEmpty()
            && GraphicsRule.pending(null,on).isEmpty(),"off and back on are live");
        String left=GraphicsRule.state(lsfg,1920,1080,on,null);
        check(left.contains("native_fg=0\nnative_fg_world=0\nobject_motion=0\nend=1\n"),"what came with it goes with it");
        check(GraphicsRule.state(on,1920,1080,on,left).equals(GraphicsRule.state(on,1920,1080)),"and comes back");
        check(!GraphicsRule.state(ini("object_motion=1"),1920,1080,on,null).contains("object_motion"),"unless the figures' motion was asked for");
        // lines written by hand stay, the app's own are the app's, and never more than the game reads
        String hand=GraphicsRule.state(on,1920,1080,on,"upscaler=off\nnative_fg_layer=0\nnative_fg_view=7\nend=1\n");
        check(hand.contains("upscaler=sgsr1\n") && !hand.contains("upscaler=off") && hand.endsWith("native_fg_layer=0\nnative_fg_view=7\nend=1\n"),"by hand");
        String world=GraphicsRule.state(on,1920,1080,on,"native_fg=1\nnative_fg_world=1\nobject_motion=0\nend=1\n");
        check(world.endsWith("native_fg_world=1\nobject_motion=0\nend=1\n"),"by hand, while it is on");
        check(GraphicsRule.state(lsfg,1920,1080,on,world).equals(left),"not when it is turned off");
        // the Graphics page neither names nor makes the restart that Native FG waits for
        check(GraphicsRule.onGraphicsPage(waits).isEmpty() && GraphicsRule.button(GraphicsRule.onGraphicsPage(waits)).equals("Done"),"the Graphics page");
        check(GraphicsRule.onGraphicsPage(GraphicsRule.pending(lsfg,ini("lsfg_multiplier=2","lsfg_model=native","aspect_ratio=21:9"))).size()==1,"its own stay");
        StringBuilder much=new StringBuilder();
        for (int i=0;i<500;++i) much.append("key").append(i).append("=1\n");
        check(GraphicsRule.state(on,1920,1080,on,much.toString()).length()<2000 && GraphicsRule.state(on,1920,1080,on,much.toString()).endsWith("end=1\n"),"the size");
        // the texts
        check(GraphicsRule.nativeLimits(on).isEmpty(),"GSR 1 at 1080p: all of it");
        check(GraphicsRule.nativeLimits(ini("output_res=2560x1440","upscaler=sgsr1","preset=2")).isEmpty(),"and above");
        check(GraphicsRule.nativeLimits(ini("upscaler=off","output_res=native")).contains("generates nothing"),"no upscaler, another shape");
        for (Map<String,String> full:java.util.Arrays.asList(ini("upscaler=off"),new LinkedHashMap<String,String>(),ini("upscaler=off","output_res=2560x1440"),ini("output_res=native","screen_shape=0")))
            check(GraphicsRule.nativeLimits(full).contains("not smooth"),"no upscaler, 1080p and above");
        for (String size:new String[]{"output_res=1600x900","output_res=1280x720"})
            check(GraphicsRule.nativeLimits(ini("upscaler=off",size)).isEmpty(),"no upscaler, "+size+": all of it");
        for (String[] some:new String[][]{{"upscaler=sgsr1","preset=0"},{"upscaler=sgsr1","output_res=1280x720"},{"upscaler=sgsr1","output_res=native"},
                {"upscaler=fsr3","output_res=native"},{"upscaler=off","aa=taa","output_res=native"}})
            check(GraphicsRule.nativeLimits(ini(some)).contains("may tear"),"said: "+some[0]);
        for (String[] all:new String[][]{{"upscaler=fsr3","preset=1"},{"upscaler=gsr2"},{"upscaler=taau"},{"upscaler=fsr3","preset=0"},{"upscaler=fsr3","output_res=1600x900"},
                {"upscaler=off","aa=taa","output_res=1600x900"},{"upscaler=fsr3","output_res=native","screen_shape=0"}})
            check(GraphicsRule.nativeLimits(ini(all)).isEmpty(),"the words come after the upscale: "+all[0]);
        if (args.length>0) for (String name:new String[]{"shipped","native"}) try {
            Map<String,String> m=new LinkedHashMap<>();
            for (String line:java.nio.file.Files.readAllLines(java.nio.file.Paths.get(args[0],name+".ini")))
                if (line.indexOf('=')>0 && !line.startsWith("#")) m.put(line.substring(0,line.indexOf('=')),line.substring(line.indexOf('=')+1));
            String script=new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(args[0],name+".state")),"UTF-8");
            check(sorted(script).equals(sorted(GraphicsRule.state(m,1920,1080))),name+": the script's file is the app's:\n"+script+"\n"+GraphicsRule.state(m,1920,1080));
        } catch (java.io.IOException e) { throw new AssertionError(e); }
    }
    private static java.util.List<String> sorted(String text) { java.util.List<String> l=new java.util.ArrayList<>(java.util.Arrays.asList(text.split("\n"))); java.util.Collections.sort(l); return l; }
    public static void main(String[] args) {
        Map<String,String> running=new LinkedHashMap<>(), now=new LinkedHashMap<>();
        check(GraphicsRule.button(GraphicsRule.pending(running,now)).equals("Done"),"nothing changed");
        for (String[] key:GraphicsRule.LIVE) now.put(key[0],"9");
        check(GraphicsRule.pending(running,now).isEmpty(),"what is live never asks for a restart");
        now.put("fps_limit","40"); now.put("vsync","1"); now.put("thor_cpus","3-7");
        check(GraphicsRule.pending(running,now).isEmpty(),"frame limit, VSync and cores are live");
        now.put("gpu_driver","system");
        check(GraphicsRule.pending(running,now).contains("gpu_driver"),"a driver needs a restart");
        now.remove("gpu_driver");
        now.put("texture_quality","half"); now.put("distant_models","simpler");
        check(GraphicsRule.pending(running,now).isEmpty(),"texture quality and distant models are live");
        check(GraphicsRule.state(now,1920,1080).contains("texture_quality=half\ndistant_models=simpler\n"),"and told to the game");
        now.put("aspect_ratio","21:9");
        check(GraphicsRule.pending(running,now).contains("aspect_ratio"),"a start-time setting is marked");
        check(GraphicsRule.button(GraphicsRule.pending(running,now)).equals("Apply & restart"),"and the button says so");
        check(GraphicsRule.pending(null,now).isEmpty(),"without a game nothing needs a restart");
        now.put("aspect_ratio","16:9");
        check(GraphicsRule.pending(running,now).isEmpty(),"put back to the running value");
        now.clear();
        check(GraphicsRule.menuMark(GraphicsRule.pending(running,now),false)==null,"menu: nothing marked");
        now.put("gpu_driver","system");
        check(GraphicsRule.menuMark(GraphicsRule.pending(running,now),true)!=null
            && GraphicsRule.menuMark(GraphicsRule.pending(running,now),false)==null,"menu: the driver row only");
        now.clear(); now.put("aspect_ratio","21:9");
        check(GraphicsRule.menuMark(GraphicsRule.pending(running,now),false)!=null
            && GraphicsRule.menuMark(GraphicsRule.pending(running,now),true)==null,"menu: the Graphics row only");
        String state=GraphicsRule.state(new LinkedHashMap<>(),1920,1080);
        check(state.startsWith("show_fps=0\nupscaler=off\n") && state.endsWith("end=1\n"),"the state file");
        now.clear(); now.put("upscaler","taa");
        check(GraphicsRule.state(now,1920,1080).contains("upscaler=taau\n"),"the runtime's name");
        check(GraphicsRule.screen("native",1920,1080)[0]==1920 && GraphicsRule.screen("1280x720",1920,1080)[1]==720,"sizes");
        check(GraphicsRule.screen("2560x1440",2160,1080)[0]==2880,"the surface's shape");
        check(java.util.Arrays.equals(GraphicsRule.screen("1600x900",3392,1908),new int[]{1600,900}) && java.util.Arrays.equals(GraphicsRule.screen("1600x900",1920,1080),new int[]{1600,900}),"900p");
        check(GraphicsRule.screen("junk",800,600)[0]==800 && GraphicsRule.screen(null,1920,1080)[1]==1080,"unknown");
        check(GraphicsRule.state(new LinkedHashMap<>(),1920,1080).contains("screen=1920x1080\n"),"the size in the file");
        // Anti-aliasing: the key aa wins, an older file has smaa=0/1 alone.
        check(GraphicsRule.aa("","1").equals("smaa") && GraphicsRule.aa("","0").equals("off"),"smaa alone");
        check(GraphicsRule.aa("taa","1").equals("taa") && GraphicsRule.aa("smaa","0").equals("smaa") && GraphicsRule.aa("off","1").equals("off"),"aa wins");
        check(GraphicsRule.aa("junk","0").equals("off"),"an unknown value says nothing");
        now.clear(); now.put("aa","taa");
        check(GraphicsRule.state(now,1920,1080).contains("smaa=1\naa=taa\n"),"told to the game");
        check(GraphicsRule.pending(new LinkedHashMap<>(),now).isEmpty(),"and live");
        nativeFg(args);
        // The screen's shape.
        check(GraphicsRule.shapeOf(1920,1080)==16/9.0 && GraphicsRule.shapeOf(1918,1080)==16/9.0 && GraphicsRule.shapeOf(0,0)==16/9.0,"16:9");
        check(GraphicsRule.shapeOf(1240,1080)==1240/1080.0 && GraphicsRule.shapeOf(1080,2520)==0.75 && GraphicsRule.shapeOf(5120,1080)==32/9.0,"limits");
        for (double s=9/21.0;s<32/9.0+0.01;s*=1.013) {
            int h=1081, w=(int)(h*s)|1;
            int[] f=GraphicsRule.fit(GraphicsRule.shapeOf(w,h),w,h);
            check(f[0]<=w && f[1]<=h && (f[0]==w || f[1]==h),"fits "+w+"x"+h);
            double shown=f[0]/(double)f[1];
            check(Math.abs(shown/GraphicsRule.shapeOf(w,h)-1)<0.011,"keeps the shape at "+w+"x"+h);
        }
        int[] dmg=GraphicsRule.fit(16/9.0,1240,1080), own=GraphicsRule.fit(GraphicsRule.shapeOf(1240,1080),1240,1080);
        check(dmg[0]==1240 && dmg[1]==698 && own[0]==1240 && own[1]==1080,"the handheld");
        Map<String,String> started=new LinkedHashMap<>(), changed=new LinkedHashMap<>();
        started.put("output_res","native"); changed.put("output_res","1920x1080");
        check(GraphicsRule.pending(started,changed).isEmpty(),"a 16:9 display: live as before");
        started.put(GraphicsRule.DISPLAY_SHAPED,"1");
        check(GraphicsRule.pending(started,changed).contains("output_res"),"another shape: after a restart");
        changed.put("output_res","native");
        check(GraphicsRule.pending(started,changed).isEmpty(),"put back");
        Map<String,String> other=new LinkedHashMap<>();
        check(GraphicsRule.shapeFor(other,1240,1080)==1240/1080.0,"no override");
        other.put("screen_override","2400x1080");
        check(GraphicsRule.shapeFor(other,1240,1080)==2400/1080.0,"another screen's shape");
        other.put("screen_override","nonsense");
        check(GraphicsRule.shapeFor(other,1240,1080)==1240/1080.0,"not a size");
        System.out.println("PASS: graphics rule");
    }
}
