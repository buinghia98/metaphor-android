// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.widget.Toast;
import com.ducvd89.metaphor.UpdatePage.Phase;
import com.ducvd89.metaphor.UpdateProblem.Why;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.DateFormat;
import java.util.Arrays;
import java.util.Date;
import java.util.HashSet;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;

/** The app's update, as in the owner's P3R port: looks for a newer release on GitHub, downloads it in the background, and
 *  installs it with Android's question when the player says so. Which release, from where and how its file is checked:
 *  UpdateRules, UpdateDownload. The repository is a setting of the build (UpdateSource, tools/mt/build-apk.sh); without one
 *  nothing goes to the network. All methods on the UI thread unless said otherwise. */
final class Updates {
    interface Host {
        boolean gameRunning();
        void stopGame(Runnable then);
        /** Null when the saves are backed up, else why not. */
        void backUpSaves(Consumer<String> then);
        void changed();
        /** An update is downloaded: a good moment to offer it may be now. */
        void ready();
    }
    static final String PREFS="app-update", REOPEN="reopen";
    private static final String AUTOMATIC="automatic", OFFER="offer", CHECKED="checked", TRIED="tried", LATER="later", LATER_AT="laterAt";
    private static final long HOUR=3600_000L, EVERY=12*HOUR, AGAIN=HOUR, LATER_FOR=24*HOUR;
    /** The one that a receiver's news go to. */
    private static volatile Updates live;

    private final Activity activity;
    private final Host host;
    private final String repo=UpdateSource.REPO;
    private final SharedPreferences prefs;
    private final File dir;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final ExecutorService thread=Executors.newSingleThreadExecutor(r -> {
        Thread t=new Thread(() -> { android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND); r.run(); },"app-update");
        t.setDaemon(true);
        return t;
    });
    private final UpdatePage.View view=new UpdatePage.View();
    private UpdateRules.Offer offer;
    private volatile boolean stopped, closed;
    private boolean asking;

    Updates(Activity activity,Host host) {
        this.activity=activity; this.host=host;
        prefs=activity.getSharedPreferences(PREFS,Context.MODE_PRIVATE);
        dir=new File(activity.getCacheDir(),"app-update");
        String version="0";
        try { version=activity.getPackageManager().getPackageInfo(activity.getPackageName(),0).versionName; }
        catch (PackageManager.NameNotFoundException ignored) {}
        view.installed=String.valueOf(version);
        view.source=UpdateRules.repo(repo);
        view.automatic=prefs.getBoolean(AUTOMATIC,true);
        view.any=prefs.getBoolean("any",true);
        live=this;
        offer=UpdateRules.Offer.of(prefs.getString(OFFER,null));
        int[] now=UpdateRules.version(view.installed,true);
        if (offer!=null && (now==null || !view.source || !UpdateRules.first(offer.url,repo) || UpdateRules.compare(UpdateRules.version(offer.version,false),now)<=0)) forget(); // installed, or of another source
        found();
    }
    void close() { closed=stopped=true; if (live==this) live=null; thread.shutdown(); }

    private void forget() { offer=null; prefs.edit().remove(OFFER).apply(); UpdateDownload.clear(dir); }
    private void found() {
        view.phase=offer==null ? Phase.IDLE : UpdateDownload.ready(dir,offer) ? Phase.READY : Phase.FOUND;
        view.version=offer==null ? "" : offer.version;
        view.total=offer==null ? 0 : offer.size;
        view.done=view.phase==Phase.FOUND ? new File(dir,"update.part").length() : 0;
    }
    private boolean gone() { return closed || activity.isFinishing() || activity.isDestroyed(); }
    private void post(Runnable r) { main.post(() -> { if (!gone()) { r.run(); host.changed(); } }); }
    private void toast(String s) { Toast.makeText(activity,s,Toast.LENGTH_LONG).show(); }
    private static boolean passed(long since,long span) { long now=System.currentTimeMillis(); return now<since || now-since>=span; }

    String summary() { return UpdatePage.summary(view); }
    MtPage page(Runnable back) {
        long at=prefs.getLong(CHECKED,0);
        view.checked=at==0 ? null : DateFormat.getDateTimeInstance(DateFormat.MEDIUM,DateFormat.SHORT).format(new Date(at));
        return UpdatePage.page(view,this::act,back);
    }
    private void act(String what) {
        switch (what) {
            case UpdatePage.CHECK: check(false); break;
            case UpdatePage.DOWNLOAD: download(false,false); break;
            case UpdatePage.STOP: stopped=true; break;
            case UpdatePage.INSTALL: install(() -> {}); break;
            default:
                view.automatic=!view.automatic; prefs.edit().putBoolean(AUTOMATIC,view.automatic).apply();
        }
        host.changed();
    }

    // ---------------------------------------------------------------- look and download

    /** At the app's start: looks when it is time to, and goes on with a download that was cut short. */
    void atStart() {
        if (!view.source || !view.automatic || host.gameRunning() || view.phase==Phase.READY) return;
        if (passed(prefs.getLong(CHECKED,0),EVERY) && passed(prefs.getLong(TRIED,0),AGAIN)) check(true);
        else if (view.phase==Phase.FOUND) download(true,false);
    }
    private void check(boolean quiet) {
        if (!view.source || view.phase==Phase.CHECKING || view.phase==Phase.RUNNING || view.phase==Phase.INSTALLING) return;
        view.phase=Phase.CHECKING; view.problem=null;
        prefs.edit().putLong(TRIED,System.currentTimeMillis()).apply();
        thread.execute(() -> {
            UpdateRules.Found f=null; UpdateProblem problem=null;
            try { UpdateNet.network(activity,true); f=UpdateRules.newest(UpdateNet.releases(repo),view.installed,repo); }
            catch (UpdateProblem e) { problem=e; }
            catch (RuntimeException e) { problem=new UpdateProblem(Why.LIST,String.valueOf(e)); }
            UpdateRules.Found got=f; UpdateProblem p=problem;
            post(() -> {
                if (p!=null) {
                    android.util.Log.i(Title.TAG,"update check: "+p.getMessage());
                    found(); view.problem=p.why.text;
                    return;
                }
                prefs.edit().putLong(CHECKED,System.currentTimeMillis()).putBoolean("any",got.any).apply();
                view.any=got.any;
                if (got.offer==null) { forget(); found(); view.phase=Phase.NONE; return; }
                if (!got.offer.same(offer)) UpdateDownload.clear(dir);
                offer=got.offer; prefs.edit().putString(OFFER,offer.text()).apply();
                found();
                if (quiet && view.phase==Phase.FOUND) download(true,false);
            });
        });
    }
    /** `quiet`: started by itself, so only over a network that costs nothing and without a question. */
    private void download(boolean quiet,boolean anyway) {
        if (offer==null || view.phase!=Phase.FOUND) return;
        view.phase=Phase.RUNNING; view.problem=null; stopped=false;
        UpdateRules.Offer want=offer;
        thread.execute(() -> {
            UpdateProblem problem=null;
            try { new UpdateDownload(dir,want,repo,new UpdateNet(),device(anyway)).run(); }
            catch (UpdateProblem e) { problem=e; }
            catch (RuntimeException e) { problem=new UpdateProblem(Why.WRITE,String.valueOf(e)); }
            UpdateProblem p=problem;
            post(() -> {
                found();
                if (p==null) { host.ready(); return; }
                android.util.Log.i(Title.TAG,"update download: "+p.getMessage());
                if (p.why==Why.METERED && !quiet) { askAnyway(); return; }
                if (p.why!=Why.STOPPED && !(p.why==Why.METERED && quiet)) view.problem=p.why.text;
            });
        });
    }
    private UpdateDownload.Device device(boolean anyway) {
        return new UpdateDownload.Device() {
            private long shown;
            @Override public long free() { return dir.getUsableSpace(); }
            @Override public void network() throws UpdateProblem { UpdateNet.network(activity,anyway); }
            @Override public void sleep(long ms) { try { Thread.sleep(ms); } catch (InterruptedException e) { stopped=true; } }
            @Override public boolean stopped() { return stopped; }
            @Override public void progress(long done,long total) {
                long now=android.os.SystemClock.uptimeMillis();
                if (done!=total && now-shown<500) return;
                shown=now;
                post(() -> { if (view.phase==Phase.RUNNING) { view.done=done; view.total=total; } });
            }
        };
    }
    private void askAnyway() {
        Dress.show(new AlertDialog.Builder(activity).setTitle("Download anyway?").setMessage(Why.METERED.text+"\n\n"+Math.max(1,(view.total-view.done)>>20)+" MB are left.")
            .setNegativeButton("Later",null).setPositiveButton("Download",(d,w) -> { download(false,true); host.changed(); }).create());
    }

    // ---------------------------------------------------------------- install

    /** Offers a downloaded update when no game runs; `then` goes on when the player does not want it now. False: nothing to
     *  offer. After "Later" it is not offered again for a day; the menu still has it. */
    boolean offer(Runnable then) {
        if (gone() || asking || view.phase!=Phase.READY || host.gameRunning()) return false;
        if (offer.version.equals(prefs.getString(LATER,"")) && !passed(prefs.getLong(LATER_AT,0),LATER_FOR)) return false;
        install(then);
        return true;
    }
    private boolean allowed() { return activity.getPackageManager().canRequestPackageInstalls(); }
    private void later() { if (offer!=null) prefs.edit().putString(LATER,offer.version).putLong(LATER_AT,System.currentTimeMillis()).apply(); }
    /** The last question before the game closes. */
    private void install(Runnable then) {
        if (offer==null || asking || view.phase!=Phase.READY && view.phase!=Phase.INSTALLING) return;
        asking=true;
        AlertDialog.Builder b=new AlertDialog.Builder(activity).setCancelable(false).setNegativeButton("Later",(d,w) -> { asking=false; later(); then.run(); });
        if (!allowed()) b.setTitle("Allow the update").setMessage("Version "+offer.version+" is ready. Android first wants your permission for this app to install it.\n\nAllow it on the next screen, "
                +"come back, and choose Install in the menu under App update.")
            .setPositiveButton("Open settings",(d,w) -> {
                asking=false;
                try { activity.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,Uri.parse("package:"+activity.getPackageName()))); }
                catch (RuntimeException e) { toast("Allow this app to install unknown apps in Android's settings."); }
            });
        else b.setTitle("Install version "+offer.version+"?").setMessage((host.gameRunning() ? "Save first: the game closes, and anything you have not saved is lost.\n\n" : "")
                +"Your saves are backed up, then Android asks once more. Saves and settings stay.")
            .setPositiveButton("Install",(d,w) -> { asking=false; if (host.gameRunning()) host.stopGame(this::backUp); else backUp(); });
        Dress.show(b.create());
    }
    private void backUp() {
        view.phase=Phase.INSTALLING; view.problem=null; host.changed();
        host.backUpSaves(problem -> {
            if (problem==null) { commit(); return; }
            Dress.show(new AlertDialog.Builder(activity).setTitle("Saves not backed up").setMessage(problem+"\n\nAn update leaves the saves in the app as they are. Install it without a new backup?")
                .setCancelable(false).setNegativeButton("Not now",(d,w) -> { found(); host.changed(); }).setPositiveButton("Install",(d,w) -> commit()).create());
        });
    }
    private void commit() {
        UpdateRules.Offer want=offer;
        if (want==null) return;
        thread.execute(() -> {
            UpdateProblem problem=null;
            try { File apk=UpdateDownload.verify(dir,want); same(apk,want); session(apk); }
            catch (UpdateProblem e) { problem=e; if (e.why==Why.OTHER_APP || e.why==Why.OTHER_KEY || e.why==Why.OLDER) UpdateDownload.clear(dir); }
            catch (IOException | RuntimeException e) { problem=new UpdateProblem(String.valueOf(e.getMessage()).contains("ENOSPC") ? Why.SPACE : Why.INSTALL,String.valueOf(e)); }
            UpdateProblem p=problem;
            if (p!=null) post(() -> { android.util.Log.w(Title.TAG,"update: "+p.getMessage()); found(); view.problem=p.why.text; toast(p.why.text); });
        });
    }
    /** The file is this app, newer, and signed with its key. Android checks the last two again. */
    @SuppressWarnings("deprecation")
    private void same(File apk,UpdateRules.Offer want) throws UpdateProblem {
        PackageManager pm=activity.getPackageManager();
        int flags=PackageManager.GET_SIGNING_CERTIFICATES|PackageManager.GET_SIGNATURES;
        PackageInfo it=pm.getPackageArchiveInfo(apk.getPath(),flags), me;
        try { me=pm.getPackageInfo(activity.getPackageName(),flags); } catch (PackageManager.NameNotFoundException e) { throw new UpdateProblem(Why.INSTALL,String.valueOf(e)); }
        if (it==null || !me.packageName.equals(it.packageName)) throw new UpdateProblem(Why.OTHER_APP,it==null ? "no package" : it.packageName);
        int[] v=UpdateRules.version(it.versionName,true);
        if (it.getLongVersionCode()<=me.getLongVersionCode() || v==null || UpdateRules.compare(v,UpdateRules.version(want.version,false))!=0)
            throw new UpdateProblem(Why.OLDER,it.versionName+" ("+it.getLongVersionCode()+")");
        Signature[] a=signers(it), b=signers(me);
        // Some Android versions do not say it of a file: then its installer alone decides.
        if (a!=null && b!=null && !new HashSet<>(Arrays.asList(a)).equals(new HashSet<>(Arrays.asList(b)))) throw new UpdateProblem(Why.OTHER_KEY,"");
    }
    @SuppressWarnings("deprecation")
    private static Signature[] signers(PackageInfo p) {
        Signature[] s=p.signingInfo!=null ? p.signingInfo.getApkContentsSigners() : p.signatures;
        return s==null || s.length==0 ? null : s;
    }
    private void session(File apk) throws IOException {
        PackageInstaller installer=activity.getPackageManager().getPackageInstaller();
        for (PackageInstaller.SessionInfo old:installer.getMySessions()) try { installer.abandonSession(old.getSessionId()); } catch (RuntimeException ignored) {}
        PackageInstaller.SessionParams params=new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(activity.getPackageName());
        params.setSize(apk.length());
        int id=installer.createSession(params);
        try (PackageInstaller.Session s=installer.openSession(id)) {
            try (InputStream in=new FileInputStream(apk); OutputStream out=s.openWrite("base.apk",0,apk.length())) {
                byte[] b=new byte[1<<16];
                for (int n; (n=in.read(b))>0;) out.write(b,0,n);
                s.fsync(out);
            }
            prefs.edit().putLong(REOPEN,System.currentTimeMillis()).commit();
            int flags=PendingIntent.FLAG_UPDATE_CURRENT|(Build.VERSION.SDK_INT>=31 ? PendingIntent.FLAG_MUTABLE : 0); // Android writes its answer into it
            s.commit(PendingIntent.getBroadcast(activity,id,new Intent(activity,UpdateReceiver.class),flags).getIntentSender());
        } catch (IOException | RuntimeException e) {
            try { installer.abandonSession(id); } catch (RuntimeException ignored) {}
            throw e;
        }
    }
    /** From UpdateReceiver: the install did not happen. `why` null: the player said no. */
    static void ended(Context c,Why why) {
        c.getSharedPreferences(PREFS,Context.MODE_PRIVATE).edit().remove(REOPEN).apply();
        Updates u=live;
        if (u!=null) u.post(() -> { u.found(); if (why==null) u.later(); else { u.view.problem=why.text; u.toast(why.text); } });
    }
}
