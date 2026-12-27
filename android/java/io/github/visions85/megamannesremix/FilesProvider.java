package io.github.visions85.megamannesremix;

import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;
import android.webkit.MimeTypeMap;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/** The app's folder in Android's Files app: saves to back up or bring back, bug reports, the games. Ids are paths below the folder. */
public class FilesProvider extends DocumentsProvider {
    private static final String[] ROOT = {Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID, Root.COLUMN_TITLE, Root.COLUMN_FLAGS, Root.COLUMN_ICON};
    private static final String[] DOC = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE,
        Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED, Document.COLUMN_FLAGS};

    @Override public boolean onCreate() { return true; }

    private File file(String id) throws FileNotFoundException {
        try {
            File base = GameActivity.base(getContext()).getCanonicalFile();
            File f = id.equals("/") ? base : new File(base, id).getCanonicalFile();
            if (!f.equals(base) && !f.getPath().startsWith(base.getPath() + "/")) throw new FileNotFoundException(id);
            return f;
        } catch (IOException e) {
            throw new FileNotFoundException(id);
        }
    }

    private void row(MatrixCursor c, String id) throws FileNotFoundException {
        File f = file(id);
        if (!f.exists()) throw new FileNotFoundException(id);
        boolean dir = f.isDirectory();
        int flags = dir ? Document.FLAG_DIR_SUPPORTS_CREATE : Document.FLAG_SUPPORTS_WRITE;
        if (!id.equals("/")) flags |= Document.FLAG_SUPPORTS_DELETE | Document.FLAG_SUPPORTS_RENAME;
        c.newRow().add(Document.COLUMN_DOCUMENT_ID, id).add(Document.COLUMN_DISPLAY_NAME, id.equals("/") ? "Mega Man NES Remix" : f.getName())
            .add(Document.COLUMN_MIME_TYPE, dir ? Document.MIME_TYPE_DIR : type(f.getName())).add(Document.COLUMN_SIZE, f.length())
            .add(Document.COLUMN_LAST_MODIFIED, f.lastModified()).add(Document.COLUMN_FLAGS, flags);
    }

    private static String type(String name) {
        int dot = name.lastIndexOf('.');
        String t = dot >= 0 ? MimeTypeMap.getSingleton().getMimeTypeFromExtension(name.substring(dot + 1).toLowerCase()) : null;
        return t != null ? t : "application/octet-stream";
    }

    private static String child(String id, String name) { return id.equals("/") ? "/" + name : id + "/" + name; }

    @Override public Cursor queryRoots(String[] want) {
        MatrixCursor c = new MatrixCursor(want != null ? want : ROOT);
        c.newRow().add(Root.COLUMN_ROOT_ID, "app").add(Root.COLUMN_DOCUMENT_ID, "/").add(Root.COLUMN_TITLE, "Mega Man NES Remix")
            .add(Root.COLUMN_FLAGS, Root.FLAG_SUPPORTS_CREATE | Root.FLAG_LOCAL_ONLY | Root.FLAG_SUPPORTS_IS_CHILD).add(Root.COLUMN_ICON, R.mipmap.icon);
        return c;
    }

    @Override public Cursor queryDocument(String id, String[] want) throws FileNotFoundException {
        MatrixCursor c = new MatrixCursor(want != null ? want : DOC);
        row(c, id);
        return c;
    }

    @Override public Cursor queryChildDocuments(String id, String[] want, String sort) throws FileNotFoundException {
        MatrixCursor c = new MatrixCursor(want != null ? want : DOC);
        String[] names = file(id).list();
        if (names != null) for (String name : names) row(c, child(id, name));
        return c;
    }

    @Override public boolean isChildDocument(String parent, String id) {
        return parent.equals("/") || id.startsWith(parent + "/");
    }

    @Override public ParcelFileDescriptor openDocument(String id, String mode, CancellationSignal s) throws FileNotFoundException {
        return ParcelFileDescriptor.open(file(id), ParcelFileDescriptor.parseMode(mode));
    }

    @Override public String createDocument(String parent, String mime, String name) throws FileNotFoundException {
        String clean = name.replace('/', '_'), id = child(parent, clean);
        for (int i = 2; file(id).exists(); ++i) id = child(parent, i + " " + clean);
        try {
            if (Document.MIME_TYPE_DIR.equals(mime) ? !file(id).mkdir() : !file(id).createNewFile()) throw new FileNotFoundException(id);
        } catch (IOException e) {
            throw new FileNotFoundException(id);
        }
        return id;
    }

    @Override public String renameDocument(String id, String name) throws FileNotFoundException {
        String to = child(id.lastIndexOf('/') > 0 ? id.substring(0, id.lastIndexOf('/')) : "/", name.replace('/', '_'));
        if (file(to).exists() || !file(id).renameTo(file(to))) throw new FileNotFoundException(id);
        return to;
    }

    @Override public void deleteDocument(String id) throws FileNotFoundException {
        if (id.equals("/")) throw new FileNotFoundException(id);
        GameActivity.remove(file(id));
    }
}
