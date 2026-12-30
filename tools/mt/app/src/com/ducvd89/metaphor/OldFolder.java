// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;

/** Up to 0.7 the runtime's folder and its settings file had another name. Saves, native code and settings move along by a
 *  rename, so nothing is copied and nothing is lost when it fails: the next start tries again. No Android classes (tests/mt/app). */
final class OldFolder {
    private OldFolder() {}
    static final String OLD="bbport", NOW="metaphor";
    /** True when the old folder was there and is moved now. */
    static boolean move(File files) {
        File old=new File(files,OLD), now=new File(files,NOW);
        if (!old.isDirectory() || now.exists() || !old.renameTo(now)) return false;
        File ini=new File(now,OLD+".ini");
        if (ini.isFile()) ini.renameTo(new File(now,NOW+".ini"));
        new File(now,OLD+".default.ini").delete();   // the runtime brings its own
        File home=new File(files,"home/"+OLD);
        if (home.isDirectory()) home.renameTo(new File(files,"home/"+NOW));
        return true;
    }
}
