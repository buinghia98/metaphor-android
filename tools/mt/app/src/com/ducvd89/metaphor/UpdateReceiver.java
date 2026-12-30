// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInstaller;

/** Android's installer answers here (from the owner's P3R port); not exported. After an update it opens the app again where
 *  Android allows that. */
public final class UpdateReceiver extends BroadcastReceiver {
    private static final long REOPEN_MS=15*60*1000;

    @Override @SuppressWarnings("deprecation")
    public void onReceive(Context c,Intent intent) {
        if (Intent.ACTION_MY_PACKAGE_REPLACED.equals(intent.getAction())) {
            SharedPreferences prefs=c.getSharedPreferences(Updates.PREFS,Context.MODE_PRIVATE);
            long at=prefs.getLong(Updates.REOPEN,0), since=System.currentTimeMillis()-at;
            prefs.edit().remove(Updates.REOPEN).apply();
            if (at>0 && since>=0 && since<REOPEN_MS) open(c,new Intent(c,MtActivity.class));
            return;
        }
        int status=intent.getIntExtra(PackageInstaller.EXTRA_STATUS,PackageInstaller.STATUS_FAILURE);
        if (status==PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent ask=intent.getParcelableExtra(Intent.EXTRA_INTENT);
            if (ask==null || !open(c,ask)) Updates.ended(c,UpdateProblem.Why.INSTALL);
        } else if (status!=PackageInstaller.STATUS_SUCCESS) {
            android.util.Log.w(Title.TAG,"update: status "+status+", "+intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE));
            Updates.ended(c,status==PackageInstaller.STATUS_FAILURE_ABORTED ? null : status==PackageInstaller.STATUS_FAILURE_STORAGE ? UpdateProblem.Why.SPACE
                : status==PackageInstaller.STATUS_FAILURE_CONFLICT ? UpdateProblem.Why.OTHER_KEY : UpdateProblem.Why.INSTALL);
        }
    }
    private static boolean open(Context c,Intent screen) {
        try { c.startActivity(screen.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); return true; }
        catch (RuntimeException e) { android.util.Log.w(Title.TAG,"update: "+e); return false; }
    }
}
