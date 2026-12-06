// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** SAF operations use the application context so an Activity can be replaced mid-copy. */
final class LauncherDocuments {
    static final int IMPORT_PROFILE = 1, EXPORT_PROFILE = 2, IMPORT_EXCHANGE = 3,
            EXPORT_EXCHANGE = 4, PATCH_IMPORT = 5, PATCH_OVERRIDE = 6, INTRO_VIDEO = 7, INTRO_AUDIO = 8;
    private final Path privateRoot, cacheRoot;
    private final ContentResolver resolver;

    LauncherDocuments(Context application) {
        privateRoot = application.getFilesDir().toPath();
        cacheRoot = application.getCacheDir().toPath();
        resolver = application.getContentResolver();
    }

    TransferState.Result transfer(int request, List<Uri> selected, String profileId, String export) throws IOException {
        Path profile = ProfileFiles.profile(privateRoot, profileId);
        Uri uri = selected.get(0);
        String imported = null, patches = null, detail;
        switch (request) {
        case IMPORT_PROFILE:
            try (InputStream in = openInput(uri)) {
                imported = ProfileFiles.importProfile(privateRoot, in);
            }
            detail = "Profile imported into a separate save slot.";
            break;
        case EXPORT_PROFILE:
            exportProfile(profile, uri);
            detail = "Profile exported.";
            break;
        case IMPORT_EXCHANGE:
            importExchange(profile, uri);
            detail = "File copied to UserData/Import. Open Import in the neighbourhood to use them.";
            break;
        case EXPORT_EXCHANGE:
            Path source = null;
            for (Path candidate : ProfileFiles.exports(profile)) {
                if (profile.relativize(candidate).toString().equals(export)) source = candidate;
            }
            if (source == null) throw new IOException("The selected export is unavailable.");
            exportExchange(source, uri);
            detail = "Family or lot file exported.";
            break;
        case PATCH_IMPORT:
        case PATCH_OVERRIDE:
            patches = stagePatches(selected, request == PATCH_OVERRIDE);
            detail = "PIFFs staged for the next launch.";
            break;
        case INTRO_VIDEO:
        case INTRO_AUDIO:
            String filename = request == INTRO_VIDEO ? "intro.stv" : "intro.wav";
            Path engineCache = ProfileFiles.directory(cacheRoot, "engine");
            try (InputStream in = openInput(uri)) {
                long limit = request == INTRO_AUDIO ? 64L * 1024 * 1024 : ProfileFiles.DOCUMENT_LIMIT;
                ProfileFiles.copyDocument(in, engineCache, filename, limit, true);
            }
            detail = filename + " is ready for the next launch.";
            break;
        default:
            throw new IOException("Unknown document request.");
        }
        return new TransferState.Result(detail, imported, patches, request == PATCH_IMPORT);
    }

    private void importExchange(Path profile, Uri uri) throws IOException {
        if (!ProfileFiles.hasNeighbourhood(profile))
            throw new IOException("Open the game once to prepare the selected profile.");
        String name = documentName(uri);
        if (!ProfileFiles.exchangeName(name)) throw new IOException("Choose a family or lot export file.");
        try (InputStream in = openInput(uri)) {
            ProfileFiles.copyDocument(in, ProfileFiles.exchangeInbox(profile), name, ProfileFiles.DOCUMENT_LIMIT, false);
        }
    }

    private void exportProfile(Path profile, Uri tree) throws IOException {
        Path stage = Files.createTempFile(cacheRoot, "profile-export-", ".zip");
        try {
            try (OutputStream out = Files.newOutputStream(stage)) {
                ProfileFiles.exportProfile(profile, out);
            }
            publishExport(tree, "application/zip", "OpenDollhouse-profile.zip", stage,
                    Files.size(stage));
        } finally {
            Files.deleteIfExists(stage);
        }
    }

    private void exportExchange(Path source, Uri tree) throws IOException {
        long size = Files.size(source);
        if (size == 0 || size > ProfileFiles.DOCUMENT_LIMIT)
            throw new IOException("The selected export is empty or exceeds its size limit.");
        publishExport(tree, "application/octet-stream", source.getFileName().toString(), source, size);
    }

    private void publishExport(Uri tree, String mime, String name, Path source, long size) throws IOException {
        requireContentUri(tree);
        Uri folder = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree));
        int extension = name.lastIndexOf('.');
        String stem = name.substring(0, extension);
        int end = stem.offsetByCodePoints(0, Math.min(stem.codePointCount(0, stem.length()), 50));
        String unique = stem.substring(0, end) + "-" + java.util.UUID.randomUUID() + name.substring(extension);
        // Create a new child. Never open a caller-selected file for overwrite.
        Uri created = DocumentsContract.createDocument(resolver, folder, mime, unique);
        if (created == null) throw new IOException("Cannot create an export in the selected folder.");
        try {
            MessageDigest written = sha256();
            try (InputStream in = new DigestInputStream(Files.newInputStream(source), written);
                 OutputStream out = openOutput(created)) {
                if (ProfileFiles.copy(in, out, size) != size)
                    throw new IOException("The export ended before all data was written.");
            }
            MessageDigest stored = sha256();
            try (InputStream in = openInput(created)) {
                byte[] bytes = new byte[64 * 1024];
                long remaining = size;
                for (int read; (read = in.read(bytes)) != -1;) {
                    if (read > remaining) throw new IOException("The exported file has extra data.");
                    stored.update(bytes, 0, read);
                    remaining -= read;
                }
                if (remaining != 0 || !Arrays.equals(written.digest(), stored.digest()))
                    throw new IOException("The provider did not preserve the exported file.");
            }
        } catch (IOException | RuntimeException error) {
            try {
                if (!DocumentsContract.deleteDocument(resolver, created))
                    throw new IOException("The provider did not remove the incomplete file.");
            } catch (IOException | RuntimeException cleanup) {
                error.addSuppressed(cleanup);
                String incompleteName = unique;
                try {
                    incompleteName = documentName(created);
                } catch (IOException | RuntimeException lookup) {
                    error.addSuppressed(lookup);
                }
                throw new IOException("Export failed. The provider may have left an incomplete new file: " + incompleteName, error);
            }
            throw error;
        }
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException unavailable) {
            throw new AssertionError(unavailable);
        }
    }

    private String stagePatches(List<Uri> selected, boolean tree) throws IOException {
        if (selected.size() > 256) throw new IOException("Select at most 256 PIFF files at once.");
        Path base = ProfileFiles.directory(cacheRoot, "startup-patches");
        Path stage = Files.createDirectory(base.resolve("patch-" + java.util.UUID.randomUUID()));
        boolean complete = false;
        try {
            PatchBudget budget = new PatchBudget();
            if (tree) {
                Uri root = selected.get(0);
                requireContentUri(root);
                copyPatchTree(root, DocumentsContract.getTreeDocumentId(root), stage, 0, budget);
            } else {
                for (Uri uri : selected) writePatch(uri, stage, documentName(uri), budget);
            }
            if (budget.files == 0) throw new IOException("No .piff files were selected.");
            complete = true;
            return stage.getFileName().toString();
        } finally {
            if (!complete) ProfileFiles.deleteStage(stage);
        }
    }

    private static final class PatchBudget {
        final Set<String> directories = new HashSet<>();
        int entries, files;
        long remaining = ProfileFiles.DOCUMENT_LIMIT;
    }

    private void copyPatchTree(Uri tree, String id, Path destination, int depth, PatchBudget budget)
            throws IOException {
        if (depth >= 32 || !budget.directories.add(id))
            throw new IOException("The PIFF directory is too deeply nested or references itself.");
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, id);
        String[] columns = {DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE};
        try (Cursor contents = resolver.query(children, columns, null, null, null)) {
            if (contents == null) throw new IOException("Cannot read the selected PIFF directory.");
            while (contents.moveToNext()) {
                if (++budget.entries > 50000) throw new IOException("The PIFF directory has too many children.");
                String child = contents.getString(0);
                String name = ProfileFiles.safeName(contents.getString(1));
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(contents.getString(2))) {
                    Path folder = ProfileFiles.directory(destination, name);
                    copyPatchTree(tree, child, folder, depth + 1, budget);
                } else if (name.toLowerCase(Locale.ROOT).endsWith(".piff")) {
                    writePatch(DocumentsContract.buildDocumentUriUsingTree(tree, child), destination, name, budget);
                }
            }
        }
    }

    private void writePatch(Uri uri, Path destination, String name, PatchBudget budget) throws IOException {
        if (!name.toLowerCase(Locale.ROOT).endsWith(".piff")) throw new IOException("Choose .piff files.");
        if (++budget.files > 256) throw new IOException("Select at most 256 PIFF files at once.");
        try (InputStream in = openInput(uri)) {
            budget.remaining -= ProfileFiles.copyDocument(in, destination, name, budget.remaining, false);
        }
    }

    private String documentName(Uri uri) throws IOException {
        requireContentUri(uri);
        try (Cursor result = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (result == null || !result.moveToFirst()) throw new IOException("The document has no file name.");
            return ProfileFiles.safeName(result.getString(0));
        }
    }

    private void requireContentUri(Uri uri) throws IOException {
        if (uri == null || !"content".equals(uri.getScheme())) throw new IOException("Choose a document from the system picker.");
    }

    private InputStream openInput(Uri uri) throws IOException {
        requireContentUri(uri);
        InputStream in = resolver.openInputStream(uri);
        if (in == null) throw new IOException("The selected document is unavailable.");
        return in;
    }

    private OutputStream openOutput(Uri uri) throws IOException {
        requireContentUri(uri);
        OutputStream out = resolver.openOutputStream(uri, "wt");
        if (out == null) throw new IOException("Cannot write the selected document.");
        return out;
    }
}
