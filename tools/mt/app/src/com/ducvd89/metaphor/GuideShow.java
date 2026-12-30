// SPDX-License-Identifier: GPL-3.0-or-later
// Which picture follows which: the behaviour of p3r-android's second screen (crates/p3r-app/src/second.rs, guide/Board.java,
// DayTurn.java, BattleCover.java; the owner's own P3R port, GPL-3.0). Where this differs: docs/mt/guide.md.
package com.ducvd89.metaphor;

import java.util.Arrays;

/** What the second screen shows and when, without drawing anything and without Android's classes: the card before the
 *  game, the day's page, the day turning over, a fight's cover and its page. GuideScreen gives it what is known about the
 *  game (`look`), GuideStage draws what it says. Every time is in milliseconds of the same clock. */
final class GuideShow {
    static final int STARTING=0, TITLE=1, GAME=2;
    /** The pages. */
    static final int CARD=0, DAY=1, FIGHT=2;
    /** What moves: at most one of these, over the page that stands when it is over. */
    static final int NONE=0, CARD_GOES=1, CARD_COMES=2, TURN=3, COVER=4, COVER_OPENS=5, COVER_GOES=6, FIGHT_COMES=7, FIGHT_GOES=8,
        LEAF_ON=9, LEAF_BACK=10;
    static final String[] NAMES={"none","the card goes","the card comes","the day turns","a fight's cover","the cover opens","the cover goes",
        "the enemies come","the enemies go","a page on","a page back"};
    private static final long[] MILLIS={0,560,360,0,0,420,260,380,520,300,300};

    /** The cover is in after this; without enemies it goes after nine seconds. */
    static final long COVER_IN=500, COVER_MOST=9000;
    /** The enemies' page stays this long when they cannot be read for a moment: with no fight, and with one. */
    static final long GRACE=400, LINGER=2500;
    /** A date that moves this soon after the first one is a save being loaded, not a day that passes. */
    static final long SETTLE=3000;
    /** Without the runtime's file this long after the first picture the guide comes by itself, to be turned by hand. */
    static final long ALONE=20000;
    /** The day turning over: the ink comes in, the first day turns, one more every STEP, the last one stands, the page opens. */
    static final long TURN_IN=340, TURN_FIRST=TURN_IN+80, STEP=400, FLIP=300, TURN_HOLD=430, TURN_OUT=420;
    static final int MOST_DAYS=7;

    int part=-1, page=CARD, move=NONE;
    long moveAt;
    /** The days that turn over, the first and the last one too; month*100+day. */
    int[] days={};
    /** What the cover or the card came over: it goes on below until that is in. */
    int belowPage, belowMove; long belowAt;
    long coverAt;
    /** Counts what began, and which turn of the days it is. */
    int serial, turnSerial;
    /** Android's animations are off: the pages change at once, no day turns, the cover stands still. */
    boolean still;
    /** Told of each thing that happens, for the log. */
    java.util.function.Consumer<String> log=s -> {};

    private int fight=-1, live=-1, turnFrom=-1;
    private long datedAt, foesAt, framedAt=-1;

    /** The window opens, at the start or again: what runs already is taken as it is. */
    void opened() { part=-1; move=NONE; belowMove=NONE; fight=-1; live=-1; turnFrom=-1; page=CARD; }

    // ---------------------------------------------------------------- the game's calendar: 12 months of 30 days, the last has 35

    /** Days since the first of the sixth month, 0 to 364; -1 for no day of the calendar. */
    static int total(int date) {
        int m=date/100, d=date%100;
        if (date<0 || m<1 || m>12 || d<1 || d>(m==12 ? 35 : 30)) return -1;
        return Math.floorMod(30*(m-1)+d-1-150,365);
    }
    static int date(int total) {
        int year=Math.floorMod(total+150,365), m=Math.min(11,year/30);
        return (m+1)*100+year-30*m+1;
    }
    /** 0 to 4, a place in the game's list of weekdays; -1 for no day. */
    static int weekday(int date) { int t=total(date); return t<0 ? -1 : t%5; }
    /** Every day from one to the other, up to a week later; for any other two only the second, for none nothing. */
    static int[] days(int from,int to) {
        int a=total(from), b=total(to);
        if (a<0 || b<0 || from==to) return new int[0];
        int n=Math.floorMod(b-a,365);
        if (n>MOST_DAYS) return new int[]{to};
        int[] out=new int[n+1];
        for (int i=0;i<=n;++i) out[i]=date(a+i);
        return out;
    }

    // ---------------------------------------------------------------- the times

    /** When the turn to day i (from 1) begins, after the start of the move. */
    static long flipAt(int i) { return TURN_FIRST+(i-1)*STEP; }
    /** When the page begins to open. */
    static long outAt(int days) { return days<2 ? TURN_FIRST+150+TURN_HOLD : flipAt(days-1)+FLIP+TURN_HOLD; }
    long millis() { return still && move!=COVER ? 0 : move==TURN ? outAt(days.length)+TURN_OUT : move==COVER ? COVER_MOST : MILLIS[move]; }
    /** How far the move is, 0 to 1. */
    float at(long now) { long n=millis(); return n<=0 || now>=moveAt+n ? 1 : now<=moveAt ? 0 : (now-moveAt)/(float)n; }
    float belowAt(long now) { return belowMove==NONE || belowMove==TURN ? 1 : Math.min(1,(now-belowAt)/(float)MILLIS[belowMove]); }
    /** A move that is over is over: the page stands. */
    void settle(long now) {
        if (belowMove!=NONE && (!covered() || now>=coverAt+COVER_IN)) belowMove=NONE;
        if (move!=NONE && move!=COVER && now>=moveAt+millis()) move=NONE;
    }
    /** Something moves and wants every picture of the screen; the held cover and the card are content with a few. */
    boolean lively(long now) { return move!=NONE && !(move==COVER && (still || now>coverAt+COVER_IN+80)); }
    boolean covered() { return move==COVER || move==COVER_OPENS; }

    private void begin(int next,long now) {
        if (next==COVER) {
            belowPage=page; belowMove=move==COVER_GOES ? NONE : move; belowAt=moveAt;
            coverAt=now;
        }
        move=next; moveAt=now; ++serial;
        if (next==TURN) ++turnSerial;
        log.accept(NAMES[next]);
        if (still && next!=COVER) move=NONE;
    }

    /** A page turned by hand. */
    void leaf(boolean on,long now) { settle(now); if (page==DAY && (move==NONE || move==LEAF_ON || move==LEAF_BACK)) begin(on ? LEAF_ON : LEAF_BACK,now); }

    // ---------------------------------------------------------------- a look at the game

    /** Whether there is a fight: 0 none, 1 begins, 2 on. Enemies that can be read are one; else the runtime's own sign
     *  counts (its part of the game may still be "battle" while the results are shown); without a sign that part does. */
    static int fightOf(GuideData.State s) { return !s.foes.isEmpty() ? 2 : s.signed ? s.fight : s.mode.equals("battle") ? 1 : 0; }

    /** `framed`: the game has shown a picture. `s`: what the runtime wrote, null when it wrote nothing. */
    void look(long now,boolean framed,GuideData.State s) {
        settle(now);
        if (!framed) framedAt=-1; else if (framedAt<0) framedAt=now;
        int next=!framed ? STARTING
            : s==null ? (part==GAME || now-framedAt>=ALONE ? GAME : TITLE)
            : s.date>=0 || s.mode.equals("field") || s.mode.equals("battle") ? GAME : TITLE;
        boolean foes=next==GAME && s!=null && !s.foes.isEmpty();
        if (next!=part) {
            boolean first=part<0;
            if (next==GAME) {
                page=foes ? FIGHT : DAY; foesAt=now;
                if (!first) begin(CARD_GOES,now);
            } else if (part==GAME) {
                belowPage=page; page=CARD; begin(CARD_COMES,now);
            } else page=CARD;
            part=next;
        }
        if (part!=GAME) { fight=-1; live=-1; turnFrom=-1; return; }
        if (s==null) return;

        if (s.date>=0 && s.date!=live) {
            if (live<0) datedAt=now;
            else if (now-datedAt>=SETTLE) moved(live,s.date,now);
            live=s.date;
        }
        int f=fightOf(s);
        boolean began=f>0 && fight==0;
        if (f!=fight) log.accept("fight "+f+" (sign "+s.fight+", mode "+s.mode+", enemies "+s.foes.size()+"), was "+fight);
        fight=f;
        if (foes) foesAt=now;

        if (began && !covered()) {              // tried again too: 2, 0, 2
            turnFrom=-1;
            begin(COVER,now);
            if (page==FIGHT) page=DAY;
        }
        if (move==COVER) {
            if (foes) { page=FIGHT; begin(COVER_OPENS,Math.max(now,coverAt+(still ? 0 : COVER_IN))); }
            else if (fight==0) { log.accept("the fight was over before its enemies were read"); begin(COVER_GOES,now); }
            else if (now-coverAt>COVER_MOST) { log.accept("no enemies in nine seconds"); begin(COVER_GOES,now); }
        } else if (page!=FIGHT && foes) {
            page=FIGHT; begin(FIGHT_COMES,now);
        } else if (page==FIGHT && !foes && now-foesAt>=(fight>0 ? LINGER : GRACE)) {
            page=DAY; begin(FIGHT_GOES,now);
        }
        if (turnFrom>=0 && page==DAY && move==NONE) {
            int[] over=days(turnFrom,live);
            turnFrom=-1;
            if (over.length>0) { days=over; begin(TURN,now); }
        }
    }

    /** The day moved: it turns over as soon as nothing else moves; while days turn, the new ones follow them. */
    private void moved(int from,int to,long now) {
        log.accept("the date moved");
        int[] more=days(from,to);
        long t=now-moveAt;
        int n=days.length;
        if (move==TURN && turnFrom<0 && more.length>1 && t<outAt(n) && n+more.length-1<=MOST_DAYS+1) {
            if (t>flipAt(n)) moveAt=now-flipAt(n);         // the last day stood already: it turns now
            days=Arrays.copyOf(days,n+more.length-1);
            System.arraycopy(more,1,days,n,more.length-1);
        } else if (turnFrom<0) turnFrom=from;
    }
}
