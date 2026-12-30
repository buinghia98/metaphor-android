package com.ducvd89.metaphor;

import android.app.AlertDialog;

/** How the dialogs of the shared pages look. With no look set (Bloodborne) each is Android's own, shown as before; the
 *  Metaphor app sets one that draws the same dialog in its game's manner (MtDress). The dialog itself, its views, buttons
 *  and listeners stay what the page made them. */
final class Dress {
    interface Look { void show(AlertDialog dialog); }
    static Look look;
    private Dress() {}
    static void show(AlertDialog dialog) { if (look==null) dialog.show(); else look.show(dialog); }
}
