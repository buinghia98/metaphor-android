// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** The game's text entry (src/runtime_services.c): it writes BB_IME_FILE (the longest text in UTF-16 units, the title and the
 *  current text, a line each) and waits for <file>.result: "ok" or "cancel", then the text. No Android classes (tests/mt/ime). */
final class MtIme {
    private MtIme() {}
    static final class Request {
        final int max; final String title, initial;
        Request(int max,String title,String initial) { this.max=max; this.title=title; this.initial=initial; }
    }

    /** The waiting request, or null when there is none. One that cannot be read is answered "cancel": the game must go on. */
    static Request read(File request) {
        if (!request.isFile()) return null;
        try {
            String[] lines=new String(Files.readAllBytes(request.toPath()),StandardCharsets.UTF_8).split("\n",-1);
            int max=Math.max(1,Integer.parseInt(lines[0].trim()));
            String initial=lines.length>2 ? lines[2] : "";
            if (initial.length()>max) initial=initial.substring(0,max);
            return new Request(max,lines.length>1 ? lines[1] : "",initial);
        } catch (IOException | RuntimeException e) {
            answer(request,false,"");
            return null;
        }
    }

    /** Written whole and renamed, so the game never reads half of it. The request goes first: the game may ask again as soon
     *  as it has the answer, and that next request must not be the one removed. */
    static boolean answer(File request,boolean ok,String text) {
        File temporary=new File(request.getPath()+".result.tmp"), result=new File(request.getPath()+".result");
        try (FileOutputStream out=new FileOutputStream(temporary)) {
            out.write(((ok ? "ok" : "cancel")+"\n"+(ok ? text.replace('\n',' ').replace('\r',' ') : "")+"\n").getBytes(StandardCharsets.UTF_8));
        } catch (IOException e) { return false; }
        request.delete();
        return temporary.renameTo(result);
    }
}
