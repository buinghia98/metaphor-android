package com.ducvd89.metaphor;
import android.view.KeyEvent;
import android.view.MotionEvent;
import java.io.File;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.Collections;
import java.util.Set;

/** The app's side of the press latch: taps that the game never looks at are counted in the pad file. Leaves "start" and
 *  "taps" for tests/test_pad_latch.c. */
public final class PadBridgeTest {
    private static void check(boolean ok,String what) { if (!ok) { System.out.println("FAIL: "+what); System.exit(1); } }
    private static void key(PadBridge pad,int code) {
        pad.key(new KeyEvent(KeyEvent.ACTION_DOWN,code));
        pad.key(new KeyEvent(KeyEvent.ACTION_UP,code));
    }
    private static void touch(PadBridge pad,Set<String> buttons,int r2) { pad.virtual(buttons,128,128,128,128,false,false,0,r2); }

    public static void main(String[] args) throws Exception {
        File folder=new File(args[0]), state=new File(folder,"state");
        PadBridge pad=new PadBridge(state);
        Files.copy(state.toPath(),new File(folder,"start").toPath(),StandardCopyOption.REPLACE_EXISTING);
        key(pad,KeyEvent.KEYCODE_BUTTON_A);
        key(pad,KeyEvent.KEYCODE_BUTTON_A);
        // The d-pad of the Thor is a hat: a tap shorter than the 8 ms the sticks wait for.
        MotionEvent motion=new MotionEvent();
        motion.axis[MotionEvent.AXIS_HAT_Y]=-1; pad.motion(motion);
        motion.axis[MotionEvent.AXIS_HAT_Y]=0; pad.motion(motion);
        // An analog trigger: half way and back; and the touch overlay's button.
        motion.axis[MotionEvent.AXIS_RTRIGGER]=0.5f; pad.motion(motion);
        motion.axis[MotionEvent.AXIS_RTRIGGER]=0; pad.motion(motion);
        touch(pad,Collections.singleton("square"),0); touch(pad,Collections.<String>emptySet(),0);
        String text=new String(Files.readAllBytes(state.toPath()),"US-ASCII");
        for (String want:new String[]{"presses.cross=2","presses.up=1","presses.r2=1","presses.square=1"})
            check((" "+text.trim()+" ").contains(" "+want+" "),want+" in "+text);
        check(text.startsWith("lx=128"),"nothing is held: "+text);
        // Held: one press however often the state is written.
        pad.key(new KeyEvent(KeyEvent.ACTION_DOWN,KeyEvent.KEYCODE_BUTTON_B));
        pad.key(new KeyEvent(KeyEvent.ACTION_DOWN,KeyEvent.KEYCODE_BUTTON_B));
        motion.axis[MotionEvent.AXIS_X]=1; pad.motion(motion);
        if (android.os.Handler.pending!=null) android.os.Handler.pending.run();
        check(new String(Files.readAllBytes(state.toPath()),"US-ASCII").contains("presses.circle=1"),"held once");
        // Paused: a trigger pulled meanwhile is not seen, nor when the game goes on with it still down; the next pull is.
        pad.key(new KeyEvent(KeyEvent.ACTION_UP,KeyEvent.KEYCODE_BUTTON_B));
        motion.axis[MotionEvent.AXIS_X]=0; pad.motion(motion); pad.reset();
        String before=new String(Files.readAllBytes(state.toPath()),"US-ASCII");
        motion.axis[MotionEvent.AXIS_RTRIGGER]=1; motion.axis[MotionEvent.AXIS_HAT_X]=1; pad.heldBack(motion);
        check(before.equals(new String(Files.readAllBytes(state.toPath()),"US-ASCII")),"nothing written while paused");
        pad.reset(); pad.motion(motion);
        check(before.equals(new String(Files.readAllBytes(state.toPath()),"US-ASCII")),"still down when the game goes on: kept out");
        motion.axis[MotionEvent.AXIS_RTRIGGER]=0; motion.axis[MotionEvent.AXIS_HAT_X]=0; pad.motion(motion);
        motion.axis[MotionEvent.AXIS_RTRIGGER]=1; pad.motion(motion);
        check(new String(Files.readAllBytes(state.toPath()),"US-ASCII").contains("presses.r2=2"),"the next pull counts");
        // What the C side reads: the file as it was before circle.
        Files.write(new File(folder,"taps").toPath(),text.getBytes("US-ASCII"));
        System.out.println("PASS: PadBridge counts presses");
    }
}
