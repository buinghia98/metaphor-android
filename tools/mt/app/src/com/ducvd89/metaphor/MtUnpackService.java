// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.PowerManager;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CancellationException;

/** Unpacks the player's PKGs (MtPkg) as a foreground service: it takes long, and the app may be left meanwhile. Stopping
 *  keeps what was unpacked; starting the same PKGs into the same folder goes on from there. */
public final class MtUnpackService extends Service {
    private static final String CHANNEL="mt_unpack", CANCEL="com.ducvd89.metaphor.UNPACK_CANCEL";
    static volatile boolean running, finished;
    static volatile String text="", error;
    static volatile long done, total;
    static volatile File dest;
    private static volatile boolean cancel;

    static void start(Context c,List<File> pkgs,File destination) {
        if (running) return;
        running=true; finished=false; error=null; cancel=false; done=total=0; text="Checking the PKGs"; dest=destination;
        String[] paths=new String[pkgs.size()];
        for (int i=0;i<paths.length;++i) paths[i]=pkgs.get(i).getPath();
        c.startForegroundService(new Intent(c,MtUnpackService.class).putExtra("pkgs",paths).putExtra("dest",destination.getPath()));
    }
    static void cancel() { cancel=true; }

    @Override public IBinder onBind(Intent i) { return null; }

    private Notification notification() {
        PendingIntent open=PendingIntent.getActivity(this,0,new Intent().setClassName(this,Title.ACTIVITY),PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop=PendingIntent.getService(this,1,new Intent(this,MtUnpackService.class).setAction(CANCEL),PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this,CHANNEL).setContentTitle("Unpacking PKGs").setContentText(text)
            .setSmallIcon(getResources().getIdentifier("ic_download","drawable",getPackageName()))
            .setProgress(1000,total>0 ? (int)(done*1000/total) : 0,total<=0).setOnlyAlertOnce(true).setContentIntent(open)
            .addAction(new Notification.Action.Builder(null,"Stop",stop).build()).build();
    }

    @Override public int onStartCommand(Intent intent,int flags,int startId) {
        if (intent==null || CANCEL.equals(intent.getAction())) { cancel=true; if (!running) stopSelf(); return START_NOT_STICKY; }
        NotificationManager nm=(NotificationManager)getSystemService(NOTIFICATION_SERVICE);
        nm.createNotificationChannel(new NotificationChannel(CHANNEL,"Unpacking PKGs",NotificationManager.IMPORTANCE_LOW));
        startForeground(31,notification());
        String[] paths=intent.getStringArrayExtra("pkgs");
        File destination=new File(intent.getStringExtra("dest"));
        PowerManager.WakeLock wake=((PowerManager)getSystemService(POWER_SERVICE)).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,Title.TAG+":unpack");
        wake.acquire(6*60*60*1000L);
        new Thread(() -> {
            try {
                File files=getFilesDir(), user=new File(files,"metaphor/user");
                RuntimeInstaller.ensure(this,files,m -> {});
                File tool=new File(files,"metaphor/bionic/bin/ps4-pkg-tool");
                List<File> list=new ArrayList<>();
                for (String p:paths) list.add(new File(p));
                long[] last={0};
                for (MtPkg.Pkg pkg:MtPkg.plan(list))
                    MtPkg.unpack(tool,pkg,MtPkg.target(pkg,destination,user),(d,t,label) -> {
                        done=d; total=t; text=label;
                        long now=System.currentTimeMillis();
                        if (now-last[0]>1000) { last[0]=now; nm.notify(31,notification()); }
                    },() -> cancel);
                finished=true; text="Unpacked";
            } catch (CancellationException e) { error="Stopped. Start it again to go on where it was."; }
            catch (MtPkg.Problem e) { error=e.getMessage(); }
            catch (Exception e) { error="Unpacking failed: "+e.getMessage(); }
            finally {
                running=false;
                if (wake.isHeld()) wake.release();
                stopForeground(true); stopSelf();
            }
        },"unpack").start();
        return START_NOT_STICKY;
    }
}
