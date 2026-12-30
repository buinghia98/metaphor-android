// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.util.Log;

/** The quiet notification while a game runs: a foreground service, so that Android keeps the app (and with it the game's
 *  process, which it ends together with the app) when the player is elsewhere. No wake lock: a paused game lets the
 *  device sleep. Main thread only. */
public final class MtHoldService extends Service {
    private static final String CHANNEL="metaphor_game";
    private static final int NOTE=41;
    static final String PAUSE="com.ducvd89.metaphor.PAUSE", GO_ON="com.ducvd89.metaphor.GO_ON";
    private static final HoldState state=new HoldState();

    interface Game { void pause(); void swipedAway(); }
    /** The screen the game is on. */
    static Game game;

    static void show(Context c,boolean running,boolean paused) {
        c=c.getApplicationContext();
        switch (state.want(running,paused)) {
            case HoldState.START:
                try { c.startForegroundService(new Intent(c,MtHoldService.class)); }
                catch (RuntimeException e) { state.refused(); Log.w(Title.TAG,"notification: "+e); }
                break;
            case HoldState.STOP: c.stopService(new Intent(c,MtHoldService.class)); break;
            case HoldState.TELL: c.getSystemService(NotificationManager.class).notify(NOTE,note(c)); break;
            default:
        }
    }

    /** Low is the least a foreground service may have (below it Android adds a louder notification of its own): no sound,
     *  nothing pops up. */
    private static Notification note(Context c) {
        c.getSystemService(NotificationManager.class).createNotificationChannel(quiet());
        // The app as its icon opens it: the screen that is there comes to the front, no second one.
        Intent open=new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClassName(c,Title.ACTIVITY)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        boolean paused=state.paused();
        PendingIntent act=paused
            ? PendingIntent.getActivity(c,1,new Intent(open).putExtra(GO_ON,true),PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)
            : PendingIntent.getService(c,2,new Intent(c,MtHoldService.class).setAction(PAUSE),PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(c,CHANNEL).setSmallIcon(c.getResources().getIdentifier("ic_game","drawable",c.getPackageName()))
            .setContentTitle(Title.FULL).setContentText(paused ? "Paused" : "Playing").setOngoing(true).setOnlyAlertOnce(true).setShowWhen(false)
            .setCategory(Notification.CATEGORY_SERVICE).setContentIntent(PendingIntent.getActivity(c,0,open,PendingIntent.FLAG_IMMUTABLE))
            .addAction(new Notification.Action.Builder(null,paused ? "Continue" : "Pause",act).build()).build();
    }
    private static NotificationChannel quiet() {
        NotificationChannel n=new NotificationChannel(CHANNEL,"Game running",NotificationManager.IMPORTANCE_LOW);
        n.setShowBadge(false); n.setSound(null,null); n.enableVibration(false);
        return n;
    }

    @Override public int onStartCommand(Intent intent,int flags,int startId) {
        if (intent!=null && PAUSE.equals(intent.getAction())) {
            if (game!=null) game.pause(); else stopSelf();
            return START_NOT_STICKY;
        }
        try { startForeground(NOTE,note(this)); }
        catch (RuntimeException e) { Log.w(Title.TAG,"notification: "+e); stopSelf(); return START_NOT_STICKY; }
        if (!state.shown()) stopSelf();
        return START_NOT_STICKY;
    }
    /** The player swiped the app away: the game ends as with Quit. A chooser that had a task of its own is not the game. */
    @Override public void onTaskRemoved(Intent root) {
        ComponentName screen=root==null ? null : root.getComponent();
        if (screen!=null && !Title.ACTIVITY.equals(screen.getClassName())) return;
        if (game!=null) game.swipedAway(); else show(this,false,false);
    }
    @Override public void onDestroy() { state.gone(); stopForeground(true); super.onDestroy(); }
    @Override public IBinder onBind(Intent i) { return null; }
}
