// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** The player's own dump of the game: finding the game, the update and the add-ons in a folder. Nothing of it is written
 *  to: the runtime lays the update over the game folder (BB_UPDATE_DIR) and reads the add-ons where they are (BB_ADDCONT).
 *  No Android classes (tests/mt/app). */
final class MtDump {
    private MtDump() {}
    static final String TITLE=Title.TITLES[0];
    /** A folder is looked into this deep for the dump's parts (e.g. dump/dlc-01/CUSA47038). */
    private static final int DEPTH=3;

    static final class Addon {
        final File dir; final String label;
        Addon(File dir,String label) { this.dir=dir; this.label=label; }
    }
    static final class Found {
        File game, update;              // update: null when the game folder has it, or there is none
        String gameVersion, updateVersion, otherTitle;
        final List<Addon> addons=new ArrayList<>();
        final List<File> pkgs=new ArrayList<>();
        String version() { return updateVersion!=null ? updateVersion : gameVersion; }
    }

    static Found scan(File root) {
        Found found=new Found();
        walk(root,0,found);
        return found;
    }

    private static Map<String,Object> sfo(File dir) {
        File f=new File(dir,"sce_sys/param.sfo");
        if (!f.isFile() || f.length()>1<<20) return null;
        try { return Sfo.parse(Files.readAllBytes(f.toPath())); }
        catch (IOException | Sfo.Invalid | RuntimeException e) { return null; }
    }

    /** The add-on's entitlement label: what follows the last '-' of the content id (16 characters or fewer). */
    static String label(String contentId) {
        if (contentId==null) return null;
        String l=contentId.substring(contentId.lastIndexOf('-')+1);
        return l.matches("[A-Za-z0-9_]{1,16}") ? l : null;
    }

    private static void walk(File dir,int depth,Found found) {
        Map<String,Object> sfo=sfo(dir);
        if (sfo!=null) {
            String title=Sfo.text(sfo,"TITLE_ID"), category=Sfo.text(sfo,"CATEGORY"), version=Sfo.text(sfo,"APP_VER");
            if (!TITLE.equals(title)) { found.otherTitle=title; return; }
            if ("ac".equals(category)) {
                String label=label(Sfo.text(sfo,"CONTENT_ID"));
                if (label!=null) found.addons.add(new Addon(dir,label));
            } else if (new File(dir,"eboot.bin").isFile()) {
                // A folder with the modules is the game (the update may be copied over it); without them it is the update.
                if (new File(dir,"sce_module/libc.prx").isFile()) { found.game=dir; found.gameVersion=version; }
                else if ("gp".equals(category)) { found.update=dir; found.updateVersion=version; }
            }
            return;
        }
        String[] names=dir.list();
        if (names==null) return;
        java.util.Arrays.sort(names);
        for (String n:names) {
            File f=new File(dir,n);
            if (n.startsWith(".")) continue;
            if (f.isFile() && n.toLowerCase(java.util.Locale.ROOT).endsWith(".pkg")) found.pkgs.add(f);
            else if (f.isDirectory() && depth<DEPTH) walk(f,depth+1,found);
        }
    }

    /** Why the game cannot be built from these folders, or null. (The eboot itself is checked by bb-prepare.) */
    static String problem(Found found) {
        if (found.game==null) {
            if (found.update!=null) return "Only the update was found. Choose a folder that also holds the game folder (eboot.bin, sce_module and sce_sys).";
            if (found.otherTitle!=null) return "This dump is "+found.otherTitle+", not Metaphor: ReFantazio ("+TITLE+").";
            return "No game folder was found: it holds eboot.bin, sce_module and sce_sys/param.sfo.";
        }
        String version=found.version();
        if (!Title.VERSION.equals(version))
            return "The game is version "+(version==null ? "unknown" : version)+" and needs update 1.09: add the update's folder next to it.";
        for (String rel:Title.GAME_FILES)
            if (!new File(found.game,rel).isFile() && (found.update==null || !new File(found.update,rel).isFile()))
                return "The dump is missing "+rel+".";
        return null;
    }

    /** Where the runtime looks for add-ons (src/runtime_content.c): <user>/addcont/<title>/<label>. */
    static File addonDir(File user,String label) { return new File(new File(new File(user,"addcont"),TITLE),label); }

    static long bytes(File dir) {
        long n=0;
        File[] all=dir.listFiles();
        if (all!=null) for (File f:all) n+=f.isDirectory() ? bytes(f) : f.length();
        return n;
    }

}
