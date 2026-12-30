// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.LinkedHashMap;
import java.util.Map;

public final class GraphicsRuleTest {
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); }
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
        check(GraphicsRule.screen("junk",800,600)[0]==800 && GraphicsRule.screen(null,1920,1080)[1]==1080,"unknown");
        check(GraphicsRule.state(new LinkedHashMap<>(),1920,1080).contains("screen=1920x1080\n"),"the size in the file");
        // Anti-aliasing: the key aa wins, an older file has smaa=0/1 alone.
        check(GraphicsRule.aa("","1").equals("smaa") && GraphicsRule.aa("","0").equals("off"),"smaa alone");
        check(GraphicsRule.aa("taa","1").equals("taa") && GraphicsRule.aa("smaa","0").equals("smaa") && GraphicsRule.aa("off","1").equals("off"),"aa wins");
        check(GraphicsRule.aa("junk","0").equals("off"),"an unknown value says nothing");
        now.clear(); now.put("aa","taa");
        check(GraphicsRule.state(now,1920,1080).contains("smaa=1\naa=taa\n"),"told to the game");
        check(GraphicsRule.pending(new LinkedHashMap<>(),now).isEmpty(),"and live");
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
