package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Typeface;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;

/** Frame generation by Bloodframe (libbloodframe.so in the game process), with one of three models: Lossless
 *  Scaling's LSFG 3.1 or its experimental LSFG 4.0 (both on the player's own Lossless.dll; 4.0 needs the one of
 *  Lossless Scaling 3.3 or newer) or, from Bloodframe 2.0, the experimental MAKO-FG backend (on the MAKO-FG
 *  model files the APK carries, MakoModel). PORT-PAD3: Native FG stands beside them for the title that has it (not
 *  Title.PATCHES): not Bloodframe's but the game library's own (upscale/vk_native_fg.h), always 2x, told to the game by
 *  graphics.state (GraphicsRule); lsfg.state then says off, so that only one of the two ever runs.
 *  Unlike the graphics settings it applies at once, while the game runs: Apply writes metaphor.ini (the next
 *  start) and metaphor/lsfg.state (run-bionic.sh writes it at start; libbbgpu follows it, see
 *  gpu/shim/bb_lsfg_state.h), then the display mode follows (MainActivity.pickRefreshRate). FSR 3.1 frame
 *  generation is a setting of the upscaler (Graphics settings, needs a restart) and exclusive with this. */
final class FrameGenDialog {
    private static final String[] VALUES={"0","2","3","4"};
    private static final String[] NAMES={"Off","2× frames","3× frames","4× frames"};
    private static final String NATIVE_NAME="Native FG (experimental)";
    private static final String[] MODEL_NAMES={"Lossless Scaling (LSFG 3.1)","Lossless Scaling (LSFG 4.0, experimental)","MAKO-FG"};

    /** The Lossless.dll side, done by the activity (a file picker, the Steam dialog, the app's storage).
     *  `done` runs on the main thread when the player is back from it. */
    interface LosslessHost {
        /** The Lossless.dll libbbgpu will use, or null. */
        File dll();
        void signIn(Runnable done);
        void choose(Runnable done);
    }

    private final Activity activity;
    private final SettingsDialog settings;
    private final File state;
    private final LosslessHost lossless;
    private final Runnable applied;

    /** @param settings metaphor.ini; @param state metaphor/lsfg.state; @param applied runs after Apply saved
     *  (the display mode follows the new multiplier). */
    FrameGenDialog(Activity activity,SettingsDialog settings,File state,LosslessHost lossless,Runnable applied) {
        this.activity=activity; this.settings=settings; this.state=state; this.lossless=lossless; this.applied=applied;
    }

    private int dp(float n) { return Math.round(n*activity.getResources().getDisplayMetrics().density); }
    private static String get(Map<String,String> ini,String key,String fallback) {
        String v=ini.get(key); return v==null || v.isEmpty() ? fallback : v;
    }
    /** FSR 3.1 frame generation is on at the next start (and, unless Lossless Scaling was on at start, now). */
    private static boolean fsrOn(String frameGeneration,String upscaler,String lsfg) {
        return "1".equals(frameGeneration) && (Title.PATCHES ? !"off".equals(upscaler) && !"gsr2".equals(upscaler) : "fsr3".equals(upscaler)) && (lsfg==null || !lsfg.matches("[234]"));
    }
    private TextView note(LinearLayout box,String text,float alpha) {
        TextView t=new TextView(activity); t.setTextSize(13); t.setAlpha(alpha); t.setText(text);
        t.setPadding(0,dp(4),0,dp(4)); box.addView(t); return t;
    }

    /** "native", "lsfg4", "mako" or "lsfg" (the default) from metaphor.ini's lsfg_model. */
    static String model(String setting) { return !Title.PATCHES && GraphicsRule.NATIVE.equals(setting) ? GraphicsRule.NATIVE : "mako".equals(setting) ? "mako" : "lsfg4".equals(setting) ? "lsfg4" : "lsfg"; }

    /** The drawer row's second line. ready: the chosen model can run (Lossless.dll found, or the MAKO-FG files). */
    static String summary(String frameGeneration,String upscaler,String lsfg,String model,boolean ready) {
        if (fsrOn(frameGeneration,upscaler,lsfg)) return "FSR 3.1 (Graphics settings)";
        if (lsfg==null || !lsfg.matches("[234]")) return "Frame generation off";
        if (GraphicsRule.NATIVE.equals(model(model))) return "Native FG 2×";
        boolean mako="mako".equals(model(model));
        if (!ready) return mako ? "MAKO-FG: download the model" : "Frame generation: needs Lossless.dll";
        return (mako ? "MAKO-FG " : "lsfg4".equals(model(model)) ? "LSFG 4.0 " : "Lossless Scaling ")+lsfg+"×";
    }

    void show() {
        final Map<String,String> ini=settings.read();
        final boolean fsr=fsrOn(get(ini,"frame_generation","0"),get(ini,"upscaler","gsr2"),get(ini,"lsfg_multiplier","0"));
        LinearLayout box=new LinearLayout(activity); box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24),dp(4),dp(24),dp(8));

        if (fsr) {
            TextView warning=note(box,"FSR 3.1 frame generation is on (Graphics settings): turn it off to use Lossless Scaling",1f);
            warning.setTypeface(Typeface.DEFAULT,Typeface.BOLD); warning.setTextSize(14);
        }
        note(box,"Bloodframe is this app's frame generation engine. It adds generated frames between the game's own, "
            +"for smoother motion, with one of "+(Title.PATCHES ? "three models: " : "four models: Native FG (included, works from the game's own depth and motion), ")
            +"Lossless Scaling's frame generation (LSFG 3.1 or the "
            +"experimental LSFG 4.0, both from your own Lossless.dll) or MAKO-FG (included with the app). It adds a little input lag "
            +"and works best when the game already runs at 30 FPS or more.",0.8f);
        TextView heading=new TextView(activity); heading.setText("Frame generation"); heading.setTextSize(15);
        heading.setTypeface(Typeface.DEFAULT,Typeface.BOLD); heading.setPadding(0,dp(10),0,dp(4)); box.addView(heading);

        int selected=0;
        for (int i=0;i<VALUES.length;++i) if (VALUES[i].equals(get(ini,"lsfg_multiplier","0"))) selected=i;
        final RadioGroup multiplier=new RadioGroup(activity);
        for (int i=0;i<NAMES.length;++i) {
            RadioButton b=new RadioButton(activity); b.setId(View.generateViewId()); b.setText(NAMES[i]); b.setTextSize(15);
            multiplier.addView(b); if (i==selected) multiplier.check(b.getId());
        }
        box.addView(multiplier);

        final TextView flowLabel=new TextView(activity); flowLabel.setTextSize(14); box.addView(flowLabel);
        final SeekBar flow=new SeekBar(activity); flow.setMax(15); // 0.25 .. 1.00 in steps of 0.05
        float flowInitial=0.75f;
        try { flowInitial=Float.parseFloat(get(ini,"lsfg_flow_scale","0.75")); } catch (NumberFormatException ignored) {}
        flow.setProgress(Math.round((Math.max(0.25f,Math.min(1f,flowInitial))-0.25f)/0.05f));
        SeekBar.OnSeekBarChangeListener flowText=new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s,int p,boolean user) {
                flowLabel.setText(String.format(Locale.ROOT,"Flow scale: %.2f (lower is faster, the motion is coarser)",0.25f+p*0.05f));
            }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        };
        flow.setOnSeekBarChangeListener(flowText); flowText.onProgressChanged(flow,flow.getProgress(),false);
        box.addView(flow);
        final Switch performance=new Switch(activity); performance.setText("Performance mode (recommended)"); performance.setTextSize(15);
        performance.setChecked("1".equals(get(ini,"lsfg_performance","1"))); performance.setPadding(0,dp(6),0,dp(6));
        box.addView(performance);
        final Switch half=new Switch(activity); half.setText("Half precision, FP16 (recommended)"); half.setTextSize(15);
        half.setChecked("1".equals(get(ini,"lsfg_fp16","1"))); half.setPadding(0,dp(6),0,dp(6));
        box.addView(half);
        final TextView halfNote=note(box,"Recommended: 2× with performance mode and FP16 on. "
            +"FP16 is faster on most phones and falls back to full precision if the GPU or driver can't. "
            +"A change restarts frame generation for a moment, while you play.",0.7f);
        halfNote.setPadding(0,0,0,dp(4));

        // Model: Lossless Scaling's LSFG 3.1 or 4.0 (grayed out until a Lossless.dll is found; its Steam download
        // and file picker sit right under 3.1) or MAKO-FG (its model ships in the APK).
        TextView modelHeading=new TextView(activity); modelHeading.setText("Model"); modelHeading.setTextSize(15);
        modelHeading.setTypeface(Typeface.DEFAULT,Typeface.BOLD); modelHeading.setPadding(0,dp(10),0,dp(4)); box.addView(modelHeading);
        final File base=state.getParentFile();
        final RadioButton nativeRadio=new RadioButton(activity); nativeRadio.setText(NATIVE_NAME); nativeRadio.setTextSize(15);
        box.addView(nativeRadio);
        final LinearLayout nativeBox=new LinearLayout(activity); nativeBox.setOrientation(LinearLayout.VERTICAL);
        nativeBox.setPadding(dp(32),0,0,dp(4)); box.addView(nativeBox);
        final TextView nativeLimits=note(nativeBox,"",1f);
        nativeLimits.setText(GraphicsRule.nativeLimits(ini)); if (nativeLimits.length()==0) nativeLimits.setVisibility(View.GONE);
        note(nativeBox,"Made inside the game from its depth and motion, under the interface, so that the interface, speech bubbles and "
            +"floating words stay whole. Always 2×, and it needs no Lossless.dll; flow scale, performance mode and FP16 do not apply. Best with "
            +"Upscaling on Snapdragon GSR 1 and the FPS limit at 30. Films, menus and loading, and the first seconds in a new area, show the "
            +"game's own frames only. Based on BananaNative's frame generation (MIT).",0.7f);
        if (Title.PATCHES) { nativeRadio.setVisibility(View.GONE); nativeBox.setVisibility(View.GONE); }
        final boolean makoReady=MakoModel.ensure(activity,base);
        final RadioButton lsfgRadio=new RadioButton(activity); lsfgRadio.setText(MODEL_NAMES[0]); lsfgRadio.setTextSize(15);
        box.addView(lsfgRadio);
        final LinearLayout lsfgBox=new LinearLayout(activity); lsfgBox.setOrientation(LinearLayout.VERTICAL);
        lsfgBox.setPadding(dp(32),0,0,dp(4)); box.addView(lsfgBox);
        final TextView dllStatus=new TextView(activity); dllStatus.setTextSize(13); dllStatus.setPadding(0,0,0,dp(2));
        lsfgBox.addView(dllStatus);
        LinearLayout dllButtons=new LinearLayout(activity); dllButtons.setOrientation(LinearLayout.HORIZONTAL);
        final Button steam=new Button(activity); steam.setText("Sign in with Steam"); steam.setAllCaps(false);
        final Button choose=new Button(activity); choose.setText("Choose Lossless.dll…"); choose.setAllCaps(false);
        if (Title.STEAM) dllButtons.addView(steam,new LinearLayout.LayoutParams(0,-2,1)); dllButtons.addView(choose,new LinearLayout.LayoutParams(0,-2,1));
        lsfgBox.addView(dllButtons);
        note(lsfgBox,"Needs Lossless.dll from your own Lossless Scaling on Steam: "
            +(Title.STEAM ? "sign in to download just that file, or choose a copy. " : "choose your own copy of it. ")
            +"The Lossless.dll of Lossless Scaling 3.3 or newer has no ready-made SPIR-V shaders, "
            +"so LSFG 3.1 then runs from shaders translated by Bloodframe. Performance mode is the lighter model. "
            +"The engine is Bloodframe, based on lsfg-vk 1.0 by PancakeTAS (MIT).",0.7f);

        final RadioButton lsfg4Radio=new RadioButton(activity); lsfg4Radio.setText(MODEL_NAMES[1]); lsfg4Radio.setTextSize(15);
        box.addView(lsfg4Radio);
        final LinearLayout lsfg4Box=new LinearLayout(activity); lsfg4Box.setOrientation(LinearLayout.VERTICAL);
        lsfg4Box.setPadding(dp(32),0,0,dp(4)); box.addView(lsfg4Box);
        note(lsfg4Box,"Needs the Lossless.dll of Lossless Scaling 3.3 or newer (the file above); if LSFG 4.0 cannot "
            +"start, LSFG 3.1 runs instead. It has one model in full precision, so performance mode and FP16 do not apply. 3× and 4× cost "
            +"not much more than 2×.",0.7f);

        final RadioButton makoRadio=new RadioButton(activity); makoRadio.setText(MODEL_NAMES[2]); makoRadio.setTextSize(15);
        box.addView(makoRadio);
        final LinearLayout makoBox=new LinearLayout(activity); makoBox.setOrientation(LinearLayout.VERTICAL);
        makoBox.setPadding(dp(32),0,0,dp(4)); box.addView(makoBox);
        final TextView makoStatus=new TextView(activity); makoStatus.setTextSize(13); makoStatus.setPadding(0,0,0,dp(2));
        makoBox.addView(makoStatus);
        makoStatus.setText(makoReady ? "MAKO-FG "+MakoModel.VERSION+" model: ready" : "MAKO-FG model: not in this build of the app");
        note(makoBox,"Bloodframe runs the released MAKO-FG "+MakoModel.VERSION+" blend with its own motion "
            +"estimation: this is not the official MAKO-FG runtime, and fast turns, repeating textures and scene cuts can "
            +"show artifacts. SDR only; performance mode makes its motion search lighter, FP16 applies to that search "
            +"(the MAKO-FG blend is always full precision).",0.7f);
        note(makoBox,"Model: "+MakoModel.ATTRIBUTION+" ("+MakoModel.SOURCE_URL+"), unchanged, licensed CC BY-NC 4.0 ("
            +MakoModel.LICENSE_URL+"): non-commercial use only. Part of its training data (X4K1000FPS) is licensed for "
            +"non-commercial research and educational use only, a condition the model's release passes on to every user. "
            +"Its full licence is in the app's third-party licences and in metaphor/mako-fg/LICENSE.",0.7f);
        note(box,"Shows 2-4 frames per game frame and raises the screen's refresh rate to the FPS limit times that (every "
            +"frame is shown for one refresh, as with VSync). Replaces FSR 3.1 frame generation. Changes apply at once "
            +"while you play."
            // Only the title with frame rate patches changes its timing at a start (run-bionic.sh).
            +(Title.PATCHES ? " At the 30 FPS limit, the smoother frame timing applies after the next start of the game; "
                +"until then the game keeps its own timing." : ""),0.7f);

        // The models are one choice (the dll row between them keeps them out of a RadioGroup).
        // LSFG 4.0 has one model, in full precision: performance mode and FP16 are grayed out for it (their values are
        // kept for the others).
        // Native FG is 2x only and takes none of them.
        final Runnable modelOptions=() -> {
            boolean own=nativeRadio.isChecked(), on=!fsr && checked(multiplier)>0 && !own;
            performance.setEnabled(on && !lsfg4Radio.isChecked()); half.setEnabled(on && !lsfg4Radio.isChecked()); flow.setEnabled(on);
            if (own && checked(multiplier)>1) multiplier.check(multiplier.getChildAt(1).getId());
            for (int i=2;i<multiplier.getChildCount();++i) multiplier.getChildAt(i).setEnabled(!fsr && !own);
        };
        final RadioButton[] models={nativeRadio,lsfgRadio,lsfg4Radio,makoRadio};
        for (RadioButton model:models) model.setOnCheckedChangeListener((b,on) -> {
            if (on) for (RadioButton other:models) if (other!=b) other.setChecked(false);
            modelOptions.run();
        });
        makoRadio.setEnabled(makoReady && !fsr); nativeRadio.setEnabled(!fsr);
        final Runnable showDll=() -> {
            File dll=lossless.dll();
            dllStatus.setText(dll==null ? "Lossless.dll: not found" : "Lossless.dll: found at "+dll.getPath());
            lsfgRadio.setEnabled(dll!=null && !fsr); lsfg4Radio.setEnabled(dll!=null && !fsr);
            if (nativeRadio.isChecked()) return; // needs no file
            if (dll==null && !makoRadio.isChecked() && makoReady) makoRadio.setChecked(true);
            if (dll!=null && !makoRadio.isChecked() && !lsfg4Radio.isChecked()) lsfgRadio.setChecked(true);
        };
        steam.setOnClickListener(v -> lossless.signIn(showDll));
        choose.setOnClickListener(v -> lossless.choose(showDll));
        String modelInitial=model(get(ini,"lsfg_model","lsfg"));
        if (GraphicsRule.NATIVE.equals(modelInitial)) nativeRadio.setChecked(true);
        else if ("mako".equals(modelInitial) && makoReady) makoRadio.setChecked(true);
        else if ("lsfg4".equals(modelInitial)) lsfg4Radio.setChecked(true);
        else lsfgRadio.setChecked(true);
        showDll.run();

        if (fsr) {
            multiplier.setEnabled(false);
            for (int i=0;i<multiplier.getChildCount();++i) multiplier.getChildAt(i).setEnabled(false);
            flow.setEnabled(false); performance.setEnabled(false); half.setEnabled(false);
        } else {
            final Runnable enable=() -> {
                modelOptions.run();
            };
            multiplier.setOnCheckedChangeListener((g,id) -> enable.run());
            enable.run();
        }

        ScrollView scroll=new ScrollView(activity); scroll.addView(box);
        AlertDialog.Builder dialog=new AlertDialog.Builder(activity).setTitle("Bloodframe").setView(scroll);
        if (fsr) {
            dialog.setPositiveButton("Close",null);
        } else {
            dialog.setNegativeButton("Cancel",null).setPositiveButton("Apply",(d,w) -> {
                int m=Integer.parseInt(VALUES[Math.max(0,checked(multiplier))]); // 0 (off) or 2-4
                String flowScale=String.format(Locale.ROOT,"%.2f",0.25f+flow.getProgress()*0.05f);
                boolean fast=performance.isChecked();
                boolean fp16=half.isChecked();
                boolean own=nativeRadio.isChecked();
                String model=own ? GraphicsRule.NATIVE : makoRadio.isChecked() ? "mako" : lsfg4Radio.isChecked() ? "lsfg4" : "lsfg";
                boolean mako="mako".equals(model);
                Map<String,String> changed=new LinkedHashMap<>();
                changed.put("lsfg_multiplier",String.valueOf(m));
                changed.put("lsfg_flow_scale",flowScale);
                changed.put("lsfg_performance",fast ? "1" : "0");
                changed.put("lsfg_fp16",fp16 ? "1" : "0");
                changed.put("lsfg_model",model);
                // The running game follows lsfg.state (libbbgpu reads it): no restart.
                // Native FG: Bloodframe is off in it, and graphics.state turns the game library's own on.
                // Chosen in a game started without it, it waits: what runs now runs on until then (the start writes lsfg.state).
                boolean ok=settings.setAll(changed), waits=ok && GraphicsRule.nativeWaits(settings.running,settings.read());
                if (ok && !waits) ok=writeState(state,own ? 0 : m,flowScale,fast,fp16,own ? "lsfg" : model);
                if (ok && !Title.PATCHES) settings.tellGame();
                if (own && m>0) {
                    String limits=GraphicsRule.nativeLimits(ini);
                    if (waits) Dress.show(new AlertDialog.Builder(activity).setTitle("Restart the game?")
                        .setMessage("Native FG starts with the next start of the game; until then frame generation stays as it is. Unsaved progress is lost by a restart now."
                            +(limits.isEmpty() ? "" : "\n\n"+limits))
                        .setNegativeButton("Later",null).setPositiveButton("Restart",(d2,w2) -> settings.restartGame()).create());
                    else Toast.makeText(activity,!ok ? "Frame generation could not be saved" : limits.isEmpty() ? "Native FG 2× applied" : limits,Toast.LENGTH_LONG).show();
                    if (ok && applied!=null) applied.run();
                    return;
                }
                String name=mako ? "MAKO-FG" : "lsfg4".equals(model) ? "LSFG 4.0" : "Lossless Scaling";
                Toast.makeText(activity,!ok ? "Frame generation could not be saved"
                    : m>0 && mako && !MakoModel.installed(base) ? "MAKO-FG stays off: its model is not in this build"
                    : m>0 && !mako && lossless.dll()==null ? "Lossless Scaling stays off until Lossless.dll is found"
                    : m>0 ? name+" "+m+"× applied" : "Frame generation off",Toast.LENGTH_SHORT).show();
                if (ok && applied!=null) applied.run();
            });
        }
        Dress.show(dialog.create());
    }

    private static int checked(RadioGroup g) {
        for (int i=0;i<g.getChildCount();++i) if (((RadioButton)g.getChildAt(i)).isChecked()) return i;
        return -1;
    }

    /** "multiplier=2\nflow=0.75\nperformance=1\nfp16=1\nmodel=lsfg\n" (multiplier 0: off), written whole and synced,
     *  then renamed so the game never reads half of it. */
    private static boolean writeState(File state,int multiplier,String flow,boolean performance,boolean fp16,String model) {
        try {
            SafeWrite.write(state,"multiplier="+multiplier+"\nflow="+flow+"\nperformance="+(performance ? 1 : 0)
                +"\nfp16="+(fp16 ? 1 : 0)+"\nmodel="+model(model)+"\n");
        } catch (Exception ex) { android.util.Log.e("Metaphor","lsfg state: "+ex); return false; }
        return true;
    }
}
