// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.util.Arrays;
import java.util.Collection;

/** For a test build that stands beside the other app (UpdateSource.BESIDE): it never writes, renames or deletes in a folder that
 *  holds backups or saves of that app. Its own files have names of their own (backups "Metaphor-Test-saves-...", the save folder's
 *  "savedata-test"), so whatever has the other app's names is not its own, whoever wrote it. No Android classes (tests/mt/saves). */
final class SaveGuard {
    private SaveGuard() {}
    private static final String SAVES="savedata";   // SaveFolder.TOP
    static final String THEIRS=Title.NAME+"-saves-", OURS=Title.NAME+"-Test-saves-", FOLDER=SAVES+"-test";
    static final String WHY="This folder holds saves or backups of the other Metaphor app. The test app does not write there. Choose another folder, best a new, empty one.";

    /** In the folder itself: a backup or a part of one, a save folder, or the saves themselves (by user and by title). */
    static boolean theirs(Collection<String> names) {
        for (String n:names) if (kept(n) || n.matches("[0-9]+") || n.startsWith(Title.TITLES[0])) return true;
        return false;
    }
    private static boolean kept(String name) {
        return name.regionMatches(true,0,THEIRS,0,THEIRS.length()) || name.equalsIgnoreCase(SAVES);
    }
    static void check(Collection<String> names) throws SaveArchive.Bad { if (theirs(names)) throw new SaveArchive.Bad(WHY); }

    /** Before anything is written into a picked folder: it, or one it lies in, is the other app's. A folder that cannot be read by
     *  its path says nothing here (its names are asked for through Android's documents). */
    static boolean theirs(File dir) {
        File at;
        try { at=dir.getCanonicalFile(); } catch (java.io.IOException e) { at=dir.getAbsoluteFile(); }
        String[] in=at.list();
        if (in!=null && theirs(Arrays.asList(in))) return true;
        for (;at!=null;at=at.getParentFile()) {
            if (named(at.getName())) return true;
            String[] names=at.list();
            if (names!=null) for (String n:names) if (kept(n)) return true;
        }
        return false;
    }
    /** The same by a document's path ("primary:Metaphor/Metaphor saves/x"). */
    static boolean theirs(String documentPath) {
        for (String part:documentPath.split("[/:]")) if (named(part)) return true;
        return false;
    }
    private static boolean named(String folder) { return folder.equalsIgnoreCase(Title.NAME+" saves") || folder.equalsIgnoreCase(SAVES); }
}
