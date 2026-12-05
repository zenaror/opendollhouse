// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.StandardCopyOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.UUID;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** Private save roots and the file operations behind the Android system picker. */
final class ProfileFiles {
    static final String DEFAULT = "default";
    static final long PROFILE_LIMIT = 4L * 1024 * 1024 * 1024;
    static final long DOCUMENT_LIMIT = 512L * 1024 * 1024;
    private static final LinkOption NO_LINKS = LinkOption.NOFOLLOW_LINKS;
    private static final int ENTRY_LIMIT = 50000;

    static Path profile(Path privateRoot, String id) throws IOException {
        if (id == null || DEFAULT.equals(id)) return privateRoot.resolve("saves");
        if (!id.matches("[0-9]{13}-[0-9a-f]{8}")) throw new IOException("Invalid profile selection.");
        Path root = privateRoot.resolve("profiles");
        Path path = root.resolve(id);
        if (!Files.isDirectory(root, NO_LINKS) || !Files.isDirectory(path, NO_LINKS))
            throw new IOException("Selected profile is unavailable.");
        return path;
    }

    static List<String> profiles(Path privateRoot) throws IOException {
        List<String> result = new ArrayList<>();
        Path root = privateRoot.resolve("profiles");
        if (Files.isDirectory(root, NO_LINKS)) {
            try (java.nio.file.DirectoryStream<Path> stream = Files.newDirectoryStream(root)) {
                for (Path child : stream) {
                    String id = child.getFileName().toString();
                    if (id.matches("[0-9]{13}-[0-9a-f]{8}") && Files.isDirectory(child, NO_LINKS)) result.add(id);
                }
            }
        }
        result.sort(Collections.reverseOrder());
        result.add(0, DEFAULT);
        return result;
    }

    static Path directory(Path parent, String name) throws IOException {
        Path path = parent.resolve(safeName(name));
        if (!Files.exists(path, NO_LINKS)) {
            Files.createDirectory(path);
        }
        if (!Files.isDirectory(path, NO_LINKS)) throw new IOException("Unsafe directory: " + name);
        return path;
    }

    static String safeName(String name) throws IOException {
        if (name == null || name.isEmpty() || name.equals(".") || name.equals("..") ||
                name.length() > 255 || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0 || name.indexOf(':') >= 0 ||
                name.chars().anyMatch(c -> c < 32 || c == 127))
            throw new IOException("Unsafe file name.");
        return name;
    }

    static boolean exchangeName(String name) {
        return name.toLowerCase(Locale.ROOT).matches(".+\\.(fam|mtf|rdt|cmt|dtl|vil|stl|mtl)");
    }

    static boolean hasNeighbourhood(Path root) {
        if (!Files.isDirectory(root, NO_LINKS)) return false;
        for (int i = 1; i <= 8; i++) {
            Path dir = root.resolve(i == 1 ? "UserData" : "UserData" + i);
            if (!Files.isDirectory(dir, NO_LINKS)) continue;
            for (String name : new String[]{"Neighborhood.iff", "Neighborhood.iff.new", "Neighborhood.iff.tmp", "Neighborhood.iff.bak"}) {
                if (Files.isRegularFile(dir.resolve(name), NO_LINKS)) return true;
            }
        }
        return false;
    }

    static boolean gameDataAvailable(Path install) {
        // Bootstrap determines whether a neighbourhood needs installation seeds.
        return install != null && Files.isDirectory(install.resolve("GameData"));
    }

    static List<Path> exports(Path profile) throws IOException {
        List<Path> result = new ArrayList<>();
        if (!Files.isDirectory(profile, NO_LINKS)) return result;
        for (int i = 0; i <= 8; i++) {
            Path group = i == 0 ? profile : profile.resolve(i == 1 ? "UserData" : "UserData" + i);
            Path folder = group.resolve("Export");
            if (!Files.isDirectory(group, NO_LINKS) || !Files.isDirectory(folder, NO_LINKS)) continue;
            try (java.nio.file.DirectoryStream<Path> stream = Files.newDirectoryStream(folder)) {
                for (Path child : stream) {
                    if (Files.isRegularFile(child, NO_LINKS) && exchangeName(child.getFileName().toString()))
                        result.add(child);
                }
            }
        }
        Collections.sort(result);
        return result;
    }

    static long copy(InputStream source, OutputStream destination, long remaining) throws IOException {
        byte[] buffer = new byte[64 * 1024];
        long written = 0;
        for (int count; (count = source.read(buffer)) != -1;) {
            if (count > remaining - written) throw new IOException("Selected data exceeds its size limit.");
            destination.write(buffer, 0, count);
            written += count;
        }
        return written;
    }

    static long copyDocument(InputStream source, Path directory, String name, long limit, boolean replace)
            throws IOException {
        Path target = directory.resolve(safeName(name));
        if (replace && Files.exists(target, NO_LINKS) && !Files.isRegularFile(target, NO_LINKS))
            throw new IOException("The destination is unavailable.");
        Path temp = Files.createTempFile(directory, ".incoming-", null);
        try {
            long count;
            try (OutputStream out = Files.newOutputStream(temp)) {
                count = copy(source, out, limit);
                if (count == 0) throw new IOException("Selected file is empty.");
            }
            if (replace) Files.move(temp, target, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            else Files.move(temp, target);
            return count;
        } finally {
            Files.deleteIfExists(temp);
        }
    }

    static String importProfile(Path privateRoot, InputStream source) throws IOException {
        Path profiles = directory(privateRoot, "profiles");
        Path stage = Files.createTempDirectory(profiles, ".incoming-");
        try {
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(source))) {
                Set<String> names = new HashSet<>();
                long remaining = PROFILE_LIMIT;
                for (ZipEntry entry; (entry = zip.getNextEntry()) != null; zip.closeEntry()) {
                    String name = entry.getName();
                    if (entry.isDirectory() && name.endsWith("/")) name = name.substring(0, name.length() - 1);
                    String[] parts = name.split("/", -1);
                    if (parts.length > 32 || names.size() >= ENTRY_LIMIT || !names.add(name.toLowerCase(Locale.ROOT)))
                        throw new IOException("Too many paths or duplicate paths in profile ZIP.");
                    Path output = stage;
                    for (int i = 0; i < parts.length - 1; i++) output = directory(output, parts[i]);
                    String filename = safeName(parts[parts.length - 1]);
                    if (entry.isDirectory()) {
                        if (zip.read() != -1) throw new IOException("Directory contains unexpected data.");
                        directory(output, filename);
                    } else {
                        try (OutputStream out = Files.newOutputStream(output.resolve(filename),
                                java.nio.file.StandardOpenOption.CREATE_NEW, java.nio.file.StandardOpenOption.WRITE)) {
                            remaining -= copy(zip, out, remaining);
                        }
                    }
                }
            }
            if (!hasNeighbourhood(stage))
                throw new IOException("Profile ZIP must contain its UserData folders at the top level.");
            String id = System.currentTimeMillis() + "-" + UUID.randomUUID().toString().substring(0, 8);
            Files.move(stage, profiles.resolve(id));
            return id;
        } finally {
            deleteStage(stage);
        }
    }

    static void exportProfile(Path profile, OutputStream destination) throws IOException {
        if (!hasNeighbourhood(profile)) throw new IOException("No saved neighbourhood in this profile.");
        try (ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(destination))) {
            Files.walkFileTree(profile, new SimpleFileVisitor<Path>() {
                long remaining = PROFILE_LIMIT;
                int entries = 0;
                @Override public FileVisitResult preVisitDirectory(Path path, BasicFileAttributes attrs)
                        throws IOException {
                    if (!path.equals(profile)) entry(path, true);
                    return FileVisitResult.CONTINUE;
                }
                @Override public FileVisitResult visitFile(Path path, BasicFileAttributes attrs) throws IOException {
                    if (attrs.isRegularFile()) {
                        entry(path, false);
                        try (InputStream input = Files.newInputStream(path)) {
                            remaining -= copy(input, zip, remaining);
                        }
                        zip.closeEntry();
                    }
                    return FileVisitResult.CONTINUE;
                }
                private void entry(Path path, boolean directory) throws IOException {
                    Path relative = profile.relativize(path);
                    if (++entries > ENTRY_LIMIT || relative.getNameCount() > 32)
                        throw new IOException("Profile exceeds the ZIP compatibility limits.");
                    for (Path part : relative) safeName(part.toString());
                    zip.putNextEntry(new ZipEntry(relative.toString() + (directory ? "/" : "")));
                    if (directory) zip.closeEntry();
                }
            });
        }
    }

    static void deleteStage(Path stage) throws IOException {
        if (!Files.exists(stage, NO_LINKS)) return;
        Files.walkFileTree(stage, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path path, BasicFileAttributes attrs) throws IOException {
                Files.delete(path);
                return FileVisitResult.CONTINUE;
            }
            @Override public FileVisitResult postVisitDirectory(Path path, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(path);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private ProfileFiles() {}
}
