// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.List;

/** What a page of the app holds, apart from how it is drawn (MtLook): the side menu, a dialog or the start page. Plain
 *  data and what each row does. No Android classes (tests/mt/menu). */
final class MtPage {
    /** Forms: a sheet from the left over the game, a window in the middle for a message, the whole screen. */
    static final int SHEET=0, WINDOW=1, FULL=2;
    /** Kinds of rows. */
    static final int ENTRY=0, SWITCH=1, CHOICE=2, SLIDER=3, HEADING=4, TEXT=5, BAR=6, RADIO=7;
    /** Tones of a text. */
    static final int PLAIN=0, WARN=1, GOOD=2, MARKED=3;

    /** One of the values of a choice. */
    static final class Option {
        final String label, help;
        final boolean chosen, enabled;
        final Runnable pick;
        Option(String label,String help,boolean chosen,boolean enabled,Runnable pick) {
            this.label=label; this.help=help; this.chosen=chosen; this.enabled=enabled; this.pick=pick;
        }
    }
    interface Slide { void to(float fraction); void step(int direction); }

    static final class Row {
        int kind;
        String label="", value="", sub="", help="";
        boolean on, enabled=true;
        float at;                       // slider and progress, 0 to 1; below 0: not known
        int tone=PLAIN;
        Runnable act;
        Slide slide;
        List<Option> options;
        Row(int kind,String label) { this.kind=kind; this.label=label; }
    }

    int form=SHEET;
    boolean wide;                       // a sheet with settings, wider than the menu
    String title="", message="";
    String prefer="";                   // the label chosen when the page opens
    final List<Row> rows=new ArrayList<>(), actions=new ArrayList<>();

    Row add(int kind,String label) { Row r=new Row(kind,label); rows.add(r); return r; }
    Row action(String label,Runnable act) { Row r=new Row(ENTRY,label); r.act=act; actions.add(r); return r; }

    /** A line of the side menu: its name, the second line it always had, what it does. "On" and "Off" become a switch's
     *  mark, a short second line stands as the value, a long one is the help line's. */
    Row entry(String label,String detail,Runnable act) {
        boolean on="On".equals(detail), off="Off".equals(detail);
        Row r=add(on || off ? SWITCH : ENTRY,label);
        r.on=on; r.act=act;
        if (detail!=null && !on && !off) { if (detail.length()<=22) r.value=detail; else r.help=detail; }
        return r;
    }
}
