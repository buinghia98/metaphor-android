// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;

/** The player's save folder with the folders in it: what SaveFolder can do there. Paths are names joined by "/"; "" is the
 *  folder itself. By its path (Folder) or by the grant of Android's folder chooser (SaveSafTree). A folder that cannot be
 *  reached is an error, never an empty one. No Android classes (tests/mt/saves). */
interface SaveTree {
    final class Item {
        final String name; final boolean folder; final long size, time;
        Item(String name,boolean folder,long size,long time) { this.name=name; this.folder=folder; this.size=size; this.time=time; }
    }
    /** Larger than any save of the game. */
    int LARGEST=64<<20;

    /** What is in it; null: there is no such folder. */
    List<Item> list(String dir) throws IOException;
    byte[] read(String path) throws IOException;
    /** A new file, or over the one of that name; on storage when it returns. */
    void write(String path,byte[] data) throws IOException;
    void makeDir(String path) throws IOException;
    void remove(String path) throws IOException;
    /** Another name in the same folder, in place of a file that has it. */
    void rename(String path,String name) throws IOException;

    static String parent(String path) { int cut=path.lastIndexOf('/'); return cut<0 ? "" : path.substring(0,cut); }
    static String in(String dir,String name) { return dir.isEmpty() ? name : dir+"/"+name; }

    final class Folder implements SaveTree {
        private final File root;
        Folder(File root) { this.root=root; }
        private File at(String path) throws IOException {
            if (!root.isDirectory()) throw new SaveStore.Unusable("There is no folder "+root); // never made again by itself
            return path.isEmpty() ? root : new File(root,path);
        }
        @Override public List<Item> list(String dir) throws IOException {
            File d=at(dir);
            if (!d.isDirectory()) return null;
            File[] all=d.listFiles();
            if (all==null) throw new SaveStore.Unusable("Cannot read the folder "+d);
            List<Item> out=new ArrayList<>();
            for (File f:all) out.add(new Item(f.getName(),f.isDirectory(),f.length(),f.lastModified()));
            return out;
        }
        @Override public byte[] read(String path) throws IOException {
            File f=at(path);
            if (f.length()>LARGEST) throw new IOException(path+" is too large for a save");
            return Files.readAllBytes(f.toPath());
        }
        @Override public void write(String path,byte[] data) throws IOException {
            try (FileOutputStream out=new FileOutputStream(at(path))) { out.write(data); out.flush(); out.getFD().sync(); }
        }
        @Override public void makeDir(String path) throws IOException {
            File d=at(path);
            if (!d.mkdir() && !d.isDirectory()) throw new IOException("Cannot make the folder "+d);
        }
        @Override public void remove(String path) throws IOException { Files.delete(at(path).toPath()); }
        @Override public void rename(String path,String name) throws IOException {
            Files.move(at(path).toPath(),at(in(parent(path),name)).toPath(),StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
        }
    }
}
