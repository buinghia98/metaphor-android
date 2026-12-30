package com.ducvd89.metaphor;

/** The title setting: what the classes shared by the two apps need to know about the game the app is for. This is Bloodborne's;
 *  Metaphor's app is built with tools/mt/app/src/.../Title.java instead. Constants only, no Android classes. */
final class Title {
    private Title() {}
    static final String NAME="Bloodborne", FULL=NAME, TAG="Bloodborne", ACTIVITY="com.ducvd89.metaphor.MainActivity";
    static final String AOT_SO="libbbaot.so", AOT_JSON="libbbaot.json";
    static final String[] TITLES={"CUSA00900","CUSA00207","CUSA00208","CUSA00299","CUSA01363","CUSA03179","CUSA03173","CUSA03014","CUSA03023"};
    static final String VERSION="01.09";
    /** The game files the Rebuild Tool reads. */
    static final String[] GAME_FILES={"eboot.bin","sce_module/libc.prx","sce_module/libSceFios2.prx","sce_sys/param.sfo"};
    static final int MAX_JOBS=4;
    /** Variant catalogs go into the build; a copy of the built library goes into the game folder. */
    static final boolean VARIANTS=true, COPY_AOT_TO_GAME=true;
    /** What the APK's runtime must hold. */
    static final String[] RUNTIME_PROGRAMS={"bb-probe","bb-prepare","ps4-pkg-tool"};
    /** The SharedPreferences file whose "update" names an update folder over the game folder (null: none is kept apart). */
    static final String UPDATE_PREFS=null;
    static final boolean PATCHES=true, TAAU=false, STEAM=true;
    /** Call-return addresses are entries too (Metaphor; off here). */
    static final boolean RESUME_ENTRIES=false;
}
