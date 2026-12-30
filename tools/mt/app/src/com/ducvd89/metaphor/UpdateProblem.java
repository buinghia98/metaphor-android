// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.IOException;

/** Why an update did not go on, in the player's words (from the owner's P3R port, update/problem.rs). */
final class UpdateProblem extends IOException {
    enum Why {
        OFFLINE("There is no internet connection. A download goes on where it stopped."),
        SLOW("GitHub did not answer in time. A download goes on where it stopped."),
        SECURE("There is no secure connection. The Wi-Fi may want a sign-in, or the date of this device is wrong."),
        HOST("This network sent the download somewhere else. Nothing was taken from there."),
        BUSY("GitHub limits requests from this network. Try again later."),
        SERVER("GitHub has a problem. Try again in a few minutes."),
        SOURCE("The update source cannot be found on GitHub."),
        GONE("This version is not there any more. Check again."),
        LIST("GitHub's answer could not be read."),
        METERED("This network may cost money. Connect to Wi-Fi, or download anyway."),
        SPACE("There is not enough free space for the update."),
        WRITE("The download could not be saved."),
        MISMATCH("The download is damaged, so it was deleted and not installed."),
        CHECKSUM("The new version lists no checksum, so it cannot be checked and is not installed."),
        NO_APP("The new version has no app file for this game yet. Check again later."),
        BIG("The new version's file is too large to be this app."),
        STOPPED("The download was stopped. What is there is kept."),
        OTHER_APP("The file is another app, so it was not installed."),
        OTHER_KEY("The file is not signed with this app's key, so it was not installed. Your app and saves are as they were."),
        OLDER("The file is not newer than this app, so it was not installed."),
        INSTALL("Android did not install it. Try again, or restart the device first.");
        final String text;
        Why(String text) { this.text=text; }
    }
    final Why why;
    /** `detail` is for the log. */
    UpdateProblem(Why why,String detail) { super(why+": "+detail); this.why=why; }
}
