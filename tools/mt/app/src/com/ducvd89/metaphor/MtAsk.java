// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Locale;

/** The system's messages the game opens (src/runtime_dialogs.c): it writes BB_DIALOG_FILE (serial, kind and number, a line
 *  each), expects <file>.shown again and again while the window is up, and <file>.result with the serial when it is closed.
 *  The words are our own. No Android classes (tests/mt/dialog). */
final class MtAsk {
    private MtAsk() {}
    static final class Request {
        final String serial, title, message;
        Request(String serial,String title,String message) { this.serial=serial; this.title=title; this.message=message; }
    }

    /** The waiting message, or null when there is none or it cannot be read (the game then goes on by itself). */
    static Request read(File request) {
        if (!request.isFile()) return null;
        try {
            String[] lines=new String(Files.readAllBytes(request.toPath()),StandardCharsets.UTF_8).split("\n");
            return of(lines[0],lines[1],Long.parseLong(lines[2]));
        } catch (IOException | RuntimeException e) { return null; }
    }

    static Request of(String serial,String kind,long value) {
        switch (kind) {
            case "save-space": return new Request(serial,"Not enough space to save",
                "The game could not save: the device's storage is full.\nFree at least "+megabytes(value)+" MB, then save again.");
            case "save-space-continue": return new Request(serial,"Not enough space to save",
                "The device's storage is full. You can keep playing, but nothing is saved until at least "+megabytes(value)+" MB are free.");
            case "save-damaged": return new Request(serial,"This save cannot be read",
                "The save data is damaged and cannot be loaded.");
            case "error": return new Request(serial,"The game reported an error",
                String.format(Locale.ROOT,"Error code 0x%08X.",value)+((value>>>16&0xffff)==0x8055
                    ? "\nThis one is about PlayStation Network, which this app does not have." : ""));
            case "store": return new Request(serial,"PlayStation Store","The store is not available in this app.");
            case "sign-in": return new Request(serial,"PlayStation Network",
                "Signing in is not possible in this app. The game goes on offline.");
            default: return new Request(serial,"Message","The game's system shows a message that this app does not know.");
        }
    }
    /** Blocks of 32 KiB, as whole MB, at least 1. */
    static long megabytes(long blocks) { return Math.max(1,(Math.max(0,blocks)+31)/32); }

    static void shown(File request) { write(new File(request.getPath()+".shown"),""); }

    /** The request goes first: the game may ask again as soon as it has the answer. */
    static void answer(File request,Request r) {
        File temporary=new File(request.getPath()+".result.tmp");
        if (!write(temporary,r.serial+"\n")) return;
        request.delete();
        temporary.renameTo(new File(request.getPath()+".result"));
    }
    private static boolean write(File file,String text) {
        try (FileOutputStream out=new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (IOException e) { return false; }
    }
}
