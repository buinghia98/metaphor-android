// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.text.InputFilter;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** The keyboard the game's text entry (the name) is answered with: keys of its own, so that a controller reaches every one as
 *  a finger does, and the phone's keyboard for other letters. It answers exactly once, however it is closed.
 *  Controller: d-pad or stick moves; the bottom button presses, the left one deletes, the top one is a space, L1 shifts, Start
 *  confirms, the right one cancels (the hint under the keys names them as the button legend does). */
final class MtKeyboard {
    interface Answer { void answer(boolean ok,String text); }
    private static final String[] ROWS={"1234567890","qwertyuiop","asdfghjkl-","zxcvbnm'.,"};
    private static final int TEXT=0xffe8ecf4, ACCENT=0xff7fb4ff, DIM=0xff8e93a0;

    private final Activity activity;
    private final Dialog dialog;
    private final EditText field;
    private final Answer answer;
    private final java.util.List<TextView> letters=new java.util.ArrayList<>();
    private TextView ok;
    private boolean shift, answered;

    MtKeyboard(Activity activity,MtIme.Request request,int legend,Answer answer) {
        this.activity=activity; this.answer=answer;
        dialog=new Dialog(activity,android.R.style.Theme_Material_Dialog);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        LinearLayout box=new LinearLayout(activity); box.setOrientation(LinearLayout.VERTICAL); box.setPadding(dp(14),dp(8),dp(14),dp(8));
        TextView title=text(request.title.isEmpty() ? "Enter text" : request.title,16,ACCENT);
        box.addView(title);
        field=new EditText(activity);
        field.setSingleLine(true); field.setTextColor(TEXT); field.setTextSize(20);
        field.setFilters(new InputFilter[]{new InputFilter.LengthFilter(request.max)});
        field.setText(request.initial); field.setSelection(field.getText().length());
        field.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        field.setShowSoftInputOnFocus(false);   // the keys below; the phone's keyboard on request
        field.setOnEditorActionListener((v,action,event) -> {
            if (action!=EditorInfo.IME_ACTION_DONE) return false;
            confirm(); return true;
        });
        box.addView(field,new LinearLayout.LayoutParams(-1,-2));
        for (String row:ROWS) {
            LinearLayout line=row(box);
            for (char c:row.toCharArray()) {
                TextView k=key(line,String.valueOf(c),1,null);
                k.setOnClickListener(v -> type(((TextView)v).getText()));
                letters.add(k);
            }
        }
        LinearLayout last=row(box);
        key(last,"Shift",1.3f,this::shift);
        key(last,"Space",2.2f,() -> type(" "));
        key(last,"Delete",1.3f,this::delete);
        key(last,"Phone keyboard",2.2f,this::phoneKeyboard);
        key(last,"Cancel",1.3f,this::cancel);
        ok=key(last,"OK",1.7f,this::confirm);
        // By position, in the button legend's names: Android's A is the pad's cross (the bottom one), B circle, X square, Y triangle.
        java.util.function.IntFunction<String> n=button -> ButtonNames.name(legend,button);
        box.addView(text("Controller: "+n.apply(ButtonNames.CROSS)+" press, "+n.apply(ButtonNames.SQUARE)+" delete, "
            +n.apply(ButtonNames.TRIANGLE)+" space, "+n.apply(ButtonNames.L1)+" shift, "+n.apply(ButtonNames.OPTIONS)+" OK, "
            +n.apply(ButtonNames.CIRCLE)+" cancel",11,DIM));
        ScrollView scroll=new ScrollView(activity); scroll.addView(box);
        dialog.setContentView(scroll);
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnKeyListener((d,code,event) -> controller(code,event));
        dialog.setOnDismissListener(d -> finish(false));
    }

    void show() {
        dialog.show();
        Window w=dialog.getWindow();
        w.setLayout(Math.min(activity.getResources().getDisplayMetrics().widthPixels,dp(640)),WindowManager.LayoutParams.WRAP_CONTENT);
        w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE | WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
        ok.setFocusableInTouchMode(false);
        ok.requestFocus();   // the text given can be taken with one press of A
    }
    /** The game stopped or the app is closing: the dialog goes, with "cancel" for whoever still waits. */
    void close() { if (dialog.isShowing()) dialog.dismiss(); else finish(false); }

    private void finish(boolean confirmed) {
        if (answered) return;
        answered=true;
        answer.answer(confirmed,confirmed ? field.getText().toString() : "");
    }
    private void confirm() {
        if (field.getText().toString().trim().isEmpty()) return;   // no empty name; Cancel stays
        finish(true); dialog.dismiss();
    }
    private void cancel() { finish(false); dialog.dismiss(); }
    private void type(CharSequence s) {
        int a=Math.max(0,field.getSelectionStart()), b=Math.max(0,field.getSelectionEnd());
        field.getText().replace(Math.min(a,b),Math.max(a,b),s);
    }
    private void delete() {
        int a=field.getSelectionStart(), b=field.getSelectionEnd();
        if (a!=b) field.getText().delete(Math.min(a,b),Math.max(a,b));
        else if (a>0) field.getText().delete(a-Character.charCount(Character.codePointBefore(field.getText(),a)),a);
    }
    private void shift() {
        shift=!shift;
        for (TextView k:letters) {
            String s=k.getText().toString();
            k.setText(shift ? s.toUpperCase(java.util.Locale.ROOT) : s.toLowerCase(java.util.Locale.ROOT));
        }
    }
    private void phoneKeyboard() {
        field.setShowSoftInputOnFocus(true);
        field.requestFocus();
        InputMethodManager m=(InputMethodManager)activity.getSystemService(Activity.INPUT_METHOD_SERVICE);
        field.post(() -> m.showSoftInput(field,InputMethodManager.SHOW_IMPLICIT));
    }

    /** The Thor's scan codes (304 A, 305 B, 307 X, 308 Y, 310 L1, 315 Start) and Android's names for other pads. */
    private boolean controller(int code,KeyEvent e) {
        int scan=e.getScanCode();
        boolean a=code==KeyEvent.KEYCODE_BUTTON_A || scan==304, b=code==KeyEvent.KEYCODE_BUTTON_B || scan==305,
            x=code==KeyEvent.KEYCODE_BUTTON_X || scan==307, y=code==KeyEvent.KEYCODE_BUTTON_Y || scan==308,
            l=code==KeyEvent.KEYCODE_BUTTON_L1 || scan==310, start=code==KeyEvent.KEYCODE_BUTTON_START || scan==315;
        if (!(a || b || x || y || l || start)) return false;   // d-pad, Back and typed keys are the system's
        if (e.getAction()!=KeyEvent.ACTION_UP) return true;    // taken whole, so no fallback key follows
        if (a) { View f=dialog.getCurrentFocus(); if (f!=null) f.performClick(); }
        else if (b) cancel();
        else if (x) delete();
        else if (y) type(" ");
        else if (l) shift();
        else confirm();
        return true;
    }

    private int dp(float n) { return Math.round(n*activity.getResources().getDisplayMetrics().density); }
    private TextView text(String s,int size,int color) {
        TextView t=new TextView(activity); t.setText(s); t.setTextSize(size); t.setTextColor(color); return t;
    }
    private LinearLayout row(LinearLayout box) {
        LinearLayout line=new LinearLayout(activity);
        box.addView(line,new LinearLayout.LayoutParams(-1,-2));
        return line;
    }
    private TextView key(LinearLayout line,String label,float weight,Runnable action) {
        TextView k=text(label,label.length()==1 ? 20 : 14,TEXT);
        k.setGravity(Gravity.CENTER); k.setMinimumHeight(dp(40)); k.setMinHeight(dp(40));
        k.setFocusable(true); k.setClickable(true);
        StateListDrawable states=new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed},face(0xff3d5a86,ACCENT));
        states.addState(new int[]{android.R.attr.state_focused},face(0xff31486b,ACCENT));
        states.addState(new int[]{},face(0xff262a35,0xff262a35));
        k.setBackground(states);
        if (action!=null) k.setOnClickListener(v -> action.run());
        LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,-2,weight); p.setMargins(dp(2),dp(2),dp(2),dp(2));
        line.addView(k,p);
        return k;
    }
    private GradientDrawable face(int fill,int edge) {
        GradientDrawable g=new GradientDrawable(); g.setColor(fill); g.setCornerRadius(dp(6)); g.setStroke(dp(2),edge); return g;
    }
}
