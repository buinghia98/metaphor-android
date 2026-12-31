package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Typeface;
import android.view.View;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.BufferedReader;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/** Graphics settings for the Thor, kept in metaphor.ini (run-bionic.sh reads them at start: scene
 *  size, upscaler, the game's effect patches). Other lines and comments of the file are kept. */
final class SettingsDialog {
    /** The output sizes depend on the aspect ratio (aspect_ratio) and the display; see outputs(). Legacy
     *  output_res values (1920x1080, 1280x720, 854x480) load as they are. 1080p (1080 lines at the chosen aspect ratio) is the default. */
    private static final String[] ASPECT_VALUES={"auto","4:3","16:10","16:9","21:9","32:9"};
    private static final double[] ASPECT_RATIOS={0,4/3.0,16/10.0,16/9.0,21/9.0,32/9.0};
    private static final int ASPECT_DEFAULT=0, OUTPUT_DEFAULT_HEIGHT=1080;
    private static final int[] OUTPUT_HEIGHTS={360,480,540,720,900,1080,1440};
    private static final String[] PRESET_NAMES={"Native","Quality","Balanced","Performance","Ultra performance","Potato"};
    private static final double[] PRESET_SCALES={1.0,1.5,1.7,2.0,3.0,4.0};
    private static int scene(int v,int preset) { return Math.max(2,(int)Math.rint(v/PRESET_SCALES[preset]/2)*2); }
    private static String presetName(int[] output,int preset) {
        return PRESET_NAMES[preset]+" ("+scene(output[0],preset)+"×"+scene(output[1],preset)+")";
    }
    /** The device's physical display in landscape, long side first (the game surface covers all of it,
     *  cutout included: MainActivity lays the window out in the short-edge cutout area, immersive). */
    static int[] displaySize(Activity activity) {
        int w, h;
        android.view.WindowManager wm=activity.getWindowManager();
        if (android.os.Build.VERSION.SDK_INT>=30) {
            android.graphics.Rect r=wm.getMaximumWindowMetrics().getBounds(); w=r.width(); h=r.height();
        } else {
            android.graphics.Point p=new android.graphics.Point(); wm.getDefaultDisplay().getRealSize(p); w=p.x; h=p.y;
        }
        return new int[]{Math.max(w,h),Math.min(w,h)};
    }
    /** The aspect (width/height) of an aspect_ratio value on a display; missing: auto; unknown values: 16:9. */
    static double aspectOf(String value,int[] display) {
        if (value==null || value.isEmpty()) value="auto";
        for (int i=0;i<ASPECT_VALUES.length;++i) if (ASPECT_VALUES[i].equals(value))
            return i==0 ? display[0]/(double)display[1] : ASPECT_RATIOS[i];
        return 16/9.0;
    }
    /** "20:9" for a display's own ratio: the nearest simple ratio, else "2.13:1". */
    private static String ratioName(int[] d) {
        double r=d[0]/(double)d[1];
        String[] names={"4:3","16:10","16:9","19.5:9","20:9","21:9","32:9"};
        double[] values={4/3.0,1.6,16/9.0,19.5/9,20/9.0,21/9.0,32/9.0};
        for (int i=0;i<names.length;++i) if (Math.abs(r/values[i]-1)<0.012) return names[i];
        return String.format(Locale.ROOT,"%.2f:1",r);
    }
    /** The output sizes {w,h} for an aspect: index 0 is the display native one; then the heights no larger than
     *  the display in either dimension (and the legacy 1080p at 16:9), widths = height x aspect, even. */
    static List<int[]> outputs(double aspect,int[] display) {
        List<int[]> list=new ArrayList<>();
        list.add(new int[]{display[0]&~1,display[1]&~1});
        List<Integer> heights=new ArrayList<>();
        for (int h:OUTPUT_HEIGHTS) heights.add(h);
        if (!heights.contains(display[1]&~1)) heights.add(display[1]&~1);
        java.util.Collections.sort(heights);
        for (int h:heights) {
            int w=(int)Math.round(h*aspect/2)*2;
            boolean legacy=h==1080 && w==1920;
            if (!legacy && (w>display[0] || h>display[1])) continue;
            boolean dup=false;
            for (int[] o:list) if (o[0]==w && o[1]==h) dup=true;
            if (!dup) list.add(new int[]{w,h});
        }
        return list;
    }
    private static final String[][] EFFECTS={
        {"effect_chromatic_aberration","Chromatic aberration","1"},
        {"effect_dof","Depth of field","1"},
        {"effect_motion_blur","Motion blur","1"},
        {"effect_ssao","Ambient occlusion (SSAO)","1"},
        {"effect_game_aa","Game's own anti-aliasing","1"},
        {"effect_dynamic_shadows","Shadows from dynamic lights","1"},
        {"effect_ssr","Screen-space reflections (not in the original)","0"},
    };
    // FSR 4 (INT8) is not offered: ~470 ms a frame and a black scene on the Adreno 740 (run-bionic.sh).
    /** Game settings: the game patches run-bionic.sh applies at start (patch-parts), as upstream's
     *  System menu pages and launcher offer them: {key, title, note, default}. */
    private static final String[][] GAME_PATCHES={
        {"skip_network_choice","Skip the online/offline screen","Start straight at the main menu, offline. Leave off to choose online play at the title screen.","0"},
        {"skip_intro","Skip startup intros","The logos and intro movie at start","0"},
        {"debug_camera","Free camera","Toggle it with Cross + L3","0"},
        {"debug_menu","Debug menu","The game's own debug menu; needs its font files","0"},
    };
    /** Cheats: code hooks of the game applied at start (build_patch_parts.py, run-bionic.sh). */
    private static final String[][] CHEATS={
        {"cheat_health","Infinite health","Your HP refills to full every frame","0"},
        {"cheat_items","Infinite blood vials and items","Using a blood vial, bullet or other item leaves its count as it was "
            +"(items moved to storage or given away stay too)","0"},
    };
    private static final String[] UPSCALER_VALUES=Title.TAAU ? new String[]{"off","fsr3","gsr2","taau","sgsr1"} : new String[]{"off","fsr3","gsr2"};
    private static final String[] UPSCALER_NAMES=Title.TAAU ? new String[]{"Off","FSR 3.1",
        "Snapdragon GSR 2\nQualcomm's upscaler made for Adreno; lighter than FSR 3.1","TAAU\nTemporal upscaling",
        "Snapdragon GSR 1\nSharpens each picture by itself: the lightest one, without trails"} : new String[]{"Off","FSR 3.1",
        "Snapdragon GSR 2\nQualcomm's upscaler made for Adreno; lighter than FSR 3.1"};
    private static final int FSR3=1;
    private static final String[] AA_VALUES={"off","smaa","taa"};
    private static final String[] FPS_VALUES=Title.PATCHES ? new String[]{"30","40","45","60","0"} : new String[]{"30","40","60","90","120"};
    private static final String[] FPS_NAMES=Title.PATCHES ? new String[]{"30","40","45","60","Unlimited"} : FPS_VALUES;
    /** The game's language (language, PS4 system language ids; run-bionic.sh exports BB_LANGUAGE): English (US), 1, is the default. */
    private static final String[] LANG_VALUES={"1","18","2","4","5","3","20","7","17","6","8","16","19","13","14","15","12","0","9","10","11"};
    private static final String[] LANG_NAMES={"English (US)","English (UK)","Fran\u00e7ais (French)","Deutsch (German)","Italiano (Italian)",
        "Espa\u00f1ol, Espa\u00f1a (Spanish, Spain)","Espa\u00f1ol, Latinoam\u00e9rica (Spanish, Latin America)",
        "Portugu\u00eas, Portugal (Portuguese, Portugal)","Portugu\u00eas, Brasil (Portuguese, Brazil)","Nederlands (Dutch)",
        "\u0420\u0443\u0441\u0441\u043a\u0438\u0439 (Russian)","Polski (Polish)","T\u00fcrk\u00e7e (Turkish)","Svenska (Swedish)","Dansk (Danish)",
        "Norsk (Norwegian)","Suomi (Finnish)","\u65e5\u672c\u8a9e (Japanese)","\ud55c\uad6d\uc5b4 (Korean)",
        "\u7e41\u9ad4\u4e2d\u6587 (Chinese, Traditional)","\u7b80\u4f53\u4e2d\u6587 (Chinese, Simplified)"};
    /** The English name of a language id ("German"; English (US) for an unknown one), for the drawer. */
    static String languageName(String id) {
        String n=LANG_NAMES[indexOf(LANG_VALUES,id,0)];
        return n.startsWith("English") ? n : n.substring(n.lastIndexOf('(')+1,n.length()-1);
    }
    private static final String[] LOD_VALUES={"-2","0","1","2"};
    private static final String[] LOD_NAMES={"Highest","Game default","Lower","Lowest"};
    /** texture_quality: big mipmapped textures leave out their top levels (half: one, quarter: two); auto (the default) is half on a
     *  phone with 12 GB of RAM or less. run-bionic.sh turns it into BB_TEXTURE_QUALITY; it applies at the next start. */
    private static final String[] TEXTURE_VALUES={"auto","full","half","quarter"};
    private static final String[] TEXTURE_NAMES={"Auto (half up to 12 GB of RAM)","Full","Half","Quarter"};

    private final Activity activity;
    private final File file;
    private final Runnable restart;
    private final Map<String,String> values=new LinkedHashMap<>();
    private final List<String> lines=new ArrayList<>();

    SettingsDialog(Activity activity,File file,Runnable restart) {
        this.activity=activity; this.file=file; this.restart=restart;
    }

    private int dp(float n) { return Math.round(n*activity.getResources().getDisplayMetrics().density); }
    private String get(String key,String fallback) { String v=values.get(key); return v==null || v.isEmpty() ? fallback : v; }

    private void load() {
        values.clear(); lines.clear();
        if (!file.isFile()) return;
        try { // a file of NUL bytes (a hard reset before it was synced) reads as an empty one
            for (String line:SafeWrite.readLines(file)) {
                lines.add(line);
                int eq=line.indexOf('=');
                if (eq>0 && !line.startsWith("#")) values.put(line.substring(0,eq).trim(),line.substring(eq+1).trim());
            }
        } catch (Exception ex) { android.util.Log.e("Metaphor","settings: "+ex); }
    }
    /** Changed keys replace their lines; new keys are appended. Written whole and synced, then renamed. */
    private boolean save(Map<String,String> changed) {
        List<String> out=new ArrayList<>();
        Map<String,String> pending=new LinkedHashMap<>(changed);
        for (String line:lines) {
            int eq=line.indexOf('=');
            String key=eq>0 && !line.startsWith("#") ? line.substring(0,eq).trim() : null;
            if (key!=null && pending.containsKey(key)) out.add(key+"="+pending.remove(key));
            else out.add(line);
        }
        for (Map.Entry<String,String> e:pending.entrySet()) out.add(e.getKey()+"="+e.getValue());
        try { SafeWrite.writeLines(file,out); }
        catch (Exception ex) { android.util.Log.e("Metaphor","settings: "+ex); return false; }
        return true;
    }
    /** One setting, written at once (the GPU driver menu). Before the first start the file is
     *  the defaults (metaphor.default.ini, as run-bionic.sh would copy it) plus this line. */
    /** Saves the FPS counter's switch and tells the running game (metaphor/fps.state, read twice a second). */
    void showFps(boolean on) { setLive("show_fps",on ? "1" : "0"); }
    /** One setting the running game takes at once (GraphicsRule.LIVE). */
    void setLive(String key,String value) {
        if (set(key,value)) tellGame();
        else android.util.Log.e("Metaphor","settings: "+key+" not saved");
    }
    /** The other title's running game follows metaphor/graphics.state (written aside and renamed). */
    /** The other title's surface: 16:9 inside the display. */
    private int[] fitted() {
        int[] d=displaySize(activity);
        // The running game's picture keeps the shape it was started with.
        if (GraphicsRule.shaped(running!=null ? running : read())) {
            int[] f=GraphicsRule.fit(GraphicsRule.shapeFor(running!=null ? running : read(),d[0],d[1]),d[0],d[1]);
            return new int[]{f[0]&~1,f[1]&~1};
        }
        return d[0]*9>d[1]*16 ? new int[]{d[1]*16/9&~1,d[1]} : new int[]{d[0],d[0]*9/16&~1};
    }
    void restartGame() { restart.run(); }
    void tellGame() {
        Map<String,String> now=read();
        // A change of the picture's shape waits for the restart: the running game keeps its size.
        if (GraphicsRule.pending(running,now).contains("output_res")) now.put("output_res",running.get("output_res"));
        File state=new File(file.getParentFile(),"graphics.state");
        String before=null;
        if (running!=null) try { before=SafeWrite.readText(state); } catch (java.io.IOException ignored) {}
        try { SafeWrite.write(state,GraphicsRule.state(now,fitted()[0],fitted()[1],running,before)); }
        catch (java.io.IOException e) { android.util.Log.w("Metaphor","graphics.state: "+e); }
    }
    /** metaphor.ini as the running game was started with it (the other title; null: no game). */
    Map<String,String> running;
    /** Run when the frame limit changed: the screen's refresh rate follows it. */
    Runnable screen;
    boolean set(String key,String value) {
        Map<String,String> changed=new LinkedHashMap<>(); changed.put(key,value); return setAll(changed);
    }
    /** Several settings, written together (the Frame generation menu). */
    boolean setAll(Map<String,String> changed) {
        File defaults=new File(file.getParentFile(),"metaphor.default.ini");
        SafeWrite.repair(file); // all NUL bytes: missing, so the defaults below
        if (!file.isFile() && defaults.isFile())
            try { SafeWrite.write(file,java.nio.file.Files.readAllBytes(defaults.toPath())); }
            catch (Exception ex) { android.util.Log.e("Metaphor","settings: "+ex); }
        load(); return save(changed);
    }
    /** The settings as they are in the file now. */
    Map<String,String> read() { load(); return new LinkedHashMap<>(values); }

    private TextView heading(LinearLayout box,String title) {
        TextView t=new TextView(activity); t.setText(title); t.setTextSize(15);
        t.setTypeface(Typeface.DEFAULT,Typeface.BOLD); t.setPadding(0,dp(14),0,dp(4));
        box.addView(t); return t;
    }
    private Switch toggle(LinearLayout box,String title,boolean on) {
        Switch s=new Switch(activity); s.setText(title); s.setChecked(on); s.setTextSize(15);
        s.setPadding(0,dp(6),0,dp(6)); box.addView(s); return s;
    }
    private RadioGroup choices(LinearLayout box,String[] names,int selected) {
        RadioGroup g=new RadioGroup(activity);
        for (int i=0;i<names.length;++i) {
            RadioButton b=new RadioButton(activity); b.setId(View.generateViewId()); b.setText(names[i]); b.setTextSize(15);
            g.addView(b); if (i==selected) g.check(b.getId());
        }
        box.addView(g); return g;
    }
    private static int indexOf(String[] values,String value,int fallback) {
        for (int i=0;i<values.length;++i) if (values[i].equals(value)) return i;
        return fallback;
    }
    private static int[] parseSize(String v) {
        java.util.regex.Matcher m=java.util.regex.Pattern.compile("(\\d+)x(\\d+)").matcher(v==null ? "" : v.trim());
        return m.matches() ? new int[]{Integer.parseInt(m.group(1)),Integer.parseInt(m.group(2))} : null;
    }
    private long totalMemory() {
        try {
            android.app.ActivityManager.MemoryInfo info=new android.app.ActivityManager.MemoryInfo();
            ((android.app.ActivityManager)activity.getSystemService(Activity.ACTIVITY_SERVICE)).getMemoryInfo(info);
            return info.totalMem;
        } catch (Exception ex) { return 0; }
    }
    private static int checkedIndex(RadioGroup g) {
        for (int i=0;i<g.getChildCount();++i) if (((RadioButton)g.getChildAt(i)).isChecked()) return i;
        return -1;
    }

    void show() {
        load();
        LinearLayout box=new LinearLayout(activity); box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24),dp(4),dp(24),dp(8));

        final int[] display=displaySize(activity);
        heading(box,"Aspect ratio");
        String[] aspectNames={"Auto (display, "+ratioName(display)+")","4:3","16:10","16:9","21:9","32:9"};
        final RadioGroup aspects=choices(box,aspectNames,indexOf(ASPECT_VALUES,Title.PATCHES ? get("aspect_ratio","") : "16:9",ASPECT_DEFAULT));
        TextView aspectNote=new TextView(activity); aspectNote.setTextSize(13); aspectNote.setAlpha(0.7f);
        aspectNote.setText("16:9 is the game's own. Wider ratios show more of the scene at the sides; Auto fills the whole screen "
            +"(the ratio of your display). Applies at the next start.");
        box.addView(aspectNote);
        if (!Title.PATCHES) { // other ratios than the game's 16:9 need hooks in the game's code
            box.getChildAt(box.indexOfChild(aspects)-1).setVisibility(View.GONE);
            aspects.setVisibility(View.GONE); aspectNote.setVisibility(View.GONE);
        }
        heading(box,"Output resolution");
        final RadioGroup outputs=new RadioGroup(activity);
        box.addView(outputs);
        final List<int[]> sizes=new ArrayList<>();
        final String[] wanted={get("output_res","1920x1080")}; // the saved value, then whatever is picked
        final TextView outputNote=new TextView(activity); outputNote.setTextSize(13); outputNote.setAlpha(0.7f);
        final long totalMem=totalMemory();
        final boolean lowMemory=totalMem>0 && totalMem<10L*1024*1024*1024; // a "12 GB" phone reports about 10.5-11 GiB
        final Runnable fillOutputs=() -> {
            int[] prev=sizes.isEmpty() || checkedIndex(outputs)<0 ? null : sizes.get(checkedIndex(outputs));
            boolean wasNative=prev!=null && checkedIndex(outputs)==0;
            int keepHeight=prev!=null ? prev[1] : -1;
            if (prev!=null) wanted[0]=wasNative ? "native" : prev[0]+"x"+prev[1];
            List<int[]> list=outputs(aspectOf(ASPECT_VALUES[Math.max(0,checkedIndex(aspects))],display),display);
            sizes.clear(); sizes.addAll(list);
            outputs.removeAllViews();
            int pick=-1;
            if ("native".equals(wanted[0]) && prev==null) pick=0;
            else if (prev==null || !wasNative) {
                // Saved value (or last pick) still offered: keep it; else the same height, nearest.
                int[] w=parseSize(wanted[0]);
                if (w!=null) { keepHeight=w[1]; for (int i=1;i<list.size();++i) if (list.get(i)[0]==w[0] && list.get(i)[1]==w[1]) pick=i; }
                if (pick<0 && keepHeight>0) { int best=Integer.MAX_VALUE; for (int i=1;i<list.size();++i) { int dd=Math.abs(list.get(i)[1]-keepHeight); if (dd<best) { best=dd; pick=i; } } }
            } else pick=0;
            if (pick<0) { for (int i=1;i<list.size();++i) if (list.get(i)[1]==OUTPUT_DEFAULT_HEIGHT) pick=i; }
            if (pick<0) pick=0;
            for (int i=0;i<list.size();++i) {
                int[] o=list.get(i);
                RadioButton b=new RadioButton(activity); b.setId(View.generateViewId()); b.setTextSize(15);
                b.setText(i==0 ? "Display native ("+o[0]+"×"+o[1]+")" : o[1]+"p ("+o[0]+"×"+o[1]+")");
                outputs.addView(b); if (i==pick) outputs.check(b.getId());
            }
        };
        aspects.setOnCheckedChangeListener((g,id) -> fillOutputs.run());
        fillOutputs.run();
        final Runnable outputHint=() -> {
            int[] o=sizes.get(Math.max(0,checkedIndex(outputs)));
            String text=Title.PATCHES ? "Higher output looks sharper but costs more GPU time; the upscaler renders the scene smaller and fills it. "
                +"Outputs above 1080p use more memory. Applies at the next start."
                : "Below 1080p the game is drawn at this size, which is faster and looks softer. With Upscaling on, the scene is drawn at "
                +"the Render resolution's share of it and the upscaler rebuilds it; the effects and the interface after that are drawn "
                +"at this size. Above 1080p only the finished picture is larger, and uses more memory.";
            if ((o[1]>1080 || o[0]>1920) && lowMemory)
                text+="\n\nThis device has under 12 GB of RAM: this output may run out of memory.";
            outputNote.setText(text);
        };
        box.addView(outputNote);
        heading(box,"Upscaling");
        final RadioGroup upscalers=choices(box,UPSCALER_NAMES,indexOf(UPSCALER_VALUES,"taa".equals(get("upscaler","")) ? "taau" : get("upscaler",Title.PATCHES ? "gsr2" : "off"),Title.PATCHES ? 1 : 0));
        // The game's own anti-aliasing, the player's choice with the upscaler off (the other title).
        final LinearLayout smooth=new LinearLayout(activity); smooth.setOrientation(LinearLayout.VERTICAL); box.addView(smooth);
        if (Title.PATCHES) smooth.setVisibility(View.GONE);
        heading(smooth,"Anti-aliasing");
        // The key aa says which; a file from before TAA has smaa=0/1 alone (GraphicsRule.aa).
        final RadioGroup aa=choices(smooth,new String[]{"Off","SMAA","TAA"},indexOf(AA_VALUES,GraphicsRule.aa(get("aa",""),get("smaa","1")),1));
        final TextView aaNote=new TextView(activity); aaNote.setTextSize(13); aaNote.setAlpha(0.7f);
        smooth.addView(aaNote);
        heading(box,"Render resolution");
        int preset=0;
        try { preset=Math.max(0,Math.min(PRESET_NAMES.length-1,Integer.parseInt(get("preset","3")))); } catch (NumberFormatException ignored) { preset=3; }
        // The other title's upscalers take the first five, down to a third (docs/mt/upscale.md).
        final RadioGroup presets=choices(box,Title.PATCHES ? PRESET_NAMES : java.util.Arrays.copyOf(PRESET_NAMES,5),Title.PATCHES ? preset : Math.min(preset,4));
        // FSR 3.1 and Lossless Scaling frame generation: one at a time. Lossless Scaling is set in the
        // Frame generation menu and applies at once; while it is on this switch is off and locked.
        final boolean lossless=get("lsfg_multiplier","0").matches("[234]");
        final boolean nativeOn=GraphicsRule.nativeFg(values);
        final Switch frameGen=toggle(box,"FSR 3.1 frame generation",!lossless && "1".equals(get("frame_generation","0")));
        TextView frameGenNote=new TextView(activity); frameGenNote.setTextSize(13); frameGenNote.setAlpha(0.7f);
        frameGenNote.setText("Shows a generated frame between each two (about twice the frames on screen); "
            +"adds about half a frame of input delay. Best with a steady frame rate."
            +(lossless ? "\n\nLossless Scaling frame generation is on (Frame generation in the menu): turn it off there to use this."
                : ""));
        box.addView(frameGenNote);
        if (!Title.PATCHES) { frameGen.setVisibility(View.GONE); frameGenNote.setVisibility(View.GONE); } // the runtime has it off for this title
        final TextView presetNote=new TextView(activity); presetNote.setTextSize(13); presetNote.setAlpha(0.7f);
        box.addView(presetNote);
        RadioGroup.OnCheckedChangeListener upscaling=(g,id) -> {
            int upscaler=checkedIndex(upscalers);
            int[] output=sizes.get(Math.max(0,checkedIndex(outputs)));
            // This title draws at the output's size up to 1080p (docs/mt/upscale.md "Output resolution").
            if (!Title.PATCHES && output[1]>1080) output=new int[]{1920,1080};
            boolean on=upscaler!=0;
            outputHint.run();
            ((RadioButton)upscalers.getChildAt(0)).setText("Off (render at "+output[0]+"×"+output[1]+")");
            for (int i=0;i<presets.getChildCount();++i) ((RadioButton)presets.getChildAt(i)).setText(presetName(output,i));
            for (int i=0;i<presets.getChildCount();++i) presets.getChildAt(i).setEnabled(on);
            frameGen.setEnabled(upscaler==FSR3 && !lossless);
            for (int i=0;i<aa.getChildCount();++i) aa.getChildAt(i).setEnabled(!on);
            aaNote.setText("sgsr1".equals(UPSCALER_VALUES[Math.max(0,upscaler)]) ? "Snapdragon GSR 1 smooths no edges: the game's SMAA does it, before the picture is enlarged."
                : on ? "The upscaler smooths the edges; the game's SMAA stays on top of it unless Effects says Reduced or Low."
                : "SMAA is the game's own edge smoothing. TAA smooths over several frames at the render resolution: steadier "
                    +"thin lines, a little softer, and it costs more than SMAA. Off saves a little time and leaves edges jagged.");
            presetNote.setText(on ? "Lower is faster; the upscaler fills the screen." : Title.PATCHES ? "Without upscaling the game renders at the output resolution."
                : "Without upscaling the game renders at the output resolution, at most 1920×1080.");
            if (!Title.PATCHES && nativeOn) {
                Map<String,String> as=new LinkedHashMap<>(values);
                as.put("upscaler",UPSCALER_VALUES[Math.max(0,upscaler)]); as.put("preset",String.valueOf(Math.max(0,checkedIndex(presets))));
                int[] picked=sizes.get(Math.max(0,checkedIndex(outputs)));
                as.put("output_res",checkedIndex(outputs)==0 ? "native" : picked[0]+"x"+picked[1]);
                as.put("aa",AA_VALUES[Math.max(0,checkedIndex(aa))]);
                String limits=GraphicsRule.nativeLimits(as);
                if (!limits.isEmpty()) presetNote.append("\n\nNative FG is on. "+limits);
            }
        };
        presets.setOnCheckedChangeListener(upscaling); aa.setOnCheckedChangeListener(upscaling);
        upscalers.setOnCheckedChangeListener(upscaling); outputs.setOnCheckedChangeListener(upscaling);
        aspects.setOnCheckedChangeListener((g,id) -> { fillOutputs.run(); upscaling.onCheckedChanged(upscalers,0); });
        upscaling.onCheckedChanged(upscalers,0);

        heading(box,"Image");
        final Switch sharpen=toggle(box,"Sharpening","1".equals(get("sharpen","0")));
        final TextView sharpLabel=new TextView(activity); sharpLabel.setTextSize(14); box.addView(sharpLabel);
        final SeekBar sharpness=new SeekBar(activity); sharpness.setMax(100);
        float initial=0.5f;
        try { initial=Float.parseFloat(get("sharpness","0.5")); } catch (NumberFormatException ignored) {}
        sharpness.setProgress(Math.round(Math.max(0,Math.min(1,initial))*100));
        SeekBar.OnSeekBarChangeListener sharpText=new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s,int p,boolean user) { sharpLabel.setText("Sharpness: "+p+"%"); }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        };
        sharpness.setOnSeekBarChangeListener(sharpText); sharpText.onProgressChanged(sharpness,sharpness.getProgress(),false);
        box.addView(sharpness);
        sharpen.setOnCheckedChangeListener((b,on) -> sharpness.setEnabled(on)); sharpness.setEnabled(sharpen.isChecked());
        final Switch fps=toggle(box,"Show FPS","1".equals(get("show_fps","0")));
        // The other title's counter is live: saved and shown at once, without Apply.
        if (!Title.PATCHES) fps.setOnCheckedChangeListener((b,on) -> { showFps(on); load(); });

        heading(box,"FPS limit");
        final RadioGroup fpsLimit=choices(box,FPS_NAMES,indexOf(FPS_VALUES,get("fps_limit","30"),0));
        TextView fpsNote=new TextView(activity); fpsNote.setTextSize(13); fpsNote.setAlpha(0.7f);
        fpsNote.setText(Title.PATCHES ? "Hooks in the game's code give it each frame's real time, so it keeps its speed at any limit."
            : "The most frames shown a second. The game sets its own rate (30 in the field, 60 in menus): a higher limit does not make it faster.");
        box.addView(fpsNote);
        final Switch speedFloor=toggle(box,"Keep game speed when FPS drops (down to 20 FPS)",!"30".equals(get("speed_floor","20")));
        TextView speedNote=new TextView(activity); speedNote.setTextSize(13); speedNote.setAlpha(0.7f);
        speedNote.setText("Below 30 FPS the game normally runs in slow motion; with this on, it keeps real time down to 20 FPS. "
            +"Turn off if physics or animations misbehave.");
        box.addView(speedNote);
        if (!Title.PATCHES) { speedFloor.setVisibility(View.GONE); speedNote.setVisibility(View.GONE); }
        heading(box,"VSync");
        final Switch vsync=toggle(box,"VSync","1".equals(get("vsync","0")));
        TextView vsyncNote=new TextView(activity); vsyncNote.setTextSize(13); vsyncNote.setAlpha(0.7f);
        vsyncNote.setText("Every frame is shown for at least one screen refresh: smoother pacing, a little more latency. "
            +"Off: the newest frame is shown, frames finished within the same refresh are skipped.");
        box.addView(vsyncNote);

        // The other title has them on the side menu's Debug page (DebugPage).
        final Switch[] cores=new Switch[Title.PATCHES ? CpuCores.NAMES.length : 0];
        if (Title.PATCHES) heading(box,"CPU cores the game may use");
        boolean[] allowed=CpuCores.parse(get(CpuCores.KEY,""));
        for (int i=0;i<cores.length;++i) cores[i]=toggle(box,CpuCores.NAMES[i],allowed[i]);
        CompoundButton.OnCheckedChangeListener keepOne=(b,on) -> {
            if (on) return;
            for (Switch c:cores) if (c.isChecked()) return;
            b.setChecked(true); // at least one core
        };
        for (Switch c:cores) c.setOnCheckedChangeListener(keepOne);

        // Game effects and model detail are patches of Bloodborne's code: left out for another game.
        final LinearLayout patched=new LinearLayout(activity); patched.setOrientation(LinearLayout.VERTICAL); box.addView(patched);
        if (!Title.PATCHES) patched.setVisibility(View.GONE);
        heading(patched,"Game effects");
        final Switch[] effects=new Switch[EFFECTS.length];
        for (int i=0;i<EFFECTS.length;++i) effects[i]=toggle(patched,EFFECTS[i][1],"1".equals(get(EFFECTS[i][0],EFFECTS[i][2])));

        heading(patched,"Model detail");
        int lod=1;
        for (int i=0;i<LOD_VALUES.length;++i) if (LOD_VALUES[i].equals(get("model_lod","0"))) lod=i;
        final RadioGroup lods=choices(patched,LOD_NAMES,lod);

        heading(box,"Texture quality");
        final RadioGroup textures=choices(box,TEXTURE_NAMES,indexOf(TEXTURE_VALUES,get("texture_quality","auto"),0));
        TextView textureNote=new TextView(activity); textureNote.setTextSize(13); textureNote.setAlpha(0.7f);
        textureNote.setText("Large textures leave out their biggest detail level: less memory and bandwidth, a little less sharpness up close. "
            +"Auto picks Half on phones with 12 GB of RAM or less."
            +(Title.PATCHES ? "" : " While the game runs, the textures are loaded again over a few seconds."));
        box.addView(textureNote);

        // The other title's speed switches (run-metaphor.sh turns them into the runtime's variables).
        final LinearLayout speed=new LinearLayout(activity); speed.setOrientation(LinearLayout.VERTICAL); box.addView(speed);
        if (Title.PATCHES) speed.setVisibility(View.GONE);
        heading(speed,"Effects");
        final String[] effectLevels={"full","reduced","low"};
        final RadioGroup effectLevel=choices(speed,new String[]{"Full","Reduced","Low"},indexOf(effectLevels,get("effects","full"),0));
        TextView effectNote=new TextView(activity); effectNote.setTextSize(13); effectNote.setAlpha(0.7f);
        effectNote.setText("Reduced is faster: the game's own edge smoothing is left out while an upscaler smooths the picture; "
            +"thin outlines may look a little harder. Low leaves it out at the upscaler's full render resolution too. With the upscaler "
            +"off the Anti-aliasing row decides.");
        speed.addView(effectNote);
        heading(speed,"Smoke and haze");
        final Switch softHalf=toggle(speed,"Draw smoke and haze at half size (faster)",!"0".equals(get("soft_half","1")));
        heading(speed,"Graphics chip");
        final Switch feed=toggle(speed,"Keep the graphics chip busy within each frame (faster)",!"0".equals(get("submit_within_frame","1")));
        heading(speed,"Distant models (experimental)");
        final RadioGroup distant=choices(speed,new String[]{"Exact","Simpler"},"simpler".equals(get("distant_models","exact")) ? 1 : 0);
        TextView distantNote=new TextView(activity); distantNote.setTextSize(13); distantNote.setAlpha(0.7f);
        distantNote.setText("Simpler draws far things with fewer details, which is a little faster: now and then their outline may change "
            +"as you come closer, or two surfaces lying on each other may flicker. Experimental: it made the graphics hang far more "
            +"often in our tests, and can freeze the picture.");
        speed.addView(distantNote);

        // What the page's widgets say, as metaphor.ini's keys.
        final java.util.function.Supplier<Map<String,String>> chosen=() -> {
            Map<String,String> changed=new LinkedHashMap<>();
            int outIndex=Math.max(0,checkedIndex(outputs)); int[] out=sizes.get(outIndex);
            changed.put("aspect_ratio",ASPECT_VALUES[Math.max(0,checkedIndex(aspects))]);
            changed.put("output_res",outIndex==0 ? "native" : out[0]+"x"+out[1]);
            changed.put("upscaler",UPSCALER_VALUES[Math.max(0,checkedIndex(upscalers))]);
            changed.put("fps_limit",FPS_VALUES[Math.max(0,checkedIndex(fpsLimit))]);
            changed.put("frame_generation",frameGen.isChecked() && checkedIndex(upscalers)==FSR3 && !lossless ? "1" : "0");
            if (Title.PATCHES) changed.put("speed_floor",speedFloor.isChecked() ? "20" : "30");
            changed.put("vsync",vsync.isChecked() ? "1" : "0");
            if (Title.PATCHES) {
                boolean[] use=new boolean[cores.length];
                for (int i=0;i<use.length;++i) use[i]=cores[i].isChecked();
                changed.put(CpuCores.KEY,CpuCores.list(use));
            }
            changed.put("preset",String.valueOf(Math.max(0,checkedIndex(presets))));
            changed.put("sharpen",sharpen.isChecked() ? "1" : "0");
            changed.put("sharpness",String.format(Locale.ROOT,"%.2f",sharpness.getProgress()/100f));
            changed.put("show_fps",fps.isChecked() ? "1" : "0");
            for (int i=0;i<EFFECTS.length && Title.PATCHES;++i) changed.put(EFFECTS[i][0],effects[i].isChecked() ? "1" : "0");
            if (Title.PATCHES) changed.put("model_lod",LOD_VALUES[Math.max(0,checkedIndex(lods))]);
            changed.put("texture_quality",TEXTURE_VALUES[Math.max(0,checkedIndex(textures))]);
            if (!Title.PATCHES) {
                changed.put("effects",effectLevels[Math.max(0,checkedIndex(effectLevel))]);
                final String edges=AA_VALUES[Math.max(0,checkedIndex(aa))];
                changed.put("aa",edges);
                changed.put("smaa",edges.equals("smaa") ? "1" : "0"); // for a build from before the key aa
                changed.put("soft_half",softHalf.isChecked() ? "1" : "0");
                changed.put("submit_within_frame",feed.isChecked() ? "1" : "0");
                changed.put("distant_models",checkedIndex(distant)==1 ? "simpler" : "exact");
            }
    return changed;
        };
        ScrollView scroll=new ScrollView(activity); scroll.addView(box);
        AlertDialog.Builder page=new AlertDialog.Builder(activity).setTitle("Graphics settings").setView(scroll);
        if (Title.PATCHES) {
            Dress.show(page.setNegativeButton("Cancel",null).setPositiveButton("Apply & restart",(d,w) -> apply(chosen.get())).create());
            return;
        }
        // The other title: a change is saved and told to the running game as it is made; a restart is asked for only
        // while something differs that the game reads at its start.
        final AlertDialog dialog=page.setNegativeButton("Later",null).setPositiveButton("Done",(d,w) -> {
            if (!GraphicsRule.onGraphicsPage(GraphicsRule.pending(running,read())).isEmpty()) restart.run();
        }).create();
        final TextView[] heads={};
        final String[] keys={};
        final String[] names=new String[heads.length];
        for (int i=0;i<heads.length;++i) names[i]=heads[i].getText().toString();
        final Map<String,String> was=new LinkedHashMap<>(chosen.get());
        final Runnable follow=new Runnable() {
            @Override public void run() {
                if (!dialog.isShowing()) return;
                Map<String,String> now=chosen.get(), changed=new LinkedHashMap<>();
                for (Map.Entry<String,String> e:now.entrySet()) if (!e.getValue().equals(was.get(e.getKey()))) changed.put(e.getKey(),e.getValue());
                if (!changed.isEmpty()) {
                    was.putAll(changed);
                    if (setAll(changed)) {
                        tellGame();
                        if (changed.containsKey("fps_limit") && screen!=null) screen.run();
                    }
                    else android.util.Log.e("Metaphor","settings: not saved");
                }
                java.util.Set<String> pending=GraphicsRule.onGraphicsPage(GraphicsRule.pending(running,read()));
                for (int i=0;i<heads.length;++i) {
                    String text=pending.contains(keys[i]) ? names[i]+"  \u00b7  after a restart" : names[i];
                    if (!text.contentEquals(heads[i].getText())) heads[i].setText(text);
                }
                android.widget.Button done=dialog.getButton(AlertDialog.BUTTON_POSITIVE), later=dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
                if (done!=null) done.setText(GraphicsRule.button(pending));
                if (later!=null) later.setVisibility(pending.isEmpty() ? View.GONE : View.VISIBLE);
                box.postDelayed(this,250);
            }
        };
        Dress.show(dialog);
        follow.run();
    }

    /** Saves the changed keys and restarts the game when any differs from the file. */
    private void apply(Map<String,String> changed) {
        boolean same=true;
        // A key an older metaphor.ini lacks counts as its default (speed_floor: 20, as run-bionic.sh reads it).
        // (language: 1, English US).
        for (Map.Entry<String,String> e:changed.entrySet()) {
            String old=values.get(e.getKey());
            if (e.getKey().equals("aa")) old=GraphicsRule.aa(old,values.getOrDefault("smaa","1"));
            if (old==null) old=e.getKey().equals("speed_floor") ? "20" : e.getKey().equals("language") || e.getKey().equals("smaa") ? "1"
                : e.getKey().equals("soft_half") || e.getKey().equals("submit_within_frame") ? "1"
                : e.getKey().equals("distant_models") ? "exact" : null;
            if (!e.getValue().equals(old)) same=false;
        }
        if (same) return;
        if (save(changed)) restart.run();
        else Dress.show(new AlertDialog.Builder(activity).setMessage("The settings could not be saved.").setPositiveButton("OK",null).create());
    }

    /** Game settings: the game's patches (applied when the game starts: Apply restarts it). */
    void showGame(boolean online) {
        load();
        LinearLayout box=new LinearLayout(activity); box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24),dp(4),dp(24),dp(8));
        final Switch[] toggles=new Switch[GAME_PATCHES.length];
        for (int i=0;i<GAME_PATCHES.length;++i) {
            if (online && "skip_network_choice".equals(GAME_PATCHES[i][0])) {
                // Online play needs the title screen's online choice: the patch never applies (run-bionic.sh); the saved
                // choice stays in metaphor.ini and applies again once online play is off.
                TextView title=new TextView(activity); title.setTextSize(16); title.setText(GAME_PATCHES[i][1]);
                box.addView(title);
                TextView off=new TextView(activity); off.setTextSize(16); off.setText("Off while playing online");
                off.setTextColor(0xffc6ad76); off.setPadding(0,dp(2),0,dp(6)); box.addView(off);
                continue;
            }
            toggles[i]=toggle(box,GAME_PATCHES[i][1],"1".equals(get(GAME_PATCHES[i][0],GAME_PATCHES[i][3])));
            TextView note=new TextView(activity); note.setTextSize(12); note.setAlpha(0.65f);
            note.setText(GAME_PATCHES[i][2]); note.setPadding(0,0,0,dp(6));
            box.addView(note);
        }
        heading(box,"Language");
        final RadioGroup langs=choices(box,LANG_NAMES,indexOf(LANG_VALUES,get("language","1"),0));
        TextView restartNote=new TextView(activity); restartNote.setTextSize(13); restartNote.setAlpha(0.7f);
        restartNote.setText("These are patches to the game, and its language: Apply restarts it (unsaved progress is lost).");
        restartNote.setPadding(0,dp(8),0,0);
        box.addView(restartNote);
        ScrollView scroll=new ScrollView(activity); scroll.addView(box);
        Dress.show(new AlertDialog.Builder(activity).setTitle("Game settings").setView(scroll)
            .setNegativeButton("Cancel",null)
            .setPositiveButton("Apply",(d,w) -> {
                Map<String,String> changed=new LinkedHashMap<>();
                for (int i=0;i<GAME_PATCHES.length;++i)
                    if (toggles[i]!=null) changed.put(GAME_PATCHES[i][0],toggles[i].isChecked() ? "1" : "0");
                changed.put("language",LANG_VALUES[Math.max(0,checkedIndex(langs))]);
                apply(changed);
            }).create());
    }

    /** Cheats (applied when the game starts: Apply restarts it). */
    void showCheats(boolean online) {
        load();
        LinearLayout box=new LinearLayout(activity); box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24),dp(4),dp(24),dp(8));
        if (online) {
            // Online play: the game starts with the cheats off (run-bionic.sh) and they cannot be turned on; the saved choice
            // stays in metaphor.ini and applies again once online play is off.
            TextView off=new TextView(activity); off.setTextSize(16); off.setText("Off while playing online");
            off.setTextColor(0xffc6ad76); off.setPadding(0,dp(8),0,dp(8)); box.addView(off);
            TextView why=new TextView(activity); why.setTextSize(13); why.setAlpha(0.75f);
            why.setText("Cheats would change the game for the other hunters too, so they are switched off while Online is on. "
                +"Your choice is kept and comes back when you turn Online off (Menu \u2192 Online).");
            box.addView(why);
            Dress.show(new AlertDialog.Builder(activity).setTitle("Cheats").setView(box).setPositiveButton("Close",null).create());
            return;
        }
        final Switch[] toggles=new Switch[CHEATS.length];
        for (int i=0;i<CHEATS.length;++i) {
            toggles[i]=toggle(box,CHEATS[i][1],"1".equals(get(CHEATS[i][0],CHEATS[i][3])));
            TextView note=new TextView(activity); note.setTextSize(12); note.setAlpha(0.65f);
            note.setText(CHEATS[i][2]); note.setPadding(0,0,0,dp(6));
            box.addView(note);
        }
        TextView restartNote=new TextView(activity); restartNote.setTextSize(13); restartNote.setAlpha(0.7f);
        restartNote.setText("For Bloodborne 1.09 offline play. They switch at once, while you play.");
        restartNote.setPadding(0,dp(8),0,0);
        box.addView(restartNote);
        ScrollView scroll=new ScrollView(activity); scroll.addView(box);
        Dress.show(new AlertDialog.Builder(activity).setTitle("Cheats").setView(scroll)
            .setNegativeButton("Cancel",null)
            .setPositiveButton("Apply",(d,w) -> {
                Map<String,String> changed=new LinkedHashMap<>();
                for (int i=0;i<CHEATS.length;++i) changed.put(CHEATS[i][0],toggles[i].isChecked() ? "1" : "0");
                // The running game follows cheats.state (probe.c reads it): no restart.
                boolean ok=save(changed) && writeCheatState(new File(file.getParentFile(),"cheats.state"),
                    toggles[0].isChecked(),toggles[1].isChecked());
                android.widget.Toast.makeText(activity,ok ? "Cheats applied" : "The cheats could not be saved",
                    android.widget.Toast.LENGTH_SHORT).show();
            }).create());
    }

    /** "10": infinite health on, items off (run-bionic.sh's BB_CHEATS_FILE), written whole and synced, then renamed. */
    private static boolean writeCheatState(File state,boolean health,boolean items) {
        try { SafeWrite.write(state,(health ? "1" : "0")+(items ? "1" : "0")+"\n"); }
        catch (Exception ex) { android.util.Log.e("Metaphor","cheats: "+ex); return false; }
        return true;
    }
}
