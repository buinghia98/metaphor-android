// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import java.io.ByteArrayOutputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** The save folder through Android's documents (a memory card, another provider). From SaveTree of the owner's P3R port. */
final class SaveSafTree implements SaveTree {
    private final ContentResolver files;
    private final Uri tree;
    /** Each path's document, as the last listing gave it. */
    private final Map<String,String> ids=new HashMap<>();

    SaveSafTree(ContentResolver files,Uri tree) {
        this.files=files; this.tree=tree;
        ids.put("",DocumentsContract.getTreeDocumentId(tree));
    }

    private interface Work<T> { T run() throws IOException; }
    /** A provider's own exceptions (the grant is gone, the card is out) as errors of the folder. */
    private static <T> T tried(Work<T> work) throws IOException {
        try { return work.run(); }
        catch (RuntimeException e) { throw new SaveStore.Unusable(String.valueOf(e)); }
    }
    private Uri uri(String path) throws IOException {
        String id=ids.get(path);
        if (id==null) throw new FileNotFoundException(path);
        return DocumentsContract.buildDocumentUriUsingTree(tree,id);
    }
    private String nameOf(Uri document) throws IOException {
        try (Cursor c=files.query(document,new String[]{Document.COLUMN_DISPLAY_NAME},null,null,null)) {
            if (c==null || !c.moveToFirst()) throw new SaveStore.Unusable("The folder does not answer");
            return c.getString(0);
        }
    }
    /** The chosen folder's name. */
    String name() throws IOException { return tried(() -> nameOf(uri(""))); }

    @Override public List<Item> list(String dir) throws IOException {
        return tried(() -> {
            if (dir.isEmpty()) nameOf(uri("")); // some providers list a folder that is gone as an empty one
            String id=ids.get(dir);
            if (id==null) return null;
            ids.keySet().removeIf(p -> !p.isEmpty() && SaveTree.parent(p).equals(dir));
            List<Item> out=new ArrayList<>();
            String[] columns={Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME,Document.COLUMN_MIME_TYPE,Document.COLUMN_SIZE,Document.COLUMN_LAST_MODIFIED};
            try (Cursor c=files.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree,id),columns,null,null,null)) {
                if (c==null) throw new SaveStore.Unusable("The folder does not answer");
                while (c.moveToNext()) {
                    String name=c.getString(1);
                    ids.put(SaveTree.in(dir,name),c.getString(0));
                    out.add(new Item(name,Document.MIME_TYPE_DIR.equals(c.getString(2)),c.getLong(3),c.getLong(4)));
                }
            }
            return out;
        });
    }
    @Override public byte[] read(String path) throws IOException {
        return tried(() -> {
            try (InputStream in=files.openInputStream(uri(path))) {
                if (in==null) throw new FileNotFoundException(path);
                ByteArrayOutputStream out=new ByteArrayOutputStream();
                byte[] b=new byte[1<<16];
                for (int n; (n=in.read(b))>0;) {
                    out.write(b,0,n);
                    if (out.size()>LARGEST) throw new IOException(path+" is too large for a save");
                }
                return out.toByteArray();
            }
        });
    }
    @Override public void write(String path,byte[] data) throws IOException {
        tried(() -> {
            if (!ids.containsKey(path)) make(path,"application/octet-stream");
            try (ParcelFileDescriptor p=files.openFileDescriptor(uri(path),"wt")) {
                if (p==null) throw new FileNotFoundException(path);
                try (FileOutputStream out=new FileOutputStream(p.getFileDescriptor())) {
                    out.write(data);
                    try { out.getFD().sync(); } catch (java.io.SyncFailedException ignored) {} // some providers hand out a pipe
                }
            }
            return null;
        });
    }
    @Override public void makeDir(String path) throws IOException { tried(() -> { make(path,Document.MIME_TYPE_DIR); return null; }); }
    private void make(String path,String type) throws IOException {
        String name=path.substring(path.lastIndexOf('/')+1);
        Uri made=DocumentsContract.createDocument(files,uri(SaveTree.parent(path)),type,name);
        if (made==null) throw new SaveStore.Unusable("Cannot make "+name+" in the folder");
        String got=nameOf(made);
        if (!got.equals(name)) {
            DocumentsContract.deleteDocument(files,made);
            throw new IOException("a file has to be named "+name+" there, not "+got);
        }
        ids.put(path,DocumentsContract.getDocumentId(made));
    }
    @Override public void remove(String path) throws IOException {
        tried(() -> {
            if (!DocumentsContract.deleteDocument(files,uri(path))) throw new IOException(path+" cannot be removed");
            ids.remove(path);
            return null;
        });
    }
    /** Android gives no renaming over a file: the old one goes first. A stop between the two is known by SaveFolder's state. */
    @Override public void rename(String path,String name) throws IOException {
        String to=SaveTree.in(SaveTree.parent(path),name);
        if (ids.containsKey(to)) remove(to);
        tried(() -> {
            Uri now=DocumentsContract.renameDocument(files,uri(path),name);
            if (now==null) now=uri(path); // the document kept its address
            ids.remove(path);
            if (!nameOf(now).equals(name)) throw new IOException(name+" cannot get its name");
            ids.put(to,DocumentsContract.getDocumentId(now));
            return null;
        });
    }
}
