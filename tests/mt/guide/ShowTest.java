// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import static com.ducvd89.metaphor.GuideShow.*;

/** What the second screen shows and when (GuideShow), on made-up runs of a game. */
public final class ShowTest {
    static int checks;
    static void check(boolean ok,String what) { if (!ok) throw new AssertionError(what); ++checks; }

    GuideShow show=new GuideShow();
    long now=1000;
    boolean framed=true;
    String state="mode=title\n";
    final List<String> said=new ArrayList<>();
    ShowTest() { show.log=said::add; show.opened(); }
    /** Looks every 100 ms for so long, as GuideScreen does. */
    ShowTest run(long ms) { for (long end=now+ms;now<end;now+=100) look(); show.settle(now); return this; }
    ShowTest look() { show.look(now,framed,state==null ? null : GuideData.state(state)); return this; }
    ShowTest is(String s) { state=s; return look(); }
    static String day(int month,int day,String more) { return "mode=field\nmonth="+month+"\nday="+day+"\n"+more; }
    static final String FOE="enemy1=7,4,120,220,1\n";
    void shows(int page,int move,String what) { check(show.page==page && show.move==move,what+": page "+show.page+", "+NAMES[show.move]); }
    /** In the game, on 6/5, with everything at rest. */
    static ShowTest playing() { ShowTest t=new ShowTest(); t.run(500); t.is(day(6,5,"fight=0\n")); t.run(5000); t.shows(DAY,NONE,"playing"); return t; }

    public static void main(String[] args) {
        calendar(); start(); dates(); fights(); mixed();
        System.out.println("PASS: guide's decisions ("+checks+" checks)");
    }

    static void calendar() {
        check(total(601)==0 && total(530)==364 && total(1235)==214 && total(101)==215,"the game's calendar");
        for (int t=0;t<365;++t) check(total(date(t))==t,"there and back "+t);
        check(total(631)==-1 && total(1236)==-1 && total(-1)==-1 && total(1301)==-1,"no days");
        check(weekday(601)==0 && weekday(605)==4 && weekday(606)==0 && weekday(0)==-1,"weeks of five days");
        check(Arrays.equals(days(605,606),new int[]{605,606}),"one day");
        check(Arrays.equals(days(629,702),new int[]{629,630,701,702}),"over the end of a month");
        check(Arrays.equals(days(1234,101),new int[]{1234,1235,101}),"over the end of the year");
        check(days(601,608).length==8 && Arrays.equals(days(601,609),new int[]{609}),"up to seven days one by one");
        check(Arrays.equals(days(606,605),new int[]{605}),"back: only the new one");
        check(days(605,605).length==0 && days(-1,605).length==0,"none");
        check(flipAt(1)+FLIP+TURN_HOLD+TURN_OUT==1570,"one day turns in about a second and a half");
    }

    static void start() {
        ShowTest t=new ShowTest();
        t.framed=false; t.state=null; t.run(4000);
        check(t.show.part==STARTING,"starting"); t.shows(CARD,NONE,"the card");
        t.framed=true; t.is("mode=title\nfight=0\n");
        check(t.show.part==TITLE,"the title"); t.run(60000); t.shows(CARD,NONE,"stays on the title screen");
        t.is("mode=other\n"); t.run(3000); t.shows(CARD,NONE,"a new game's film, no date yet");
        // A save is loaded: the card goes; the date may still move while it is read; no day turns.
        t.is(day(6,1,"")); t.shows(DAY,CARD_GOES,"into the game");
        t.run(300); t.is(day(6,4,"")); t.run(2000);
        t.shows(DAY,NONE,"loading a save turns no day");
        check(!t.said.contains(NAMES[TURN]),"none at all");
        // Back on the title screen, and in again.
        t.is("mode=title\n"); t.shows(CARD,CARD_COMES,"the title again"); t.run(1000); t.shows(CARD,NONE,"the card again");
        t.is(day(9,9,"")); t.run(1000); t.shows(DAY,NONE,"another save"); check(!t.said.contains(NAMES[TURN]),"no turn between two saves");
        // The screen opens while the game runs.
        t.show.opened(); t.look(); t.shows(DAY,NONE,"at once, without the card");
        // No word from the runtime: the guide comes all the same.
        t=new ShowTest(); t.state=null; t.run(ALONE-200); t.shows(CARD,NONE,"waits for it"); t.run(400); t.shows(DAY,CARD_GOES,"then goes on without");
        t.is(day(6,5,"")); t.run(2000); t.shows(DAY,NONE,"and follows it when it comes");
        // Another start of the game.
        t.framed=false; t.state=null; t.look(); check(t.show.part==STARTING && t.show.page==CARD,"the game starts anew");
        // Story scenes, the calendar, menus: the day stays.
        t=playing(); t.is("mode=other\nmonth=6\nday=5\nfight=0\n"); t.run(3000); t.shows(DAY,NONE,"the day's page stays in a story scene");
    }

    static void dates() {
        ShowTest t=playing();
        t.is(day(6,6,"")); t.shows(DAY,TURN,"a day passes");
        check(Arrays.equals(t.show.days,new int[]{605,606}),"from the old to the new");
        t.run(1500); check(t.show.move==TURN,"still"); t.run(200); t.shows(DAY,NONE,"over");
        t.is(day(6,9,"")); check(t.show.days.length==4,"three days, one by one"); t.run(2300); check(t.show.move==TURN,"longer"); t.run(300); t.shows(DAY,NONE,"over");
        t.is(day(7,20,"")); check(Arrays.equals(t.show.days,new int[]{720}),"a long jump shows only the new day"); t.run(2000);
        t.is(day(7,11,"")); check(t.show.move==TURN && Arrays.equals(t.show.days,new int[]{711}),"a date that goes back too"); t.run(2000);
        // Quick changes one after another: they follow in the same turn.
        t.is(day(7,12,"")); t.run(500); t.is(day(7,13,"")); check(Arrays.equals(t.show.days,new int[]{711,712,713}),"the next day follows"); int turns=t.show.turnSerial;
        t.run(900); long began=t.show.moveAt; t.is(day(7,14,""));
        check(t.show.days.length==4 && t.show.moveAt>=began && t.now-t.show.moveAt<=flipAt(3),"it turns now, not in the past");
        t.run(400+FLIP+TURN_HOLD+TURN_OUT+200); t.shows(DAY,NONE,"all over"); check(t.show.turnSerial==turns,"one turn for all");
        t.is(day(7,15,"")); t.run(outAt(2)+100); check(t.show.move==TURN,"opening"); t.is(day(7,16,"")); check(t.show.days.length==2,"too late to follow");
        t.run(600); check(t.show.move==TURN && Arrays.equals(t.show.days,new int[]{715,716}),"then after it"); t.run(2000); t.shows(DAY,NONE,"over");
        // Back while days turn.
        t.is(day(7,17,"")); t.run(300); t.is(day(7,10,"")); t.run(1600); check(t.show.move==TURN && Arrays.equals(t.show.days,new int[]{710}),"the one that goes back comes after");
        t.run(3000);
        // Android's animations off.
        t.show.still=true; t.is(day(7,11,"")); t.shows(DAY,NONE,"no day turns without animations");
        // A page is read by hand while the day passes.
        t=playing(); t.show.leaf(true,t.now); t.shows(DAY,LEAF_ON,"a leaf"); t.is(day(6,6,"")); t.run(500); check(t.show.move==TURN,"the day turns after it");
        t.show.leaf(true,t.now); check(t.show.move==TURN,"no leaf while days turn");
    }

    static void fights() {
        // As it should be: the sign, the loading, the enemies.
        ShowTest t=playing();
        t.is(day(6,5,"fight=1\n")); t.shows(DAY,COVER,"the cover at once");
        t.run(3000); t.shows(DAY,COVER,"held while the game loads"); check(!t.show.lively(t.now),"quietly"); 
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,COVER_OPENS,"it opens"); check(t.show.moveAt==t.now,"now");
        t.run(500); t.shows(FIGHT,NONE,"the enemies"); t.run(60000); t.shows(FIGHT,NONE,"for the whole fight");
        t.is(day(6,5,"fight=0\n")); t.shows(FIGHT,NONE,"a moment's grace"); t.run(500); check(t.show.page==DAY && t.show.move==FIGHT_GOES,"then the page leaves");
        t.run(1000); t.shows(DAY,NONE,"and the day is back");
        // Straight to 2: the cover still comes in first.
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); check(t.show.move==COVER_OPENS && t.show.moveAt==t.now+COVER_IN && t.show.covered(),"in first");
        t.run(1000); t.shows(FIGHT,NONE,"then open");
        // Not read for a moment, read again: nothing moves. A try again of the same fight (2, 0, 2): the same.
        t.is(day(6,5,"fight=1\n")); t.run(1500); t.shows(FIGHT,NONE,"not read for a moment"); t.is("mode=battle\nfight=2\n"+FOE); t.shows(FIGHT,NONE,"read again");
        t.is(day(6,5,"fight=0\n")); t.run(200); t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,COVER_OPENS,"tried again: a cover of its own"); check(t.show.belowPage==FIGHT,"over the enemies"); t.run(1000); t.shows(FIGHT,NONE,"and the enemies");
        // The results: the part of the game is still the battle's, the sign is not.
        t.is("mode=battle\nmonth=6\nday=5\nfight=0\n"); t.run(500); check(t.show.page==DAY,"the page leaves at the results"); t.run(1000); t.shows(DAY,NONE,"the day is back");
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.run(1000); t.shows(FIGHT,NONE,"the next fight");
        // The sign stays although nobody is there any more.
        t.is(day(6,5,"fight=1\n")); t.run(LINGER+200); check(t.show.page==DAY,"the page does not stay for ever"); t.run(10000); t.shows(DAY,NONE,"and no cover comes of it");
        // The next one, from a sign that never went away: by its enemies, from the side.
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,FIGHT_COMES,"without a cover it comes from the side");
        // No enemies in nine seconds; then none; then they come after all.
        t=playing(); t.is(day(6,5,"fight=1\n")); t.run(COVER_MOST); t.shows(DAY,COVER,"nine seconds"); t.run(300); check(t.show.move==COVER_GOES || t.show.move==NONE,"then it goes");
        t.run(20000); t.shows(DAY,NONE,"once only"); check(t.said.contains("no enemies in nine seconds"),"and says why");
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,FIGHT_COMES,"late enemies");
        // Over before its enemies were read.
        t=playing(); t.is(day(6,5,"fight=1\n")); t.run(200); t.is(day(6,5,"fight=0\n")); t.shows(DAY,COVER_GOES,"over before it began"); 
        t.is(day(6,5,"fight=1\n")); t.shows(DAY,COVER,"the next one while it goes"); t.run(700);
        t.is(day(6,5,"fight=0\n")); t.run(700); t.shows(DAY,NONE,"over");
        // Each sign alone is enough.
        for (String only:new String[]{day(6,5,"fight=1\n"),day(6,5,"fight=2\n"),"mode=battle\nmonth=6\nday=5\n"}) { t=playing(); t.is(only); t.shows(DAY,COVER,"by one sign"); }
        t=playing(); t.is(day(6,5,FOE)); check(t.show.move==COVER_OPENS,"by an enemy alone");
        // One that is on already.
        t=new ShowTest(); t.is(day(6,5,"fight=1\n")); t.shows(DAY,NONE,"already begun when the screen opens: no cover"); t.run(12000); t.shows(DAY,NONE,"nor later");
        t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,FIGHT_COMES,"its enemies come from the side");
        t.show.opened(); t.look(); t.shows(FIGHT,NONE,"opened in the fight: they are there");
        t=new ShowTest(); t.run(300); t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.shows(FIGHT,CARD_GOES,"loaded into a fight");
        // Without animations: the cover stands still and gives way at once.
        t=playing(); t.show.still=true; t.is(day(6,5,"fight=1\n")); t.shows(DAY,COVER,"still a cover"); t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.run(100); t.shows(FIGHT,NONE,"at once");
    }

    static void mixed() {
        // A fight while the day turns: the cover comes over it, and no old day turns after the fight.
        ShowTest t=playing(); t.is(day(6,6,"")); t.run(600); long turn=t.show.moveAt; t.is(day(6,6,"fight=1\n"));
        t.shows(DAY,COVER,"over the turning day"); check(t.show.belowMove==TURN && t.show.belowAt==turn,"which goes on below"); t.run(600); check(t.show.belowMove==NONE,"until it is covered");
        t.is("mode=battle\nmonth=6\nday=6\nfight=2\n"+FOE); t.run(5000); t.is(day(6,6,"fight=0\n")); t.run(3000); t.shows(DAY,NONE,"back on the day");
        check(t.said.stream().filter(NAMES[TURN]::equals).count()==1,"turned once");
        // The date moves in the fight: it turns when the page has left.
        t=playing(); t.is(day(6,5,"fight=1\n")); t.run(600); t.is("mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE); t.run(4000);
        t.is("mode=battle\nmonth=6\nday=6\nfight=2\n"+FOE); t.run(1000); t.shows(FIGHT,NONE,"not in the fight"); t.is("mode=other\nmonth=6\nday=6\nfight=0\n"); t.run(500);
        check(t.show.move==FIGHT_GOES,"first the page leaves"); t.run(700); check(t.show.move==TURN && Arrays.equals(t.show.days,new int[]{605,606}),"then the day turns");
        // The game stops in the middle of each move, and begins anew.
        for (String[] way:new String[][]{{day(6,6,"")},{day(6,5,"fight=1\n")},{day(6,5,"fight=1\n"),"mode=battle\nmonth=6\nday=5\nfight=2\n"+FOE}}) {
            t=playing(); for (String s:way) t.is(s);
            t.show.opened(); t.framed=false; t.state=null; t.run(300); t.shows(CARD,NONE,"stopped in the middle");
            t.framed=true; t.is("mode=title\n"); t.run(500); t.is(day(6,2,"")); t.run(4000); t.shows(DAY,NONE,"and well again");
            t.is(day(6,3,"")); check(t.show.move==TURN,"days turn again");
        }
        // To the title in a fight.
        t=playing(); t.is(day(6,5,"fight=1\n")); t.is("mode=title\n"); t.shows(CARD,CARD_COMES,"lost, back to the title"); t.run(700); t.is(day(6,5,"fight=0\n")); t.run(1000); t.shows(DAY,NONE,"loaded again");
        // A thousand made-up looks: never two pages, never a cover for ever.
        java.util.Random r=new java.util.Random(5);
        for (int run=0;run<40;++run) {
            t=playing(); int d=5; long covered=0;
            for (int i=0;i<300;++i) {
                if (r.nextInt(12)==0) d=1+r.nextInt(30);
                int f=r.nextInt(3);
                t.is(r.nextInt(25)==0 ? "mode=title\n" : day(6,d,"fight="+f+"\n"+(f==2 && r.nextBoolean() ? FOE : ""))); t.now+=50+r.nextInt(400);
                check(t.show.page>=CARD && t.show.page<=FIGHT && t.show.at(t.now)>=0 && t.show.at(t.now)<=1 && t.show.days.length<=8,"in bounds");
            }
            t.is(day(6,d,"fight=1\n")); t.run(COVER_MOST+4000); t.shows(DAY,NONE,"comes to rest"); 
        }
    }
}
