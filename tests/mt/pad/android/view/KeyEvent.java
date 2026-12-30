package android.view;
public class KeyEvent {
    public static final int ACTION_DOWN=0, ACTION_UP=1;
    public static final int KEYCODE_BUTTON_A=1;
    public static final int KEYCODE_BUTTON_B=2;
    public static final int KEYCODE_BUTTON_L1=3;
    public static final int KEYCODE_BUTTON_L2=4;
    public static final int KEYCODE_BUTTON_R1=5;
    public static final int KEYCODE_BUTTON_R2=6;
    public static final int KEYCODE_BUTTON_SELECT=7;
    public static final int KEYCODE_BUTTON_START=8;
    public static final int KEYCODE_BUTTON_THUMBL=9;
    public static final int KEYCODE_BUTTON_THUMBR=10;
    public static final int KEYCODE_BUTTON_X=11;
    public static final int KEYCODE_BUTTON_Y=12;
    public static final int KEYCODE_DPAD_DOWN=13;
    public static final int KEYCODE_DPAD_LEFT=14;
    public static final int KEYCODE_DPAD_RIGHT=15;
    public static final int KEYCODE_DPAD_UP=16;
    private final int action, code;
    public KeyEvent(int action,int code) { this.action=action; this.code=code; }
    public int getAction() { return action; }
    public int getKeyCode() { return code; }
    public int getScanCode() { return 0; }
    public int getRepeatCount() { return 0; }
}
