// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CancellationException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** The Metaphor app: three steps (the player's own dump, the native code built from it on this phone, the game) and the
 *  game screen with its menu. The parts shared with the other app of this repository (the game's frame path, controls,
 *  Graphics and Bloodframe pages, the native code build) are its classes, set up for this title (Title.java). */
public final class MtActivity extends Activity {
    private static final int PICK_DUMP=1, PICK_DEST=2, PICK_DLL=3, PICK_DRIVER=4, STORAGE=5, PICK_GUIDE=50;
    private static final int TEXT=0xffe8ecf4, ACCENT=0xff7fb4ff, DIM=0xff8e93a0, WARN=0xffe5a04b;

    private String FILES, BASE;
    private SharedPreferences prefs;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final ExecutorService worker=Executors.newSingleThreadExecutor();
    private FrameLayout screen;
    private SurfaceView surface;
    private TextView status, dumpState, codeState, message;
    private FrameLayout setup;          // the start page: its widgets hold the state, setupPage shows it
    private MtSheetView setupPage, drawer;
    private MtPage menu=new MtPage();
    private Button dumpButton, buildButton, startButton, stopButton;
    private TouchControllerOverlay overlay;
    private PadBridge pad;
    private AudioBridge audio;
    private RumbleBridge rumble;
    private RebuildDialog rebuild;
    private DriverManager drivers;
    private SaveScreen saves;
    private Updates updates;
    private GuideScreen guide;
    private volatile Process game;
    private volatile boolean destroyed, displayReady, busy, replacingSaves, starting;
    private GamePause pause;
    private MtKeyboard keyboard;
    private Process keyboardGame;
    private MtNotice notice;
    private boolean backgrounded, drawerOpen, resumed, unpacking, startAsked;
    private float screenHz=60;
    private List<File> pendingPkgs;
    private Runnable dllDone;
    private float touchX, touchY;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        Dress.look=new MtDress(this);
        FILES="/data/data/"+getPackageName()+"/files"; BASE=FILES+"/metaphor"; OldFolder.move(new File(FILES));
        new File(BASE,"user").mkdirs(); new File(BASE,"logs").mkdirs();
        prefs=getSharedPreferences("metaphor",MODE_PRIVATE);
        MakoModel.ensure(this,new File(BASE));
        drivers=new DriverManager(new File(FILES));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT>=28) {
            WindowManager.LayoutParams a=getWindow().getAttributes();
            a.layoutInDisplayCutoutMode=WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(a);
        }
        pad=new PadBridge(new File(BASE,"android-pad.state"));
        pad.remap(ButtonRemapDialog.load(prefs));
        rumble=new RumbleBridge(this,new File(BASE,"android-rumble.state"));
        rumble.setEnabled(prefs.getBoolean("vibration",true)); rumble.start();
        audio=new AudioBridge(new File(BASE,"audio.fifo")); audio.start();
        pause=new GamePause(this,pad,audio,rumble,new GamePause.Host() {
            @Override public void changed() { applyOverlay(); }
            @Override public void quit() { saves.flush(); finish(); }
            @Override public int legend() { return ButtonNames.style(setting(ButtonNames.KEY)); }
        });
        rebuild=new RebuildDialog(this,rebuildHost());
        SaveScreen.Host savesHost=savesHost();
        saves=new SaveScreen(this,prefs,new File(BASE),savesHost); // also finishes a restore cut short
        updates=new Updates(this,new Updates.Host() {
            @Override public boolean gameRunning() { return game!=null; }
            @Override public void stopGame(Runnable then) { savesHost.stopGame(then); }
            @Override public void backUpSaves(java.util.function.Consumer<String> then) { saves.backUpFirst(then); }
            @Override public void changed() { if (drawerOpen && (subPage.isEmpty() || subPage.equals(UpdatePage.NAME))) fillDrawer(); }
            @Override public void ready() { if (game==null && !starting && !busy && !drawerOpen && setup.getVisibility()==View.VISIBLE) updates.offer(() -> {}); }
        });
        AotBuildService.listen(buildListener);
        build();
        nameButtons();
        immersive();
        if (Build.VERSION.SDK_INT>=23 && checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE)!=PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[]{android.Manifest.permission.READ_EXTERNAL_STORAGE,android.Manifest.permission.WRITE_EXTERNAL_STORAGE},STORAGE);
        unpacking=MtUnpackService.running;
        refresh();
        pollUnpack();
        pollIme();
        if (saved==null) testStart(getIntent());
        updates.atStart();
        // A downloaded update is offered before the game starts, not in a test start.
        if (startAsked || busy || !updates.offer(this::startAtOnce)) startAtOnce();
    }
    /** Opening the app starts the game when nothing is missing. The page with the three steps is then only seen when a step
     *  is open, before the first save (a backup may be offered there), when the game stops, and from the side menu. */
    private void startAtOnce() {
        boolean allowed=Build.VERSION.SDK_INT<23
            || checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE)==PackageManager.PERMISSION_GRANTED;
        if (startAsked || busy || game!=null || setup.getVisibility()!=View.VISIBLE) return; // asked for over adb, or on its way
        if (!allowed || unpacking || MtUnpackService.running || AotBuildService.active() || replacingSaves) return;
        if (!dumpChosen() || !codeStateNow().ready() || !saves.hasSave()) return;
        startPressed();
    }

    // ---------------------------------------------------------------- screen

    private int dp(float n) { return Math.round(n*getResources().getDisplayMetrics().density); }
    private TextView text(String v,int size,int color) {
        TextView t=new TextView(this); t.setText(v); t.setTextSize(size); t.setTextColor(color); return t;
    }
    private FrameLayout.LayoutParams frame(int w,int h,int gravity) { return new FrameLayout.LayoutParams(w,h,gravity); }
    private Button button(LinearLayout box,String label,Runnable action) {
        Button b=new Button(this); b.setText(label); b.setAllCaps(false); b.setOnClickListener(v -> action.run());
        box.addView(b,new LinearLayout.LayoutParams(-1,-2)); return b;
    }

    private void build() {
        screen=new FrameLayout(this); screen.setBackgroundColor(Color.BLACK);
        surface=new SurfaceView(this);
        screen.addView(surface,frame(-1,-1,Gravity.CENTER));
        screen.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> fitSurface(r-l,b-t));
        surface.setOnTouchListener((v,e) -> true);
        surface.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) { if (displayReady) attach(h); }
            @Override public void surfaceChanged(SurfaceHolder h,int f,int w,int ht) {}
            @Override public void surfaceDestroyed(SurfaceHolder h) {}
        });
        status=text("",22,0xfff4f1e8); status.setGravity(Gravity.CENTER); status.setVisibility(View.GONE);
        status.setTypeface(Typeface.create(Typeface.SERIF,Typeface.BOLD_ITALIC));
        status.setBackground(MtSheetView.brush()); status.setPadding(dp(44),dp(10),dp(56),dp(10));
        screen.addView(status,frame(-2,-2,Gravity.CENTER));
        overlay=new TouchControllerOverlay(this,pad);
        overlay.setVisibility(View.INVISIBLE);
        screen.addView(overlay,frame(-1,-1,Gravity.CENTER));
        screen.addView(pause.screen,frame(-1,-1,Gravity.FILL));

        LinearLayout box=new LinearLayout(this); box.setOrientation(LinearLayout.VERTICAL);
        box.addView(text("Bring your own dump: nothing of the game is in this app.",13,DIM));
        box.addView(heading("1. Your dump"));
        dumpState=text("",14,TEXT); box.addView(dumpState);
        dumpButton=button(box,"Choose your dump folder",this::pickDump);
        stopButton=button(box,"Stop unpacking",MtUnpackService::cancel);
        box.addView(heading("2. CPU instructions"));
        codeState=text("",14,TEXT); box.addView(codeState);
        buildButton=button(box,"Build CPU instructions now",() -> rebuild.showRebuild());
        box.addView(heading("3. Play"));
        startButton=button(box,"Start the game",this::startPressed);
        message=text("",13,WARN); message.setPadding(0,dp(8),0,0); box.addView(message);
        button(box,"Menu",this::openDrawer);
        // The widgets above are never seen: the page drawn over them shows what they hold and clicks them.
        setup=new FrameLayout(this);
        box.setAlpha(0); box.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        setup.addView(box);
        setupPage=new MtSheetView(this,() -> {
            MtPage p=new MtPage();
            p.form=MtPage.FULL; p.title=Title.FULL+(UpdateSource.BESIDE ? " (test build)" : ""); p.prefer="Start the game";
            MtDress.mirror(box,p);
            return p;
        },() -> {},250);
        setup.addView(setupPage,frame(-1,-1,Gravity.FILL));
        screen.addView(setup,frame(-1,-1,Gravity.FILL));

        drawer=new MtSheetView(this,() -> menu,this::leaveDrawer,0);
        drawer.setVisibility(View.GONE);
        screen.addView(drawer,frame(-1,-1,Gravity.FILL));
        setContentView(screen);
        setupPage.open();
    }
    private TextView heading(String s) {
        TextView t=text(s,16,ACCENT); t.setTypeface(Typeface.DEFAULT,Typeface.BOLD); t.setPadding(0,dp(14),0,dp(4)); return t;
    }

    private void fitSurface(int width,int height) {
        if (width<=0 || height<=0) return;
        int[] fit=fitSize(width,height);
        FrameLayout.LayoutParams p=(FrameLayout.LayoutParams)surface.getLayoutParams();
        if (p.width==fit[0] && p.height==fit[1]) return;
        p.width=fit[0]; p.height=fit[1];
        surface.post(() -> surface.setLayoutParams(p));
    }
    /** The shape of the running game's picture when it was started for the screen's (0: it was not). */
    private volatile double startedShape;
    private int[] fitSize(int width,int height) {
        // A running game keeps the shape it was started for; with the native output that is the screen's own.
        java.util.Map<String,String> ini=game!=null && startedWith!=null ? startedWith : settings().read();
        double aspect=GraphicsRule.shaped(ini)
            ? (game!=null && startedShape>0 ? startedShape : GraphicsRule.shapeFor(ini,width,height))
            : SettingsDialog.aspectOf(setting("aspect_ratio"),SettingsDialog.displaySize(this));
        return GraphicsRule.fit(aspect,width,height);
    }

    // ---------------------------------------------------------------- state

    private File dir(String key) { String p=prefs.getString(key,null); return p==null ? null : new File(p); }
    /** Where the version of the game is read: the update's folder when it is apart. */
    private File versioned() { File u=dir("update"); return u!=null ? u : dir("game"); }
    private boolean dumpChosen() { File g=dir("game"), u=versioned(); return g!=null && g.isDirectory() && new File(u,"eboot.bin").isFile(); }
    private NativeCpu.State codeStateNow() {
        File base=new File(BASE);
        String[] id=NativeCpu.identity(dumpChosen() ? versioned() : null);
        return NativeCpu.state(base,NativeCpu.deviceImageHash(base,false),id[0],id[1]);
    }

    private void refresh() {
        if (destroyed) return;
        boolean chosen=dumpChosen();
        // The game's own letters for the app's pages, before a game runs too.
        if (chosen) CanvasPainter.load(new File(FILES,"fonts"),prefs.getString("game",null),prefs.getString("update",null),() -> {});
        NativeCpu.State state=codeStateNow();
        boolean run=MtUnpackService.running;
        if (run) dumpState.setText(MtUnpackService.text+(MtUnpackService.total>0 ? ": "+(MtUnpackService.done*100/MtUnpackService.total)+" %" : ""));
        else if (chosen) dumpState.setText("Game: "+dir("game").getPath()+(dir("update")!=null ? "\nUpdate: "+dir("update").getPath() : "")
            +"\nAdd-ons: "+addonCount());
        else dumpState.setText("Not chosen yet. Choose a folder with your extracted game, update 1.09 and add-ons, or with their PKG files.");
        stopButton.setVisibility(run ? View.VISIBLE : View.GONE);
        dumpButton.setEnabled(!run && !busy);
        codeState.setText(state.ready() ? "Ready" : AotBuildService.active() ? "Being built" : !chosen ? "Needs your dump first" : state.blocker());
        buildButton.setEnabled(chosen && !run && !busy);
        buildButton.setText(state.ready() ? "Rebuild CPU instructions" : state.installed ? "Rebuild CPU instructions now" : "Build CPU instructions now");
        startButton.setEnabled(chosen && state.ready() && !run && !busy);
        if (chosen && !run && !busy && !startAsked) saves.offerRestore();
    }
    /** Those in the dump's folders (BB_ADDCONT) and those unpacked from PKGs into the app's storage. */
    private int addonCount() {
        File[] all=new File(BASE,"user/addcont/"+MtDump.TITLE).listFiles((d,n) -> !n.startsWith("."));
        String apart=prefs.getString("addcont","");
        return (all==null ? 0 : all.length)+(apart.isEmpty() ? 0 : apart.split(":").length);
    }
    private void say(String s) { message.setText(s==null ? "" : s); }

    // ---------------------------------------------------------------- the dump

    private void pickDump() {
        say("");
        Dress.show(new AlertDialog.Builder(this).setTitle("Your dump")
            .setMessage("Choose the folder that holds your own dump of Metaphor: ReFantazio (CUSA47038):\n\n"
                +"- an extracted game folder, with the 1.09 update and the add-ons (in folders beside it, or the update copied over the game), or\n"
                +"- the PKG files made from your dump: game, 1.09 update, add-ons.\n\nRetail PKGs are encrypted and cannot be used.")
            .setPositiveButton("Choose folder",(d,w) -> pick(PICK_DUMP)).setNegativeButton("Cancel",null).create());
    }
    private void pick(int request) {
        try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),request); }
        catch (Exception e) { say("No folder picker: "+e); }
    }
    static File folderOf(Uri tree) {
        try {
            String id=android.provider.DocumentsContract.getTreeDocumentId(tree);
            int colon=id.indexOf(':');
            return DocPath.volume(android.os.Environment.getExternalStorageDirectory(),colon<0 ? id : id.substring(0,colon),colon<0 ? "" : id.substring(colon+1));
        } catch (Exception e) { return null; }
    }

    private void chose(File folder) {
        busy=true; say("Looking through "+folder.getName()+"…"); refresh();
        worker.execute(() -> {
            MtDump.Found found=MtDump.scan(folder);
            if (found.game==null && !found.pkgs.isEmpty()) {
                try {
                    List<File> files=new ArrayList<>();
                    for (MtPkg.Pkg p:MtPkg.plan(found.pkgs)) files.add(p.file);
                    main.post(() -> { busy=false; say(""); refresh(); askDestination(files,folder); });
                } catch (MtPkg.Problem e) { main.post(() -> { busy=false; say(e.getMessage()); refresh(); }); }
                return;
            }
            String problem=MtDump.problem(found);
            if (problem!=null) { main.post(() -> { busy=false; say(problem); refresh(); }); return; }
            prefs.edit().putString("dumpRoot",folder.getPath()).commit(); // the save backups go beside the dump
            useDump(found);
        });
    }

    /** Worker thread: the choice remembered. */
    private void useDump(MtDump.Found found) {
        StringBuilder addons=new StringBuilder();
        for (MtDump.Addon a:found.addons) addons.append(addons.length()==0 ? "" : ":").append(a.dir.getPath());
        prefs.edit().putString("game",found.game.getPath()).putString("update",found.update==null ? null : found.update.getPath())
            .putString("addcont",addons.toString()).commit();
        main.post(() -> { busy=false; say(""); refresh(); startIfAsked(); });
    }

    /** For tests over adb, in a debuggable build only: am start ... --es dump <folder>, or --es game <folder>
     *  [--es update <folder>] [--es addcont <folder:folder>], and --ez start true to start the game without a touch. */
    private void testStart(Intent intent) {
        if (intent==null || (getApplicationInfo().flags&android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE)==0) return;
        startAsked=intent.getBooleanExtra("start",false);
        String dump=intent.getStringExtra("dump"), g=intent.getStringExtra("game");
        if (g!=null) {
            prefs.edit().putString("game",g).putString("update",intent.getStringExtra("update"))
                .putString("addcont",intent.getStringExtra("addcont")==null ? "" : intent.getStringExtra("addcont")).commit();
            refresh();
        }
        if (dump!=null) chose(new File(dump)); else startIfAsked();
    }
    private void startIfAsked() {
        if (!startAsked || busy || game!=null) return;
        startAsked=false;
        if (!dumpChosen()) say("No dump at the folders named."); else startPressed();
    }
    @Override protected void onNewIntent(Intent intent) { super.onNewIntent(intent); testStart(intent); pause.intent(intent); }
    /** Every file chooser goes through here (also for the pages of the app). */
    @Override public void startActivityForResult(Intent i,int code,Bundle options) { super.startActivityForResult(i,code,options); pause.ownScreen(true); }

    private void askDestination(List<File> pkgs,File folder) {
        File proposed=new File(folder,UpdateSource.BESIDE ? "Metaphor Test unpacked" : "Metaphor unpacked");
        Dress.show(new AlertDialog.Builder(this).setTitle("Unpack the PKGs")
            .setMessage(pkgs.size()+" PKG files. The game and the update are unpacked into\n\n"+proposed.getPath()
                +"\n\nwhich needs about as much free space as the PKGs take. Add-ons go into the app's storage.\n"
                +"You can stop and continue: choose the same folders again.")
            .setPositiveButton("Unpack here",(d,w) -> unpack(pkgs,proposed))
            .setNeutralButton("Other folder…",(d,w) -> { pendingPkgs=pkgs; pick(PICK_DEST); })
            .setNegativeButton("Cancel",null).create());
    }
    private void unpack(List<File> pkgs,File dest) {
        // A test build does not replace what another app unpacked and may be running from.
        if (UpdateSource.BESIDE && !dest.getName().equals("Metaphor Test unpacked") && (new File(dest,MtPkg.GAME_FOLDER).exists() || new File(dest,MtPkg.UPDATE_FOLDER).exists())) {
            say("That folder holds an unpacked game already. Choose another, empty one."); refresh();
            return;
        }
        MtUnpackService.start(this,pkgs,dest);
        unpacking=true; say(""); refresh();
    }
    private void pollUnpack() {
        if (destroyed) return;
        if (unpacking) {
            if (!MtUnpackService.running) {
                unpacking=false;
                if (MtUnpackService.error!=null) say(MtUnpackService.error);
                else if (MtUnpackService.finished) {
                    File dest=MtUnpackService.dest;
                    prefs.edit().remove("dumpRoot").apply(); // the save backups follow the unpacked game
                    busy=true;
                    worker.execute(() -> {
                        MtDump.Found found=new MtDump.Found();
                        File g=new File(dest,MtPkg.GAME_FOLDER), u=new File(dest,MtPkg.UPDATE_FOLDER);
                        found.game=g;
                        String[] id=NativeCpu.identity(g);
                        found.gameVersion=id[1];
                        if (new File(u,"eboot.bin").isFile()) { found.update=u; found.updateVersion=NativeCpu.identity(u)[1]; }
                        String problem=MtDump.problem(found);
                        if (problem!=null) main.post(() -> { busy=false; say(problem); refresh(); });
                        else useDump(found);
                    });
                }
            }
            refresh();
        }
        main.postDelayed(this::pollUnpack,1000);
    }

    // ---------------------------------------------------------------- the native code

    private RebuildDialog.Host rebuildHost() {
        return new RebuildDialog.Host() {
            @Override public File base() { return new File(BASE); }
            @Override public File gameDir() { return dumpChosen() ? dir("game") : null; }
            @Override public void toast(String t) { Toast.makeText(MtActivity.this,t,Toast.LENGTH_LONG).show(); }
            @Override public boolean gameRunning() { return game!=null; }
            @Override public void stopGame(Runnable after) { worker.execute(() -> { MtActivity.this.stopGame(); main.post(after); }); }
            @Override public void startGame() { startPressed(); }
            @Override public void quit() { finish(); }
            @Override public void report() { say("The logs are in the app's folder: metaphor/logs."); }
            @Override public void closed() { if (!destroyed) { immersive(); refresh(); } }
        };
    }
    private final Runnable buildListener=() -> {
        AotBuildService.Status st=AotBuildService.status();
        if (destroyed || setup==null) return;
        refresh();
        if (resumed && rebuild!=null && !rebuild.showing() && st.ended() && !st.acknowledged) {
            if (st.phase==AotBuildService.Phase.CANCELLED) AotBuildService.acknowledge(); else rebuild.showProgress();
        }
    };

    // ---------------------------------------------------------------- the game

    private void startPressed() {
        if (busy || !dumpChosen()) return;
        SurfaceHolder holder=surface.getHolder();
        setup.setVisibility(View.GONE);
        status.setText("Starting…"); status.setVisibility(View.VISIBLE);
        worker.execute(() -> {
            try {
                RuntimeInstaller.ensure(this,new File(FILES),m -> main.post(() -> status.setText(m)));
                if (!new File(BASE,"bionic/bin/metaphor-game").canExecute())
                    throw new IOException("This APK was built without the game runtime, so the game cannot start yet.");
                File base=new File(BASE);
                NativeCpu.State state=codeStateNow();
                String why=state.ready() ? NativeCpu.checksumProblem(base,state.info) : state.blocker();
                if (why!=null) { fail(why); return; }
                new File(FILES,"home/metaphor").mkdirs(); new File(FILES,"tmp").mkdirs();
                displayReady=true;
                if (game!=null) return;
                main.post(() -> attach(holder));
            } catch (Exception ex) { fail(ex.getMessage()!=null ? ex.getMessage() : ex.toString()); }
        });
    }
    /** Back to the three steps with the reason. */
    private void fail(String why) {
        android.util.Log.e(Title.TAG,String.valueOf(why));
        main.post(() -> { if (!destroyed) { status.setVisibility(View.GONE); setup.setVisibility(View.VISIBLE); say(why); refresh(); } });
    }
    private void attach(SurfaceHolder holder) {
        if (destroyed || !holder.getSurface().isValid()) return;
        String result=BbPresent.start(holder,getFilesDir()+"/bbpresent.sock");
        android.util.Log.i(Title.TAG,result);
        if (!result.startsWith("bridge running:")) { fail(result); return; }
        if (game==null) worker.execute(this::startGame);
        applyOverlay();
        pollFrames();
    }
    /** Every start comes through here: newer saves in the player's save folder are taken first (SaveScreen.beforeStart). */
    private void startGame() {
        if (destroyed || game!=null || replacingSaves || starting) return;
        starting=true;
        saves.beforeStart(() -> main.post(() -> {
            if (destroyed) return;
            setup.setVisibility(View.GONE); status.setVisibility(View.VISIBLE); // the question about the saves may have shown the start page
            worker.execute(() -> { starting=false; launchGame(); });
        }),() -> main.post(() -> { starting=false; if (!destroyed) showSetup(); }));
    }
    private void launchGame() {
        if (destroyed || game!=null || replacingSaves) return;
        pickRefreshRate();
        try { Thread.sleep(200); } catch (InterruptedException e) { return; } // the screen's mode is chosen on the UI thread
        new File(BASE,"ime.request").delete(); new File(BASE,"ime.request.result").delete(); new File(BASE,"dialog.request").delete();
        try {
            List<String> notes=new ArrayList<>();
            ProcessBuilder b=new ProcessBuilder("/system/bin/sh",BASE+"/run-bionic.sh","game").redirectErrorStream(true);
            Map<String,String> env=b.environment(); env.clear();
            env.put("PATH","/system/bin"); env.put("HOME",FILES+"/home/metaphor"); env.put("TMPDIR",FILES+"/tmp"); env.put("LANG","C.UTF-8");
            env.put("FXD_FILES",FILES); env.put("BB_ANDROID_INPUT","1"); env.put("BB_GAME_DIR",dir("game").getPath());
            if (dir("update")!=null) env.put("BB_UPDATE_DIR",dir("update").getPath());
            if (!prefs.getString("addcont","").isEmpty()) env.put("BB_ADDCONT",prefs.getString("addcont",""));
            env.put("BB_SCREEN_HZ",String.valueOf(Math.round(screenHz)));
            if ("auto".equals(gpuSetting())) {
                AutoDriver.Result auto=AutoDriver.resolve(this,drivers,GpuFamily.detect(BASE),Build.VERSION.SDK_INT,
                    m -> main.post(() -> status.setText(m)));
                env.put("BB_GPU_DRIVER",auto.id==null ? "system" : auto.id); env.put("BB_GPU_DRIVER_WHY",auto.line);
                notes.add(auto.line);
            }
            int[] size=screen.getWidth()>0 ? fitSize(screen.getWidth(),screen.getHeight()) : new int[]{1280,720};
            main.post(() -> fitSurface(screen.getWidth(),screen.getHeight()));
            int[] display=SettingsDialog.displaySize(this);
            settings().set("display_size",display[0]+"x"+display[1]);
            int[] picture=GraphicsRule.screen(setting("output_res"),size[0],size[1]);   // the final picture: output_res
            env.put("BB_SCREEN_W",String.valueOf(picture[0])); env.put("BB_SCREEN_H",String.valueOf(picture[1]));
            File log=new File(BASE,"logs/android-game.log"), previous=new File(BASE,"logs/android-game.prev.log");
            if (log.length()>0) { previous.delete(); log.renameTo(previous); }
            env.put("BB_GAME_LOG",log.getPath()); // the runtime's "Growth:" line gives its size
            long megabytes=32;
            try { megabytes=Long.parseLong(setting("log_max_mb").trim()); } catch (RuntimeException ignored) {}
            final long logLimit=megabytes<=0 ? Long.MAX_VALUE : megabytes<<20;
            startedWith=settings().read();
            startedShape=GraphicsRule.shaped(startedWith) ? GraphicsRule.shapeOf(size[0],size[1]) : 0;
            if (GraphicsRule.shapeOf(display[0],display[1])!=16/9.0) startedWith.put(GraphicsRule.DISPLAY_SHAPED,"1");
            env.put("BB_PAUSE_FILE",pause.page(BASE+"/pause.page"));
            notes.add(CpuGroup.await(CpuGroup::self,CpuGroup.WAIT_MS));
            if (destroyed) return;
            Process p=b.start();
            game=p; pause.started(pidOf(p));
            Thread t=new Thread(() -> {
                String stop=null;
                try (BufferedReader r=new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                    // A session of many hours may not fill the storage: past log_max_mb (32; 0: no limit) the log
                    // becomes the previous one and a new one starts, so at most twice that is kept.
                    PrintWriter out=new PrintWriter(log);
                    try {
                        for (String n:notes) out.println(n);
                        long written=0;
                        for (String line; (line=r.readLine())!=null;) {
                            out.println(line); out.flush();
                            if (line.startsWith("STOP:")) stop=line;
                            written+=line.length()+1;
                            if (written>logLimit) {
                                out.close(); previous.delete(); log.renameTo(previous); out=new PrintWriter(log); written=0;
                            }
                        }
                    } finally { out.close(); }
                    int code=p.waitFor();
                    if (game==p) { boolean still=pause.held(); game=null; pause.ended(); fail((still && code==137 ? "Android ended the game while it was paused, most likely for its memory." : "The game stopped ("+code+").")+(stop!=null ? "\n"+stop : "")+"\nLog: the app's metaphor/logs/android-game.log"); }
                } catch (Exception ex) { if (!destroyed && game==p) fail(ex.toString()); }
            },"game-log");
            t.setDaemon(true); t.start();
        } catch (Exception ex) { fail(ex.toString()); }
    }
    private void stopGame() {
        Process p=game; game=null;
        pause.ended();
        if (p==null) return;
        // Android's destroyForcibly only asks, and a running game may not answer: swiping the app away then hung it until
        // Android ended it (0.9.23, "bg anr"). So: one second, then the end for certain, and never a wait without a limit.
        int pid=pidOf(p);
        p.destroyForcibly();
        try {
            if (p.waitFor(1,java.util.concurrent.TimeUnit.SECONDS)) return;
            if (pid>0) android.os.Process.killProcess(pid);
            if (!p.waitFor(3,java.util.concurrent.TimeUnit.SECONDS)) android.util.Log.w(Title.TAG,"the game's process "+pid+" is still there");
        } catch (InterruptedException e) { if (pid>0) android.os.Process.killProcess(pid); Thread.currentThread().interrupt(); }
    }
    private void restartGame() {
        closeDrawer(); setup.setVisibility(View.GONE); status.setText("Restarting…"); status.setVisibility(View.VISIBLE);
        worker.execute(() -> { stopGame(); if (displayReady) startGame(); else main.post(this::startPressed); });
    }
    private void pollFrames() {
        if (destroyed || game==null) { if (!destroyed && displayReady) main.postDelayed(this::pollFrames,1000); return; }
        if (BbPresent.framesIfLoaded()>0) status.setVisibility(View.GONE);
        main.removeCallbacksAndMessages("frames");
        main.postDelayed(this::pollFrames,1000);
    }

    private static int pidOf(Process p) {
        String s=String.valueOf(p); int at=s.indexOf("pid=");
        if (at>=0) {
            int end=at+4; while (end<s.length() && Character.isDigit(s.charAt(end))) ++end;
            try { return Integer.parseInt(s.substring(at+4,end)); } catch (NumberFormatException ignored) {}
        }
        try { java.lang.reflect.Field f=p.getClass().getDeclaredField("pid"); f.setAccessible(true); return f.getInt(p); }
        catch (ReflectiveOperationException | RuntimeException e) { return 0; }
    }

    // ---------------------------------------------------------------- text input (the game asks for a name)

    /** One loop for the life of the screen: the keyboard comes up when a running game asks, and goes when the game does. */
    private void pollIme() {
        if (destroyed) return;
        File request=new File(BASE,"ime.request");
        if (keyboard==null && game!=null && !pause.byPlayer()) {
            MtIme.Request r=MtIme.read(request);
            if (r!=null) {
                pad.reset(); closeDrawer(); overlay.release();
                keyboard=new MtKeyboard(this,r,ButtonNames.style(setting(ButtonNames.KEY)),(ok,value) -> {
                    keyboard=null; keyboardGame=null;
                    if (!MtIme.answer(request,ok,value)) android.util.Log.e(Title.TAG,"The text answer could not be written");
                    pad.reset(); immersive();
                });
                keyboardGame=game;
                keyboard.show();
            }
        } else if (keyboard!=null && game!=keyboardGame) keyboard.close();
        // The guide on the second screen.
        if (guide==null) guide=new GuideScreen(this,screen,new File(BASE),new File(FILES,"guide"),this::pickGuide);
        guide.overlayLook(prefs.getInt("over_place",0),prefs.getInt("over_place_fight",0),prefs.getInt("over_size",1),prefs.getInt("over_opacity",85)/100f);
        boolean running=game!=null && !backgrounded;
        guide.poll(game,running && prefs.getBoolean("guide",true),running && prefs.getBoolean("over",false));
        // The system's messages (save, error), looked at by the same loop.
        if (notice==null) notice=new MtNotice(this,new File(BASE),
            () -> { pad.reset(); closeDrawer(); overlay.release(); },() -> { pad.reset(); immersive(); });
        if (game==null) notice.close(); else notice.poll(keyboard==null && !backgrounded && !pause.byPlayer());
        main.postDelayed(this::pollIme,250);
    }

    // ---------------------------------------------------------------- settings, menu

    private void pickGuide() {
        Intent i=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        try { startActivityForResult(i,PICK_GUIDE); }
        catch (RuntimeException e) { Toast.makeText(this,"This device has no file chooser.",Toast.LENGTH_LONG).show(); }
    }

    private volatile Map<String,String> startedWith;   // metaphor.ini as the running game got it
    private SettingsDialog settings() {
        SettingsDialog d=new SettingsDialog(this,new File(BASE,"metaphor.ini"),() -> { if (game!=null) restartGame(); });
        d.running=game!=null ? startedWith : null;
        d.screen=() -> worker.execute(this::pickRefreshRate);
        return d;
    }
    private String setting(String key) {
        File ini=new File(BASE,"metaphor.ini");
        if (!ini.isFile()) ini=new File(BASE,"metaphor.default.ini");
        return ini.isFile() ? settings().read().get(key) : null;
    }
    private String gpuSetting() { String v=setting("gpu_driver"); return v==null || v.isEmpty() ? "auto" : v; }
    private File losslessDll() {
        for (File f:new File[]{new File(BASE,"Lossless.dll"),new File("/storage/emulated/0/Metaphor/Lossless.dll")})
            if (f.isFile() && f.length()>0) return f;
        return null;
    }
    private boolean frameGenReady() {
        String model=FrameGenDialog.model(setting("lsfg_model"));
        if (GraphicsRule.NATIVE.equals(model)) return true;
        return "mako".equals(model) ? MakoModel.installed(new File(BASE)) : losslessDll()!=null;
    }
    /** The screen runs at a whole multiple of the frame rate limit (times the frame generation multiplier), so that each
     *  picture stays as long as the next: 30 on 60 Hz, 40 on 120, 90 on 90. The smallest such mode of this resolution,
     *  else the fastest. screen_rate=system in the settings file leaves the screen as the system has it (not for frame
     *  generation). */
    private void pickRefreshRate() {
        int frames=GraphicsRule.pictures(settings().read(),frameGenReady());
        String limit=setting("fps_limit");
        final float target=frames*(limit!=null && limit.matches("40|45|60|90|120") ? Integer.parseInt(limit) : "0".equals(limit) ? 1000 : 30);
        final boolean choose=frames>1 || (!"0".equals(limit) && !"system".equals(setting("screen_rate")));
        main.post(() -> {
            if (destroyed) return;
            android.view.Display display=Build.VERSION.SDK_INT>=30 ? getDisplay() : getWindowManager().getDefaultDisplay();
            android.view.Display.Mode now=display.getMode();
            int id=0, fastest=0; float best=0, lowest=1000;
            if (choose) for (android.view.Display.Mode m:display.getSupportedModes()) {
                if (m.getPhysicalWidth()!=now.getPhysicalWidth() || m.getPhysicalHeight()!=now.getPhysicalHeight()) continue;
                float times=m.getRefreshRate()/target;
                if (Math.round(times)>=1 && Math.abs(times-Math.round(times))*target<1 && m.getRefreshRate()<lowest) { lowest=m.getRefreshRate(); id=m.getModeId(); }
                if (m.getRefreshRate()>best) { best=m.getRefreshRate(); fastest=m.getModeId(); }
            }
            int chosen=id==0 ? fastest : id;
            WindowManager.LayoutParams a=getWindow().getAttributes();
            if (a.preferredDisplayModeId!=chosen) { a.preferredDisplayModeId=chosen; getWindow().setAttributes(a); }
            screenHz=now.getRefreshRate();
            for (android.view.Display.Mode m:display.getSupportedModes()) if (m.getModeId()==chosen) screenHz=m.getRefreshRate();
            writeScreenHz(Math.round(screenHz));
        });
    }

    private void writeScreenHz(int hz) {
        File state=new File(BASE,"lsfg.state");
        if (!state.isFile()) return; // the launch script writes it (with BB_SCREEN_HZ)
        try {
            StringBuilder out=new StringBuilder();
            for (String line:SafeWrite.readLines(state)) if (!line.startsWith("screen_hz=")) out.append(line).append('\n');
            SafeWrite.write(state,out.append("screen_hz=").append(hz).append('\n').toString());
        } catch (IOException e) { android.util.Log.w(Title.TAG,"lsfg.state: "+e); }
    }

    /** The menu's page that is open (its row's name; empty: the menu itself), and the one just left, where the menu opens again. */
    private String subPage="", leftPage="";
    /** A line of the menu (MtPage.entry says how its second line is shown; MtLook draws it). */
    private MtPage.Row item(String label,String detail,Runnable action) { return menu.entry(label,detail,action); }
    private void fillDrawer() {
        if (!subPage.isEmpty()) {
            menu=subPage.equals("Cheats") ? Cheats.page(this::setting,this::setCheat,this::leaveDrawer)
                : subPage.startsWith(SavesPage.MAIN) ? saves.page(subPage,this::openPage,this::leaveDrawer)
                : subPage.equals(UpdatePage.NAME) ? updates.page(this::leaveDrawer)
                : DebugPage.page(this::setting,(key,value) -> { settings().setLive(key,value); fillDrawer(); },this::leaveDrawer);
            if (!leftPage.isEmpty()) { menu.prefer=leftPage; leftPage=""; }
            drawer.invalidate();
            return;
        }
        menu=new MtPage(); menu.title="Menu"; menu.prefer=leftPage; leftPage="";
        item("Back",null,this::closeDrawer);
        if (game!=null) {
            item(pause.byPlayer() ? "Play game" : "Pause game",null,() -> { closeDrawer(); pause.toggle(); });
            item("Restart game","Unsaved progress is lost",() -> confirm("Restart the game?",this::restartGame));
        }
        java.util.Set<String> waiting=pendingKeys();
        MtPage.Row graphics=item("Graphics","Upscaler, render scale, sharpness, frame rate limit",() -> { closeDrawer(); settings().show(); });
        if (GraphicsRule.menuMark(waiting,false)!=null) graphics.value=GraphicsRule.menuMark(waiting,false);
        // Another screen than the game was started for (a foldable opened): shown with bars until then.
        else if (game!=null && startedShape>0 && screen.getWidth()>0
                && Math.abs(GraphicsRule.shapeFor(settings().read(),screen.getWidth(),screen.getHeight())/startedShape-1)>0.01)
            graphics.value="A restart fills the screen";
        boolean counter="1".equals(setting("show_fps"));
        item("Show FPS",counter ? "On" : "Off",() -> { settings().showFps(!counter); fillDrawer(); });
        MtPage.Row cheats=item("Cheats","EXP, money and MAG",() -> { subPage="Cheats"; fillDrawer(); });
        cheats.value=Cheats.summary(this::setting);
        MtPage.Row generation=item("Bloodframe","Frame generation: "+FrameGenDialog.summary(setting("frame_generation"),setting("upscaler"),setting("lsfg_multiplier"),
            setting("lsfg_model"),frameGenReady()),() -> {
                closeDrawer();
                new FrameGenDialog(this,settings(),new File(BASE,"lsfg.state"),lossless,this::pickRefreshRate).show();
            });
        if (GraphicsRule.frameGenMark(waiting)!=null) generation.value=GraphicsRule.frameGenMark(waiting);
        int legend=ButtonNames.style(setting(ButtonNames.KEY));
        item("Button legend",ButtonNames.TITLES[legend]+": "+ButtonNames.faces(legend),() -> { closeDrawer(); pickLegend(); })
            .value=ButtonNames.TITLES[legend];
        MtPage.Row driver=item("GPU driver",driverName(),() -> { closeDrawer(); showDrivers(); });
        if (GraphicsRule.menuMark(waiting,true)!=null) driver.value=GraphicsRule.menuMark(waiting,true);
        boolean on=prefs.getBoolean("overlay",false);
        item("On-screen controller",on ? "On" : "Off",() -> { prefs.edit().putBoolean("overlay",!on).apply(); overlay.release(); closeDrawer(); });
        item("Edit controller layout",null,() -> { prefs.edit().putBoolean("overlay",true).apply(); closeDrawer(); overlay.edit(null); applyOverlay(); });
        boolean vib=prefs.getBoolean("vibration",true);
        item("Vibration",vib ? "On" : "Off",() -> { prefs.edit().putBoolean("vibration",!vib).apply(); rumble.setEnabled(!vib); fillDrawer(); });
        boolean waits=prefs.getBoolean(GamePause.KEY,true);
        item("Pause in background",waits ? "On" : "Off",() -> { prefs.edit().putBoolean(GamePause.KEY,!waits).apply(); fillDrawer(); });
        item("Remap buttons",null,() -> { closeDrawer(); new ButtonRemapDialog(this,pad).show(); });
        item("Dump and CPU instructions","The three steps",() -> { closeDrawer(); if (game!=null) confirm("Quit the running game?",() -> worker.execute(() -> { stopGame(); main.post(this::showSetup); })); else showSetup(); });
        boolean second=prefs.getBoolean("guide",true);
        item("Second screen guide",second ? "On" : "Off",() -> { prefs.edit().putBoolean("guide",!second).apply(); fillDrawer(); });
        boolean overOn=prefs.getBoolean("over",false);
        item("On-screen guide",overOn ? "On" : "Off",() -> { prefs.edit().putBoolean("over",!overOn).apply(); fillDrawer(); });
        if (overOn) {
            int where=prefs.getInt("over_place",0), whereFight=prefs.getInt("over_place_fight",0), big=prefs.getInt("over_size",1), solid=prefs.getInt("over_opacity",85);
            String[] sizes={"Small","Medium","Large"};
            item("On-screen guide: place on the field",GuideOverlay.PLACES[where%GuideOverlay.PLACES.length],() -> { prefs.edit().putInt("over_place",(where+1)%GuideOverlay.PLACES.length).apply(); fillDrawer(); });
            item("On-screen guide: place in a fight",GuideOverlay.PLACES[whereFight%GuideOverlay.PLACES.length],() -> { prefs.edit().putInt("over_place_fight",(whereFight+1)%GuideOverlay.PLACES.length).apply(); fillDrawer(); });
            item("On-screen guide: size",sizes[big%3],() -> { prefs.edit().putInt("over_size",(big+1)%3).apply(); fillDrawer(); });
            item("On-screen guide: opacity",solid+" %",() -> { prefs.edit().putInt("over_opacity",solid>=100 ? 55 : solid+15).apply(); fillDrawer(); });
        }
        item("Prepare the day guide","From powerpyx.com, kept on this device",() -> { closeDrawer(); if (guide!=null) guide.prepare(); });
        item("Import a day guide","A guide file of your own",() -> { closeDrawer(); pickGuide(); });
        item("Saves",saves.summary(),() -> openPage(SavesPage.MAIN));
        item(UpdatePage.NAME,updates.summary(),() -> openPage(UpdatePage.NAME));
        item("Debug",DebugPage.summary(this::setting),() -> { subPage="Debug"; fillDrawer(); });
        item("About","By ducvd89@gmail.com",() -> { closeDrawer(); about(); });
        item("Quit",null,() -> confirm("Quit?",this::finish));
        drawer.invalidate();
    }
    private void openPage(String page) { subPage=page; fillDrawer(); }
    /** B, Back and a tap beside the menu: from a page of the menu to the one it was opened from, from the menu to the game. */
    private void leaveDrawer() {
        if (drawerOpen && !subPage.isEmpty()) {
            int cut=subPage.lastIndexOf('/');
            leftPage=subPage.substring(cut+1); subPage=cut<0 ? "" : subPage.substring(0,cut);
            fillDrawer();
        }
        else closeDrawer();
    }
    /** A cheat changed: kept in metaphor.ini, and the running game follows metaphor/game-cheats.state. */
    private void setCheat(String key,String value) {
        settings().set(key,value);
        try { SafeWrite.write(new File(BASE,Cheats.FILE),Cheats.state(this::setting)); }
        catch (IOException e) { android.util.Log.w(Title.TAG,Cheats.FILE+": "+e); }
        fillDrawer();
    }
    /** The pictures of buttons the game draws. The running game follows metaphor/legend.state (written aside and renamed). */
    private void pickLegend() {
        Dress.show(new AlertDialog.Builder(this).setTitle("Button legend")
            .setSingleChoiceItems(ButtonNames.TITLES,ButtonNames.style(setting(ButtonNames.KEY)),(d,i) -> {
                settings().set(ButtonNames.KEY,ButtonNames.VALUES[i]);
                try { SafeWrite.write(new File(BASE,"legend.state"),ButtonNames.VALUES[i]+"\n"); }
                catch (IOException e) { android.util.Log.w(Title.TAG,"legend.state: "+e); }
                nameButtons();
                d.dismiss();
            })
            .setNegativeButton("Cancel",null).create());
    }
    /** The help line names the pad's buttons as the game's prompts are set to. */
    private void nameButtons() { MtLook.legend(ButtonNames.style(setting(ButtonNames.KEY))); }
    private void showSetup() { status.setVisibility(View.GONE); setup.setVisibility(View.VISIBLE); refresh(); if (!drawerOpen) setupPage.requestFocus(); applyOverlay(); }
    private void confirm(String title,Runnable action) {
        Dress.show(new AlertDialog.Builder(this).setTitle(title).setMessage("Unsaved progress will be lost.")
            .setNegativeButton("Cancel",null).setPositiveButton("OK",(d,w) -> action.run()).create());
    }
    private void openDrawer() {
        if (drawerOpen) return;
        drawerOpen=true; subPage=leftPage=""; overlay.release(); pad.reset(); rumble.setDrawer(true);
        fillDrawer(); drawer.open(); applyOverlay();
    }
    private void closeDrawer() {
        if (!drawerOpen) return;
        drawerOpen=false; pad.reset(); rumble.setDrawer(false);
        drawer.setVisibility(View.GONE); if (setup.getVisibility()==View.VISIBLE) setupPage.requestFocus(); applyOverlay(); immersive();
    }
    private void applyOverlay() {
        boolean show=!drawerOpen && !pause.byPlayer() && setup.getVisibility()!=View.VISIBLE && (overlay.isEditing() || prefs.getBoolean("overlay",false));
        overlay.setVisibility(show ? View.VISIBLE : View.INVISIBLE);
        // The menu's mark: not over the start page (it has its own Menu) or the open menu; faint while playing.
        pause.covered(drawerOpen || setup.getVisibility()==View.VISIBLE || overlay.isEditing());
    }
    private void about() {
        String version="";
        try { version=" "+getPackageManager().getPackageInfo(getPackageName(),0).versionName; } catch (Exception ignored) {}
        Dress.show(new AlertDialog.Builder(this).setTitle("About").setMessage(Title.FULL+version+"\nAndroid port by ducvd89@gmail.com\n\n"
            +(UpdateSource.BESIDE ? "A changed test build, not made or supported by the port's author.\n\n" : "")
            +"Based on bbport by deadinside28 \u2014 https://github.com/deadinside28/bloodborne_pc\n\n"
            +"Free software under GPL-3.0-or-later. No game files are included.")
            .setNegativeButton("Licenses",(d,w) -> licenses()).setPositiveButton("Close",null).create());
    }
    /** The legal notices window. It opens with tools/mt/NOTICE, whose line about bbport has to stay word for word (ADDITIONAL_TERMS.md, section 1). */
    private void licenses() {
        String text="";
        try (InputStream in=getAssets().open("THIRD_PARTY_LICENSES.txt")) {
            java.io.ByteArrayOutputStream out=new java.io.ByteArrayOutputStream();
            byte[] buf=new byte[8192]; for (int n; (n=in.read(buf))>0;) out.write(buf,0,n);
            text=out.toString("UTF-8").trim();
        } catch (IOException e) { text="The license texts could not be read."; }
        TextView t=text(text,12,TEXT); t.setPadding(dp(24),dp(8),dp(24),dp(8));
        ScrollView s=new ScrollView(this); s.addView(t);
        Dress.show(new AlertDialog.Builder(this).setTitle("Licenses").setView(s).setPositiveButton("Close",null).create());
    }
    private SaveScreen.Host savesHost() {
        return new SaveScreen.Host() {
            @Override public boolean gameRunning() { return game!=null; }
            @Override public void stopGame(Runnable then) { worker.execute(() -> { MtActivity.this.stopGame(); displayReady=false; main.post(() -> { closeDrawer(); showSetup(); then.run(); }); }); }
            @Override public void replacing(boolean on) { replacingSaves=on; busy=on; if (on) { closeDrawer(); showSetup(); } else refresh(); }
            @Override public void changed() { if (drawerOpen && (subPage.isEmpty() || subPage.startsWith(SavesPage.MAIN))) fillDrawer(); }
        };
    }

    private String driverName() {
        String choice=gpuSetting();
        if ("auto".equals(choice)) return "Automatic";
        DriverManager.Driver d=drivers.find(choice);
        return d==null ? "Phone's own driver" : d.title();
    }
    /** A choice is marked and saved; with a running game it is taken at the next start, which the button offers. */
    private void showDrivers() {
        List<String> names=new ArrayList<>(), values=new ArrayList<>();
        names.add("Automatic (the bundled driver for this GPU)"); values.add("auto");
        names.add("Phone's own driver"); values.add("system");
        for (DriverManager.Driver d:drivers.list()) { names.add(d.title()); values.add(d.id); }
        final AlertDialog dialog=new AlertDialog.Builder(this).setTitle("GPU driver")
            .setSingleChoiceItems(names.toArray(new String[0]),Math.max(0,values.indexOf(gpuSetting())),
                (d,i) -> settings().set("gpu_driver",values.get(i)))
            .setPositiveButton("Done",(d,w) -> { if (driverPending()) restartGame(); })
            .setNeutralButton("Install a driver zip…",(d,w) -> {
                try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),PICK_DRIVER); }
                catch (Exception e) { say("No file picker: "+e); }
            }).setNegativeButton("Later",null).create();
        Dress.show(dialog);
        new Runnable() {
            @Override public void run() {
                if (!dialog.isShowing()) return;
                boolean pending=driverPending();
                dialog.setTitle(pending ? "GPU driver  \u00b7  after a restart" : "GPU driver");
                Button done=dialog.getButton(AlertDialog.BUTTON_POSITIVE), later=dialog.getButton(AlertDialog.BUTTON_NEGATIVE);
                if (done!=null) done.setText(pending ? "Apply & restart" : "Done");
                if (later!=null) later.setVisibility(pending ? View.VISIBLE : View.GONE);
                main.postDelayed(this,250);
            }
        }.run();
    }
    private java.util.Set<String> pendingKeys() {
        return GraphicsRule.pending(game!=null ? startedWith : null,settings().read());
    }
    private boolean driverPending() { return pendingKeys().contains("gpu_driver"); }

    private final FrameGenDialog.LosslessHost lossless=new FrameGenDialog.LosslessHost() {
        @Override public File dll() { return losslessDll(); }
        @Override public void signIn(Runnable done) {}   // no Steam sign-in in this app (Title.STEAM)
        @Override public void choose(Runnable done) {
            dllDone=done;
            try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),PICK_DLL); }
            catch (Exception e) { say("No file picker: "+e); }
        }
    };
    /** The player's own Lossless.dll into metaphor/. */
    private void copyDll(Uri from,Runnable done) {
        worker.execute(() -> {
            File part=new File(BASE,"Lossless.dll.part");
            String problem=null;
            try (InputStream in=getContentResolver().openInputStream(from); FileOutputStream out=new FileOutputStream(part)) {
                byte[] buf=new byte[1<<16]; long total=0; boolean mz=false;
                for (int n; (n=in.read(buf))>0;) {
                    if (total==0) mz=n>1 && buf[0]=='M' && buf[1]=='Z';
                    total+=n;
                    if (total>256L<<20) break;
                    out.write(buf,0,n);
                }
                if (!mz || total>256L<<20) problem="That file is not Lossless.dll.";
            } catch (Exception e) { problem="Lossless.dll could not be copied: "+e.getMessage(); }
            if (problem==null && !part.renameTo(new File(BASE,"Lossless.dll"))) problem="Lossless.dll could not be saved.";
            part.delete();
            String p=problem;
            main.post(() -> { if (p!=null) Toast.makeText(this,p,Toast.LENGTH_LONG).show(); if (done!=null) done.run(); });
        });
    }

    @Override protected void onActivityResult(int code,int result,Intent data) {
        super.onActivityResult(code,result,data);
        immersive(); pause.ownScreen(false);
        if (saves.result(code,result,data)) return;
        Uri uri=result==RESULT_OK && data!=null ? data.getData() : null;
        if (code==PICK_DLL) { Runnable done=dllDone; dllDone=null; if (uri!=null) copyDll(uri,done); else if (done!=null) done.run(); return; }
        if (uri==null) return;
        if (code==PICK_GUIDE) { if (guide!=null) guide.importFile(uri); return; }
        if (code==PICK_DUMP) { File f=folderOf(uri); if (f!=null && f.isDirectory()) chose(f); else say("That folder cannot be read as files."); }
        else if (code==PICK_DEST) { File f=folderOf(uri); if (f!=null && pendingPkgs!=null) unpack(pendingPkgs,f); }
        else if (code==PICK_DRIVER) worker.execute(() -> {
            String r;
            try (InputStream in=getContentResolver().openInputStream(uri)) {
                DriverManager.Driver d=drivers.install(in,"driver.zip"); settings().set("gpu_driver",d.id); r="Installed "+d.title();
            } catch (Exception e) { r="The driver could not be installed: "+e.getMessage(); }
            String t=r; main.post(() -> Toast.makeText(this,t,Toast.LENGTH_LONG).show());
        });
    }

    // ---------------------------------------------------------------- input, life cycle

    @Override public void onBackPressed() {
        if (drawerOpen) leaveDrawer(); else openDrawer();
    }
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        if (e.getActionMasked()==MotionEvent.ACTION_DOWN) { touchX=e.getX(); touchY=e.getY(); }
        boolean swipe=touchX<dp(28) && e.getX()-touchX>dp(40);
        if (e.getActionMasked()==MotionEvent.ACTION_UP && !drawerOpen && swipe && Math.abs(e.getY()-touchY)<dp(90)) {
            openDrawer(); return true;
        }
        return super.dispatchTouchEvent(e);
    }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int code=e.getKeyCode();
        if (code==KeyEvent.KEYCODE_BACK || code==KeyEvent.KEYCODE_BUTTON_MODE) { if (e.getAction()==KeyEvent.ACTION_UP) onBackPressed(); return true; }
        if (drawerOpen || setup.getVisibility()==View.VISIBLE) {
            if (code==KeyEvent.KEYCODE_BUTTON_B || e.getScanCode()==305) { if (e.getAction()==KeyEvent.ACTION_UP) leaveDrawer(); return true; }
            if (code==KeyEvent.KEYCODE_BUTTON_A || e.getScanCode()==304) {
                if (e.getAction()==KeyEvent.ACTION_UP && getCurrentFocus()!=null) getCurrentFocus().performClick();
                return true;
            }
            return super.dispatchKeyEvent(e);
        }
        return pause.key(e) || !pause.byPlayer() && pad.key(e) || super.dispatchKeyEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (drawerOpen || setup.getVisibility()==View.VISIBLE) return super.dispatchGenericMotionEvent(e);
        return pause.motion(e) || !pause.byPlayer() && pad.motion(e) || super.dispatchGenericMotionEvent(e);
    }
    private void immersive() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }
    @Override public void onWindowFocusChanged(boolean focus) { super.onWindowFocusChanged(focus); if (focus) immersive(); else if (pad!=null) pad.reset(); }
    @Override protected void onStart() { super.onStart(); backgrounded=false; pause.back(); }
    @Override protected void onStop() { backgrounded=true; pause.left(prefs.getBoolean(GamePause.KEY,true),keyboard!=null || notice!=null && notice.showing()); saves.flush(); if (guide!=null) guide.poll(game,false,false); super.onStop(); }
    @Override protected void onResume() { super.onResume(); resumed=true; main.post(buildListener); }
    @Override protected void onPause() { resumed=false; overlay.release(); pad.reset(); super.onPause(); }
    @Override protected void onDestroy() {
        destroyed=true; if (keyboard!=null) keyboard.close(); if (notice!=null) notice.close(); rebuild.close(); AotBuildService.unlisten(buildListener); pad.reset(); rumble.close(); audio.stop();
        main.removeCallbacksAndMessages(null); stopGame(); pause.close(); saves.close(); updates.close(); if (guide!=null) guide.close(); worker.shutdownNow(); super.onDestroy();
    }
}
