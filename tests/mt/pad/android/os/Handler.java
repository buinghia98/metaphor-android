package android.os;
/** Stand-in for the host test of PadBridge: delayed work runs when the test says so. */
public class Handler {
    public static Runnable pending;
    public Handler(Looper looper) {}
    public boolean postDelayed(Runnable r,long ms) { pending=r; return true; }
}
