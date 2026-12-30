package android.view;
public class MotionEvent {
    public static final int AXIS_BRAKE=0;
    public static final int AXIS_GAS=1;
    public static final int AXIS_HAT_X=2;
    public static final int AXIS_HAT_Y=3;
    public static final int AXIS_LTRIGGER=4;
    public static final int AXIS_RTRIGGER=5;
    public static final int AXIS_RZ=6;
    public static final int AXIS_X=7;
    public static final int AXIS_Y=8;
    public static final int AXIS_Z=9;
    public final float[] axis=new float[32];
    public float getAxisValue(int a) { return axis[a]; }
    public boolean isFromSource(int source) { return true; }
}
