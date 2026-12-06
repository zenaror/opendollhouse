// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.file.DirectoryStream;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;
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
    private static final int NEIGHBOURHOOD_COUNT = 10; // UserDataSetup::MaxNeighbourhoods
    private static final AtomicBoolean EXPORT_BUSY = new AtomicBoolean();
    private static final AtomicBoolean DOCUMENT_BUSY = new AtomicBoolean();
    private static final String DOCUMENT_STAGES = ".document-transfers";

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

    private static Path existingExchangeDirectory(Path parent, String name) throws IOException {
        Path exact = parent.resolve(name);
        if (Files.exists(exact, NO_LINKS)) return exact;
        Path first = null;
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(parent)) {
            for (Path entry : entries) {
                String candidate = entry.getFileName().toString();
                if (candidate.toLowerCase(Locale.ROOT).equals(name.toLowerCase(Locale.ROOT)) &&
                        (first == null || candidate.compareTo(first.getFileName().toString()) < 0))
                    first = entry;
            }
        }
        return first;
    }

    static Path exchangeInbox(Path profile) throws IOException {
        Path user = existingExchangeDirectory(profile, "UserData");
        if (user == null) user = directory(profile, "UserData");
        if (!Files.isDirectory(user, NO_LINKS)) throw new IOException("Unsafe directory: UserData");
        Path inbox = existingExchangeDirectory(user, "Import");
        if (inbox == null) return directory(user, "Import");
        if (!Files.isDirectory(inbox, NO_LINKS)) throw new IOException("Unsafe directory: Import");
        return inbox;
    }

    private static String userDataName(int neighbourhood) {
        return neighbourhood == 1 ? "UserData" : "UserData" + neighbourhood;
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

    static String copyExchangeDocument(InputStream source, Path inbox, String name, Path stage) throws IOException {
        Set<String> occupied = new HashSet<>();
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(inbox)) {
            for (Path entry : entries) reserveExchangeName(occupied, entry);
        }
        String queued = availableExchangeName(name, occupied);
        copyDocument(source, inbox, queued, DOCUMENT_LIMIT, false, stage);
        return queued;
    }

    private static void reserveExchangeName(Set<String> occupied, Path entry) {
        String folded = entry.getFileName().toString().toLowerCase(Locale.ROOT);
        occupied.add(folded);
        // The engine can keep a claimed import for retry in <archive>.importing[-N].
        int claim = folded.lastIndexOf(".importing");
        if (claim > 0 && Files.isDirectory(entry, NO_LINKS) &&
                folded.substring(claim).matches("\\.importing(-[0-9]+)?"))
            occupied.add(folded.substring(0, claim));
    }

    private static String availableExchangeName(String name, Set<String> occupied) {
        if (!occupied.contains(name.toLowerCase(Locale.ROOT))) return name;
        int extension = name.lastIndexOf('.');
        int stemEnd = name.offsetByCodePoints(0, Math.min(50, name.codePointCount(0, extension)));
        String stem = name.substring(0, stemEnd);
        String suffix = name.substring(extension);
        int copy = 2;
        String candidate;
        do {
            candidate = stem + "-" + copy++ + suffix;
        } while (occupied.contains(candidate.toLowerCase(Locale.ROOT)));
        return candidate;
    }

    static boolean hasNeighbourhood(Path root) {
        if (!Files.isDirectory(root, NO_LINKS)) return false;
        for (int i = 1; i <= NEIGHBOURHOOD_COUNT; i++) {
            Path dir = root.resolve(userDataName(i));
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
        for (int i = 0; i <= NEIGHBOURHOOD_COUNT; i++) {
            Path group = i == 0 ? profile : existingExchangeDirectory(profile, userDataName(i));
            if (group == null || !Files.isDirectory(group, NO_LINKS)) continue;
            Path folder = existingExchangeDirectory(group, "Export");
            if (folder == null || !Files.isDirectory(folder, NO_LINKS)) continue;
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
        return copyDocument(source, directory, name, limit, replace, directory);
    }

    static long copyDocument(InputStream source, Path directory, String name, long limit, boolean replace, Path stage)
            throws IOException {
        Path target = directory.resolve(safeName(name));
        if (replace && Files.exists(target, NO_LINKS) && !Files.isRegularFile(target, NO_LINKS))
            throw new IOException("The destination is unavailable.");
        Path temp = Files.createTempFile(stage, ".incoming-", null);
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

    interface DocumentStage<T> {
        T use(Path workspace) throws IOException;
    }

    static <T> T stageDocument(Path privateRoot, DocumentStage<T> action) throws IOException {
        if (!DOCUMENT_BUSY.compareAndSet(false, true)) throw new IOException("A document transfer is already in progress.");
        try (FileChannel channel = openLock(privateRoot.resolve(".document-transfer.lock"));
             FileLock lock = tryLock(channel)) {
            if (lock == null) throw new IOException("A document transfer is already in progress.");
            // Under the app's files directory, outside all save roots and on
            // the same internal volume as the save and cache destinations.
            Path base = directory(privateRoot, DOCUMENT_STAGES);
            recoverDocumentStagesLocked(base);
            Path stage = Files.createTempDirectory(base, "copy-");
            try {
                return action.use(stage);
            } finally {
                deleteStage(stage);
            }
        } finally {
            DOCUMENT_BUSY.set(false);
        }
    }

    static void recoverDocumentStages(Path privateRoot) throws IOException {
        Path base = privateRoot.resolve(DOCUMENT_STAGES);
        if (!Files.isDirectory(base, NO_LINKS) || !DOCUMENT_BUSY.compareAndSet(false, true)) return;
        try (FileChannel channel = openLock(privateRoot.resolve(".document-transfer.lock"));
             FileLock lock = tryLock(channel)) {
            if (lock != null) recoverDocumentStagesLocked(base);
        } finally {
            DOCUMENT_BUSY.set(false);
        }
    }

    private static void recoverDocumentStagesLocked(Path base) throws IOException {
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(base, "copy-*")) {
            for (Path entry : entries) {
                if (entry.getFileName().toString().matches("copy-[0-9]+") && Files.isDirectory(entry, NO_LINKS))
                    deleteStage(entry);
            }
        }
    }

    static synchronized String importProfile(Path privateRoot, InputStream source) throws IOException {
        Path profiles = directory(privateRoot, "profiles");
        try (FileChannel channel = openLock(profiles.resolve(".import.lock")); FileLock lock = tryLock(channel)) {
            if (lock == null) throw new IOException("A profile import is already in progress.");
            recoverImportsLocked(profiles);
            return importProfileLocked(profiles, source);
        }
    }

    static synchronized void recoverImports(Path privateRoot) throws IOException {
        Path profiles = privateRoot.resolve("profiles");
        if (!Files.isDirectory(profiles, NO_LINKS)) return;
        try (FileChannel channel = openLock(profiles.resolve(".import.lock")); FileLock lock = tryLock(channel)) {
            if (lock != null) recoverImportsLocked(profiles);
        }
    }

    private static FileChannel openLock(Path path) throws IOException {
        return FileChannel.open(path, StandardOpenOption.CREATE, StandardOpenOption.WRITE, NO_LINKS);
    }

    private static FileLock tryLock(FileChannel channel) throws IOException {
        try {
            return channel.tryLock();
        } catch (OverlappingFileLockException busy) {
            return null;
        }
    }

    private static void recoverImportsLocked(Path profiles) throws IOException {
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(profiles, ".incoming-*")) {
            for (Path entry : entries) {
                if (entry.getFileName().toString().matches("\\.incoming-[0-9]+") && Files.isDirectory(entry, NO_LINKS))
                    deleteStage(entry);
            }
        }
    }

    private static String importProfileLocked(Path profiles, InputStream source) throws IOException {
        Path stage = Files.createTempDirectory(profiles, ".incoming-");
        try {
            Map<Path, Path> exchangeAliases = new LinkedHashMap<>();
            ZipEndInput bytes = new ZipEndInput(new BufferedInputStream(source));
            try (ZipInputStream zip = new ZipInputStream(bytes)) {
                Set<String> names = new HashSet<>();
                Map<String, String> spellings = new HashMap<>();
                long remaining = PROFILE_LIMIT;
                for (ZipEntry entry; (entry = zip.getNextEntry()) != null; zip.closeEntry()) {
                    String name = entry.getName();
                    if (entry.isDirectory() && name.endsWith("/")) name = name.substring(0, name.length() - 1);
                    String[] parts = name.split("/", -1);
                    if (parts.length > 32 || names.size() >= ENTRY_LIMIT || !names.add(name))
                        throw new IOException("Too many paths or duplicate paths in profile ZIP.");
                    Path output = stage;
                    boolean alias = false;
                    StringBuilder relative = new StringBuilder();
                    for (int i = 0; i < parts.length; i++) {
                        String part = safeName(parts[i]);
                        if (i != 0) relative.append('/');
                        String spelling = relative.append(part).toString();
                        String previous = spellings.putIfAbsent(spelling.toLowerCase(Locale.ROOT), spelling);
                        if (previous != null && !previous.equals(spelling)) {
                            alias = i == parts.length - 1 && !entry.isDirectory() && exchangeName(part) &&
                                    managedExchangeInbox(stage.relativize(output)) &&
                                    Files.isRegularFile(stage.resolve(previous), NO_LINKS);
                            if (!alias) throw new IOException("Too many paths or case-ambiguous paths in profile ZIP.");
                        }
                        if (spellings.size() > ENTRY_LIMIT)
                            throw new IOException("Too many paths or case-ambiguous paths in profile ZIP.");
                        if (i + 1 < parts.length || entry.isDirectory()) output = directory(output, part);
                        else output = output.resolve(part);
                    }
                    if (entry.isDirectory()) {
                        if (zip.read() != -1) throw new IOException("Directory contains unexpected data.");
                    } else if (alias) {
                        // Wait for the complete archive before reserving a suffix. A later
                        // entry may already own that name even if the staged inbox does not.
                        Path temp = Files.createTempFile(stage, ".exchange-alias-", ".tmp");
                        exchangeAliases.put(output, temp);
                        try (OutputStream out = Files.newOutputStream(temp, StandardOpenOption.WRITE)) {
                            remaining -= copy(zip, out, remaining);
                        }
                    } else {
                        try (OutputStream out = Files.newOutputStream(output,
                                java.nio.file.StandardOpenOption.CREATE_NEW, java.nio.file.StandardOpenOption.WRITE)) {
                            remaining -= copy(zip, out, remaining);
                        }
                    }
                }
                bytes.requireCompleteArchive(names.size());
            }
            if (!hasNeighbourhood(stage))
                throw new IOException("Profile ZIP must contain its UserData folders at the top level.");
            restoreExchangeAliases(exchangeAliases);
            String id = System.currentTimeMillis() + "-" + UUID.randomUUID().toString().substring(0, 8);
            Files.move(stage, profiles.resolve(id));
            return id;
        } finally {
            deleteStage(stage);
        }
    }

    private static void restoreExchangeAliases(Map<Path, Path> aliases) throws IOException {
        Map<Path, Set<String>> inboxNames = new HashMap<>();
        for (Map.Entry<Path, Path> alias : aliases.entrySet()) {
            Path original = alias.getKey();
            Path inbox = original.getParent();
            Set<String> occupied = inboxNames.get(inbox);
            if (occupied == null) {
                occupied = new HashSet<>();
                try (DirectoryStream<Path> entries = Files.newDirectoryStream(inbox)) {
                    for (Path entry : entries) reserveExchangeName(occupied, entry);
                }
                inboxNames.put(inbox, occupied);
            }
            String name = availableExchangeName(original.getFileName().toString(), occupied);
            Files.move(alias.getValue(), inbox.resolve(name));
            occupied.add(name.toLowerCase(Locale.ROOT));
        }
    }

    /** ZipInputStream validates local entries, but EOF between two entries is also a normal end. */
    private static final class ZipEndInput extends FilterInputStream {
        private static final int END = 22, LOCATOR = 20, ZIP64_END = 56;
        private final byte[] tail = new byte[0xffff + END + LOCATOR + ZIP64_END];
        private int next;
        private long length;

        ZipEndInput(InputStream source) {
            super(source);
        }

        @Override public int read() throws IOException {
            int value = in.read();
            if (value >= 0) {
                tail[next] = (byte) value;
                next = (next + 1) % tail.length;
                length++;
            }
            return value;
        }

        @Override public int read(byte[] bytes, int offset, int size) throws IOException {
            int read = in.read(bytes, offset, size);
            if (read <= 0) return read;
            int keep = Math.min(read, tail.length);
            int first = Math.min(keep, tail.length - next);
            System.arraycopy(bytes, offset + read - keep, tail, next, first);
            System.arraycopy(bytes, offset + read - keep + first, tail, 0, keep - first);
            next = (next + keep) % tail.length;
            length += read;
            return read;
        }

        void requireCompleteArchive(int entries) throws IOException {
            byte[] block = new byte[8192];
            long remaining = (46L + 3L * 0xffff) * entries + tail.length;
            for (int read; (read = read(block, 0, block.length)) != -1;) {
                if ((remaining -= read) < 0) throw new IOException("Profile ZIP directory is too large.");
            }
            int size = (int) Math.min(tail.length, length);
            ByteBuffer ordered = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
            int start = (next + tail.length - size) % tail.length;
            int first = Math.min(size, tail.length - start);
            ordered.put(tail, start, first).put(tail, 0, size - first);
            for (int end = size - END; end >= Math.max(0, size - END - 0xffff); --end) {
                if (ordered.getInt(end) == 0x06054b50 &&
                        Short.toUnsignedInt(ordered.getShort(end + 20)) == size - end - END &&
                        completeDirectory(ordered, length - size, end, entries)) return;
            }
            throw new IOException("Profile ZIP has an incomplete or invalid central directory.");
        }

        private static boolean completeDirectory(ByteBuffer tail, long base, int end, int entries) {
            if (tail.getInt(end + 4) != 0) return false; // multi-volume archives
            int diskCount = Short.toUnsignedInt(tail.getShort(end + 8));
            int count = Short.toUnsignedInt(tail.getShort(end + 10));
            long size = Integer.toUnsignedLong(tail.getInt(end + 12));
            long offset = Integer.toUnsignedLong(tail.getInt(end + 16));
            long directoryEnd = base + end;
            if (diskCount == entries && count == entries && size != 0xffffffffL && offset != 0xffffffffL &&
                    directoryExtent(offset, size, directoryEnd, entries)) return true;

            // ZIP64 writers can leave the ordinary fields populated when the
            // directory fits in them. Verify both records when both exist.
            int locator = end - LOCATOR;
            if (locator < 0 || tail.getInt(locator) != 0x07064b50 || tail.getInt(locator + 4) != 0 ||
                    tail.getInt(locator + 16) != 1) return false;
            long record = tail.getLong(locator + 8);
            if (record < base || record - base > locator - ZIP64_END) return false;
            int start = (int) (record - base);
            if (tail.getInt(start) != 0x06064b50 || tail.getLong(start + 4) != locator - start - 12L ||
                    tail.getLong(start + 16) != 0 || tail.getLong(start + 24) != entries ||
                    tail.getLong(start + 32) != entries || (diskCount != 0xffff && diskCount != entries) ||
                    (count != 0xffff && count != entries)) return false;
            long zip64Size = tail.getLong(start + 40);
            long zip64Offset = tail.getLong(start + 48);
            return (size == 0xffffffffL || size == zip64Size) &&
                    (offset == 0xffffffffL || offset == zip64Offset) &&
                    directoryExtent(zip64Offset, zip64Size, record, entries);
        }

        private static boolean directoryExtent(long offset, long size, long end, int entries) {
            return offset >= 0 && offset <= end && size >= 46L * entries && size == end - offset;
        }
    }

    interface ExportPublisher {
        String publish(Path archive, long size) throws IOException;
    }

    static String stageExport(Path privateRoot, Path cacheRoot, Path profile, ExportPublisher publisher) throws IOException {
        if (!EXPORT_BUSY.compareAndSet(false, true)) throw new IOException("A profile export is already in progress.");
        try (FileChannel channel = openLock(privateRoot.resolve(".profile-export.lock"));
             FileLock lock = tryLock(channel)) {
            if (lock == null) throw new IOException("A profile export is already in progress.");
            recoverExportsLocked(cacheRoot);
            Path stage = Files.createTempFile(cacheRoot, "profile-export-", ".zip");
            try {
                try (OutputStream out = Files.newOutputStream(stage)) {
                    exportProfile(profile, out);
                }
                return publisher.publish(stage, Files.size(stage));
            } finally {
                Files.deleteIfExists(stage);
            }
        } finally {
            EXPORT_BUSY.set(false);
        }
    }

    static void recoverExports(Path privateRoot, Path cacheRoot) throws IOException {
        if (!Files.isDirectory(cacheRoot, NO_LINKS) || !EXPORT_BUSY.compareAndSet(false, true)) return;
        // Keep the lock out of the cache so OS eviction cannot replace its inode.
        // The in-process guard also keeps a second channel from dropping the process's file lock.
        try (FileChannel channel = openLock(privateRoot.resolve(".profile-export.lock"));
             FileLock lock = tryLock(channel)) {
            if (lock != null) recoverExportsLocked(cacheRoot);
        } finally {
            EXPORT_BUSY.set(false);
        }
    }

    private static void recoverExportsLocked(Path cacheRoot) throws IOException {
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(cacheRoot, "profile-export-*.zip")) {
            for (Path entry : entries) {
                if (entry.getFileName().toString().matches("profile-export-[0-9]+\\.zip") &&
                        Files.isRegularFile(entry, NO_LINKS)) Files.deleteIfExists(entry);
            }
        }
    }

    private static boolean managedExchangeInbox(Path relative) {
        return relative.getNameCount() == 2 &&
                relative.getName(0).toString().toLowerCase(Locale.ROOT).matches("userdata([2-9]|10)?") &&
                relative.getName(1).toString().equalsIgnoreCase("Import");
    }

    private static boolean legacyExchangeStage(Path relative) {
        // Older launchers staged a partial copy next to the inbox target.
        // Keep ambiguous files on disk, but do not move this reserved
        // intermediate format into another save profile.
        if (relative.getNameCount() != 3) return false;
        String name = relative.getFileName().toString();
        return name.startsWith(".incoming-") && managedExchangeInbox(relative.getParent()) &&
                name.matches("\\.incoming-[0-9]+\\.tmp");
    }

    private static Map<String, String> exchangeArchiveAliases(Path directory) throws IOException {
        // Older launchers could queue names that differ only by case. Give only
        // those direct exchange files distinct names inside the ZIP.
        Set<String> occupied = new HashSet<>();
        Set<String> otherEntries = new HashSet<>();
        List<String> imports = new ArrayList<>();
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(directory)) {
            int count = 0;
            for (Path entry : entries) {
                if (++count > ENTRY_LIMIT) throw new IOException("Profile exceeds the ZIP compatibility limits.");
                String name = entry.getFileName().toString();
                reserveExchangeName(occupied, entry);
                if (Files.isRegularFile(entry, NO_LINKS) && exchangeName(name)) imports.add(safeName(name));
                else otherEntries.add(name.toLowerCase(Locale.ROOT));
            }
        }
        Collections.sort(imports);
        Map<String, String> aliases = new HashMap<>();
        Set<String> seen = new HashSet<>();
        for (String name : imports) {
            String folded = name.toLowerCase(Locale.ROOT);
            if (otherEntries.contains(folded) || seen.add(folded)) continue;
            String alias = availableExchangeName(name, occupied);
            occupied.add(alias.toLowerCase(Locale.ROOT));
            aliases.put(name, alias);
        }
        return aliases;
    }

    static void exportProfile(Path profile, OutputStream destination) throws IOException {
        if (!hasNeighbourhood(profile)) throw new IOException("No saved neighbourhood in this profile.");
        try (ZipOutputStream zip = new ZipOutputStream(new BufferedOutputStream(destination))) {
            Files.walkFileTree(profile, new SimpleFileVisitor<Path>() {
                long remaining = PROFILE_LIMIT;
                int entries = 0;
                final Set<String> names = new HashSet<>();
                Path inbox;
                Map<String, String> aliases = Collections.emptyMap();
                @Override public FileVisitResult preVisitDirectory(Path path, BasicFileAttributes attrs)
                        throws IOException {
                    if (!path.equals(profile)) {
                        Path relative = profile.relativize(path);
                        entry(relative, true);
                        if (managedExchangeInbox(relative)) {
                            inbox = path;
                            aliases = exchangeArchiveAliases(path);
                        }
                    }
                    return FileVisitResult.CONTINUE;
                }
                @Override public FileVisitResult visitFile(Path path, BasicFileAttributes attrs) throws IOException {
                    Path relative = profile.relativize(path);
                    if (attrs.isRegularFile() && !legacyExchangeStage(relative)) {
                        if (path.getParent().equals(inbox)) {
                            String alias = aliases.get(path.getFileName().toString());
                            if (alias != null) relative = relative.resolveSibling(alias);
                        }
                        entry(relative, false);
                        try (InputStream input = Files.newInputStream(path)) {
                            remaining -= copy(input, zip, remaining);
                        }
                        zip.closeEntry();
                    }
                    return FileVisitResult.CONTINUE;
                }
                @Override public FileVisitResult postVisitDirectory(Path path, IOException error) throws IOException {
                    if (error != null) throw error;
                    if (path.equals(inbox)) {
                        inbox = null;
                        aliases = Collections.emptyMap();
                    }
                    return FileVisitResult.CONTINUE;
                }
                private void entry(Path relative, boolean directory) throws IOException {
                    if (++entries > ENTRY_LIMIT || relative.getNameCount() > 32)
                        throw new IOException("Profile exceeds the ZIP compatibility limits.");
                    for (Path part : relative) safeName(part.toString());
                    String name = relative.toString();
                    if (!names.add(name.toLowerCase(Locale.ROOT)))
                        throw new IOException("Profile contains paths that differ only in case: " + name);
                    zip.putNextEntry(new ZipEntry(name + (directory ? "/" : "")));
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
