// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

/** The title setting of the Metaphor app (see tools/android/frontend/src/.../Title.java). */
final class Title {
    private Title() {}
    static final String NAME="Metaphor", FULL="Metaphor ReFantazio", TAG="Metaphor", ACTIVITY="com.ducvd89.metaphor.MtActivity";
    static final String AOT_SO="libmtaot.so", AOT_JSON="libmtaot.json";
    static final String[] TITLES={"CUSA47038"};
    static final String VERSION="01.09";
    static final String[] GAME_FILES={"eboot.bin","sce_module/libc.prx","sce_module/libSceFios2.prx","sce_module/libSceNpCppWebApi.prx","sce_sys/param.sfo"};
    /** About 0.5 GB + 0.8 GB per job (the tool's measurement on the other game): 3 jobs stay under 3 GB on 12 GB phones. */
    static final int MAX_JOBS=3;
    static final boolean VARIANTS=false, COPY_AOT_TO_GAME=false;
    static final String[] RUNTIME_PROGRAMS={"metaphor-game","bb-prepare","ps4-pkg-tool"};
    static final String UPDATE_PREFS="metaphor";
    static final boolean PATCHES=false, TAAU=true, STEAM=false;
    /** Call-return addresses are entries too: the runtime goes on there instead of stopping (docs/mt/recomp.md). */
    static final boolean RESUME_ENTRIES=true;
}
