// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ProgressBar;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;

/** Dialogs in the app's look. A dialog is built and shown as its page made it; its own views stay alive but unseen, and
 *  an MtSheetView laid over its window shows what they hold, read again and again, and works them: a tap on a row is a
 *  click on the widget. So the shared pages (Graphics, Bloodframe, Remap buttons, Rebuild) keep their logic, texts and
 *  listeners, and Bloodborne's app keeps its look (Dress). */
final class MtDress implements Dress.Look {
    private final Activity activity;
    MtDress(Activity activity) { this.activity=activity; }

    @Override public void show(AlertDialog d) {
        d.show();
        Window w=d.getWindow();
        if (w==null) return;
        ViewGroup content=w.findViewById(android.R.id.content);
        if (content==null) return;                       // Android's own look then
        for (int i=0;i<content.getChildCount();++i) {
            View own=content.getChildAt(i);
            own.setAlpha(0);
            if (own instanceof ViewGroup) ((ViewGroup)own).setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        }
        final MtSheetView sheet=new MtSheetView(d.getContext(),() -> page(d),() -> outside(d),200);
        sheet.outsideBack=d::onBackPressed;
        w.addContentView(sheet,new ViewGroup.LayoutParams(-1,-1));
        w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        w.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        w.setLayout(-1,-1);
        w.setWindowAnimations(0);
        if (Build.VERSION.SDK_INT>=28) {
            WindowManager.LayoutParams a=w.getAttributes();
            a.layoutInDisplayCutoutMode=WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            w.setAttributes(a);
        }
        View decor=w.getDecorView();
        decor.setPadding(0,0,0,0);
        decor.setSystemUiVisibility(activity.getWindow().getDecorView().getSystemUiVisibility());
        sheet.requestFocus();
    }
    /** As a finger outside the dialog was: it closes only where the dialog allowed that. */
    private static void outside(AlertDialog d) {
        MotionEvent e=MotionEvent.obtain(0,0,MotionEvent.ACTION_OUTSIDE,0,0,0);
        d.onTouchEvent(e);
        e.recycle();
    }

    // ---------------------------------------------------------------- what the dialog holds, as a page

    static MtPage page(AlertDialog d) {
        MtPage p=new MtPage();
        Window w=d.getWindow();
        int id=d.getContext().getResources().getIdentifier("alertTitle","id","android");
        TextView title=id==0 ? null : (TextView)w.findViewById(id);
        if (title!=null) p.title=title.getText().toString();
        TextView message=w.findViewById(android.R.id.message);
        String words=message==null ? "" : message.getText().toString();
        ListView list=d.getListView();
        ViewGroup custom=w.findViewById(android.R.id.custom);
        View own=custom==null || custom.getChildCount()==0 ? null : custom.getChildAt(0);
        if (own==null && list==null) { p.form=MtPage.WINDOW; p.message=words; }
        else {
            p.wide=true;
            if (!words.isEmpty()) p.add(MtPage.TEXT,words);
            if (own!=null) mirror(own,p);
            if (list!=null) items(list,p);
        }
        int[] which={AlertDialog.BUTTON_NEGATIVE,AlertDialog.BUTTON_NEUTRAL,AlertDialog.BUTTON_POSITIVE};
        for (int b:which) {
            final Button button=d.getButton(b);
            if (button==null || button.getVisibility()!=View.VISIBLE || button.getText().length()==0) continue;
            MtPage.Row r=p.action(button.getText().toString(),button::performClick);
            r.enabled=button.isEnabled();
        }
        return p;
    }
    /** The entries of a list dialog; one of them marked where the dialog has a choice. */
    private static void items(ListView list,MtPage p) {
        int count=list.getAdapter()==null ? 0 : list.getAdapter().getCount();
        boolean single=list.getChoiceMode()==ListView.CHOICE_MODE_SINGLE;
        for (int i=0;i<count;++i) {
            final int at=i;
            MtPage.Row r=p.add(single ? MtPage.RADIO : MtPage.ENTRY,String.valueOf(list.getAdapter().getItem(i)));
            r.on=single && list.getCheckedItemPosition()==i;
            if (r.on) p.prefer=r.label;
            r.act=() -> list.performItemClick(null,at,at);
        }
    }

    /** A page of widgets as rows: a heading over a group of radio buttons names one row with the group's values, a faded
     *  note under a control is its help line, a text before a slider its name. Hidden views are left out. */
    static void mirror(View root,MtPage p) {
        List<MtPage.Row> raw=new ArrayList<>();
        List<Boolean> note=new ArrayList<>();
        walk(root,raw,note);
        MtPage.Row control=null;
        for (int i=0;i<raw.size();++i) {
            MtPage.Row r=raw.get(i);
            MtPage.Row next=i+1<raw.size() ? raw.get(i+1) : null;
            if (r.kind==MtPage.HEADING && next!=null && next.kind==MtPage.CHOICE) {
                next.label=r.label; continue;
            }
            if (r.kind==MtPage.TEXT && next!=null && next.kind==MtPage.SLIDER && !note.get(i)) {
                int colon=r.label.indexOf(": "), paren=r.label.indexOf(" (");
                next.label=colon<0 ? r.label : r.label.substring(0,colon);
                next.value=colon<0 ? "" : r.label.substring(colon+2,paren>colon ? paren : r.label.length());
                if (paren>colon && colon>=0) next.help=r.label.substring(paren+2,r.label.length()-(r.label.endsWith(")") ? 1 : 0));
                continue;
            }
            if (r.kind==MtPage.TEXT && note.get(i) && control!=null && r.label.length()<=330) {
                control.help=control.help.isEmpty() ? r.label : control.help+" "+r.label;
                continue;
            }
            if (r.kind==MtPage.CHOICE && r.label.isEmpty()) r.label="Choose";
            control=r.kind==MtPage.SWITCH || r.kind==MtPage.CHOICE || r.kind==MtPage.SLIDER || r.kind==MtPage.RADIO ? r : null;
            p.rows.add(r);
        }
    }

    private static void walk(View v,List<MtPage.Row> out,List<Boolean> note) {
        if (v.getVisibility()!=View.VISIBLE) return;
        if (v instanceof RadioGroup) add(out,note,group((RadioGroup)v),false);
        else if (v instanceof RadioButton) {
            RadioButton b=(RadioButton)v;
            MtPage.Row r=new MtPage.Row(MtPage.RADIO,b.getText().toString());
            r.on=b.isChecked(); r.enabled=b.isEnabled(); r.act=b::performClick;
            add(out,note,r,false);
        } else if (v instanceof CompoundButton) {
            CompoundButton b=(CompoundButton)v;
            MtPage.Row r=new MtPage.Row(MtPage.SWITCH,b.getText().toString());
            r.on=b.isChecked(); r.enabled=b.isEnabled(); r.act=b::performClick;
            add(out,note,r,false);
        } else if (v instanceof SeekBar) add(out,note,slider((SeekBar)v),false);
        else if (v instanceof ProgressBar) {
            ProgressBar b=(ProgressBar)v;
            MtPage.Row r=new MtPage.Row(MtPage.BAR,"");
            r.at=b.isIndeterminate() || b.getMax()<=0 ? -1 : b.getProgress()/(float)b.getMax();
            add(out,note,r,false);
        } else if (v instanceof Button) {
            MtPage.Row r=new MtPage.Row(MtPage.ENTRY,((Button)v).getText().toString());
            r.enabled=v.isEnabled(); r.act=v::performClick;
            add(out,note,r,false);
        } else if (v instanceof TextView) {
            TextView t=(TextView)v;
            String s=t.getText().toString();
            if (s.isEmpty()) return;
            if (t.hasOnClickListeners()) {          // a line of Remap buttons
                int arrow=s.indexOf("  \u2192  ");
                MtPage.Row r=new MtPage.Row(MtPage.ENTRY,arrow<0 ? s : s.substring(0,arrow));
                if (arrow>=0) {
                    r.value=s.substring(arrow+5);
                    if (!r.value.equals(r.label)) r.tone=MtPage.MARKED;
                }
                r.enabled=t.isEnabled(); r.act=t::performClick;
                add(out,note,r,false);
                return;
            }
            boolean heading=t.getTypeface()!=null && t.getTypeface().isBold() && s.length()<=48;
            MtPage.Row r=new MtPage.Row(heading ? MtPage.HEADING : MtPage.TEXT,s);
            r.tone=tone(t.getCurrentTextColor());
            add(out,note,r,t.getAlpha()<1);
        } else if (v instanceof ViewGroup) {
            ViewGroup g=(ViewGroup)v;
            // A choice of Rebuild: a box with a title and a line under it.
            if (g instanceof LinearLayout && !(g instanceof ScrollView) && (g.hasOnClickListeners() || !g.isEnabled())
                    && g.getChildCount()>0 && g.getChildAt(0) instanceof TextView) {
                MtPage.Row r=new MtPage.Row(MtPage.ENTRY,((TextView)g.getChildAt(0)).getText().toString());
                if (g.getChildCount()>1 && g.getChildAt(1) instanceof TextView) {
                    TextView sub=(TextView)g.getChildAt(1);
                    r.sub=sub.getText().toString(); r.tone=tone(sub.getCurrentTextColor());
                }
                r.enabled=g.isEnabled(); r.act=g.hasOnClickListeners() ? (Runnable)g::performClick : null;
                add(out,note,r,false);
                return;
            }
            for (int i=0;i<g.getChildCount();++i) walk(g.getChildAt(i),out,note);
        }
    }
    private static void add(List<MtPage.Row> out,List<Boolean> note,MtPage.Row r,boolean isNote) { out.add(r); note.add(isNote); }
    /** The warning and the success colours of the pages. */
    private static int tone(int color) {
        return (color&0xffffff)==0xe5a04b ? MtPage.WARN : (color&0xffffff)==0x8fbf7f ? MtPage.GOOD : MtPage.PLAIN;
    }
    private static MtPage.Row group(RadioGroup g) {
        MtPage.Row r=new MtPage.Row(MtPage.CHOICE,"");
        r.options=new ArrayList<>();
        r.enabled=false;
        for (int i=0;i<g.getChildCount();++i) {
            if (!(g.getChildAt(i) instanceof RadioButton)) continue;
            RadioButton b=(RadioButton)g.getChildAt(i);
            String all=b.getText().toString();
            int line=all.indexOf('\n');
            String label=line<0 ? all : all.substring(0,line), help=line<0 ? "" : all.substring(line+1);
            r.options.add(new MtPage.Option(label,help,b.isChecked(),b.isEnabled(),b::performClick));
            if (b.isChecked()) { r.value=label; r.help=help; }
            r.enabled|=b.isEnabled();
        }
        return r;
    }
    private static MtPage.Row slider(SeekBar s) {
        MtPage.Row r=new MtPage.Row(MtPage.SLIDER,"");
        r.at=s.getMax()<=0 ? 0 : s.getProgress()/(float)s.getMax();
        r.enabled=s.isEnabled();
        r.slide=new MtPage.Slide() {
            @Override public void to(float fraction) { s.setProgress(Math.round(fraction*s.getMax())); }
            @Override public void step(int direction) { s.setProgress(s.getProgress()+direction*Math.max(1,s.getMax()/20)); }
        };
        return r;
    }
}
