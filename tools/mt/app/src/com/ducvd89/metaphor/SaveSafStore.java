// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** A backup folder the app cannot write by its path (a memory card, a drive, another provider): the grant of Android's
 *  folder chooser. */
final class SaveSafStore implements SaveStore {
    private final ContentResolver resolver;
    private final Uri tree;
    private final Uri folder;
    private final Map<String,Uri> known=new HashMap<>();

    SaveSafStore(ContentResolver resolver,Uri tree) {
        this.resolver=resolver; this.tree=tree;
        folder=DocumentsContract.buildDocumentUriUsingTree(tree,DocumentsContract.getTreeDocumentId(tree));
    }

    @Override public List<String> names() throws IOException {
        Uri children=DocumentsContract.buildChildDocumentsUriUsingTree(tree,DocumentsContract.getTreeDocumentId(tree));
        List<String> out=new ArrayList<>();
        known.clear();
        try (Cursor c=resolver.query(children,new String[]{Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME},null,null,null)) {
            if (c==null) throw new Unusable("The folder does not answer");
            while (c.moveToNext()) {
                String name=c.getString(1);
                out.add(name);
                known.put(name,DocumentsContract.buildDocumentUriUsingTree(tree,c.getString(0)));
            }
        } catch (RuntimeException e) { throw new Unusable(String.valueOf(e)); }
        return out;
    }
    private Uri find(String name) throws IOException {
        if (!known.containsKey(name)) names();
        Uri u=known.get(name);
        if (u==null) throw new FileNotFoundException(name);
        return u;
    }
    @Override public OutputStream create(String name) throws IOException {
        Uri made;
        try { made=DocumentsContract.createDocument(resolver,folder,"application/octet-stream",name); }
        catch (RuntimeException e) { throw new Unusable(String.valueOf(e)); }
        if (made==null) throw new Unusable("Cannot make a file in the folder");
        known.put(name,made);
        ParcelFileDescriptor fd=resolver.openFileDescriptor(made,"w");
        if (fd==null) throw new Unusable("Cannot write in the folder");
        return new ParcelFileDescriptor.AutoCloseOutputStream(fd) {
            private boolean closed;
            @Override public void close() throws IOException {
                if (closed) return;
                closed=true;
                try { fd.getFileDescriptor().sync(); }
                catch (java.io.SyncFailedException ignored) {} // some providers hand out a pipe
                finally { super.close(); }
            }
        };
    }
    @Override public InputStream open(String name) throws IOException {
        InputStream in=resolver.openInputStream(find(name));
        if (in==null) throw new FileNotFoundException(name);
        return in;
    }
    @Override public void rename(String from,String to) throws IOException {
        Uri renamed;
        try { renamed=DocumentsContract.renameDocument(resolver,find(from),to); }
        catch (RuntimeException e) { throw new IOException(String.valueOf(e)); }
        known.remove(from);
        if (renamed!=null) known.put(to,renamed);
    }
    @Override public void delete(String name) throws IOException {
        try { DocumentsContract.deleteDocument(resolver,find(name)); }
        catch (FileNotFoundException ignored) {}
        catch (RuntimeException e) { throw new IOException(String.valueOf(e)); }
        known.remove(name);
    }
}
