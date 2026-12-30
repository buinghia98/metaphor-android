package com.ducvd89.metaphor;

/** The names of the pad's buttons in the chosen legend (metaphor.ini button_legend; docs/mt/legend.md), by position: the same
 *  list as video_core/texture_cache/bb_button_legend.cpp, which draws them in the game. The pad's mapping does not change. */
final class ButtonNames {
    static final String KEY="button_legend";
    static final String[] VALUES={"playstation","xbox","nintendo"};
    static final String[] TITLES={"PlayStation","Xbox","Nintendo"};
    static final int CROSS=0, CIRCLE=1, SQUARE=2, TRIANGLE=3, L1=4, R1=5, L2=6, R2=7, L3=8, R3=9, OPTIONS=10, TOUCHPAD=11;
    private static final String[][] NAMES={
        {"Cross","Circle","Square","Triangle","L1","R1","L2","R2","L3","R3","Options","Touchpad"},
        {"A","B","X","Y","LB","RB","LT","RT","LS","RS","Menu","View"},
        {"B","A","Y","X","L","R","ZL","ZR","L","R","Plus","Minus"}};

    /** The style's index for a setting's value; anything unknown is PlayStation. */
    static int style(String value) {
        for (int i=1;i<VALUES.length;i++) if (VALUES[i].equals(value)) return i;
        return 0;
    }
    static String name(int style,int button) { return NAMES[style][button]; }
    /** "A B X Y at the bottom, right, left and top". */
    static String faces(int style) {
        return "bottom "+name(style,CROSS)+", right "+name(style,CIRCLE)+", left "+name(style,SQUARE)+", top "+name(style,TRIANGLE);
    }
}
