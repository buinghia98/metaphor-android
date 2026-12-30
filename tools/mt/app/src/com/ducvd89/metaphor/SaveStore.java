// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** The folder the save backups go into, outside the app's own storage: flat, files by name. A path (Folder) or a
 *  folder granted by Android's folder chooser (SaveSafStore). No Android classes (tests/mt/saves). */
interface SaveStore {
    /** The folder is gone, or the app may no longer use it. */
    final class Unusable extends IOException {
        Unusable(String why) { super(why); }
    }
    List<String> names() throws IOException;
    /** A new file; close() returns only when it is on storage. */
    OutputStream create(String name) throws IOException;
    InputStream open(String name) throws IOException;
    void rename(String from,String to) throws IOException;
    void delete(String name) throws IOException;

    final class Folder implements SaveStore {
        final File dir;
        private final boolean make;
        Folder(File dir) { this(dir,true); }
        /** `make`: the folder is made when it is not there. */
        Folder(File dir,boolean make) { this.dir=dir; this.make=make; }
        @Override public List<String> names() throws IOException {
            if (!dir.isDirectory() && !(make && dir.mkdirs())) throw new Unusable("Cannot make the folder "+dir);
            String[] all=dir.list();
            if (all==null) throw new Unusable("Cannot read the folder "+dir);
            return new ArrayList<>(Arrays.asList(all));
        }
        @Override public OutputStream create(String name) throws IOException {
            return new FileOutputStream(new File(dir,name)) {
                private boolean closed;
                @Override public void close() throws IOException {
                    if (closed) return;
                    closed=true;
                    try { getFD().sync(); } finally { super.close(); }
                }
            };
        }
        @Override public InputStream open(String name) throws IOException { return new FileInputStream(new File(dir,name)); }
        @Override public void rename(String from,String to) throws IOException {
            Files.move(new File(dir,from).toPath(),new File(dir,to).toPath(),StandardCopyOption.ATOMIC_MOVE);
        }
        @Override public void delete(String name) throws IOException { Files.deleteIfExists(new File(dir,name).toPath()); }
    }
}
