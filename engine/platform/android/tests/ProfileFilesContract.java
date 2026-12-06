// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.HashSet;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Run on a host JVM. This checks the same directory and ZIP methods used on Android. */
public final class ProfileFilesContract {
    private static void check(boolean condition, String reason) {
        if (!condition) throw new AssertionError(reason);
    }

    private static byte[] zip(String... names) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(bytes)) {
            for (String name : names) {
                zip.putNextEntry(new ZipEntry(name));
                zip.write(37);
                zip.closeEntry();
            }
        }
        return bytes.toByteArray();
    }

    private static byte[] withZip64Directory(byte[] original) {
        int end = original.length - 22; // zip() emits no archive comment.
        ByteBuffer legacy = ByteBuffer.wrap(original).order(ByteOrder.LITTLE_ENDIAN);
        check(legacy.getInt(end) == 0x06054b50, "test ZIP has an ordinary directory record");
        int entries = Short.toUnsignedInt(legacy.getShort(end + 10));
        long size = Integer.toUnsignedLong(legacy.getInt(end + 12));
        long offset = Integer.toUnsignedLong(legacy.getInt(end + 16));
        ByteBuffer archive = ByteBuffer.allocate(original.length + 76).order(ByteOrder.LITTLE_ENDIAN);
        archive.put(original, 0, end);
        archive.putInt(0x06064b50).putLong(44).putShort((short)45).putShort((short)45);
        archive.putInt(0).putInt(0).putLong(entries).putLong(entries).putLong(size).putLong(offset);
        archive.putInt(0x07064b50).putInt(0).putLong(end).putInt(1);
        archive.put(original, end, 22);
        return archive.array();
    }

    private interface Action { void run() throws IOException; }
    private static void rejects(Action action, String reason) throws IOException {
        try {
            action.run();
        } catch (IOException expected) {
            return;
        }
        throw new AssertionError(reason);
    }

    public static void main(String[] args) throws IOException, InterruptedException {
        Path root = Files.createDirectory(Paths.get(args[0]));
        Path original = ProfileFiles.directory(root, "saves");
        Path user = ProfileFiles.directory(original, "UserData");
        Path house = user.resolve("Neighborhood.iff");
        Files.write(house, new byte[]{42});
        Path exports = ProfileFiles.directory(user, "Export");
        Files.write(exports.resolve("Family.fam"), new byte[]{43});
        Files.write(exports.resolve("House.rdt"), new byte[]{44});
        Files.write(exports.resolve("Sidecar.srf"), new byte[]{45});
        Path outside = root.resolve("outside.iff");
        Files.write(outside, new byte[]{46});
        Files.createSymbolicLink(exports.resolve("Outside.fam"), outside);
        check(ProfileFiles.exports(original).size() == 2, "only real family/lot exports may leave the profile");

        ByteArrayOutputStream snapshot = new ByteArrayOutputStream();
        ProfileFiles.exportProfile(original, snapshot);
        String second = ProfileFiles.importProfile(root, new ByteArrayInputStream(snapshot.toByteArray()));
        Path restored = ProfileFiles.profile(root, second);
        check(Arrays.equals(Files.readAllBytes(restored.resolve("UserData/Neighborhood.iff")), new byte[]{42}),
            "profile neighbourhood must survive export/import");
        check(Files.readAllBytes(restored.resolve("UserData/Export/House.rdt"))[0] == 44 &&
            !Files.exists(restored.resolve("UserData/Export/Outside.fam")), "exchange bytes must survive without a link target");
        check(ProfileFiles.profiles(root).get(0).equals(ProfileFiles.DEFAULT) &&
            !restored.equals(original) && Files.readAllBytes(house)[0] == 42, "import must preserve existing save roots");
        System.out.println("PASS profile ZIP round-trip, selectable private slot, family/lot transfer and preserved legacy root");

        Path launcherCache = ProfileFiles.directory(root, "launcher-cache");
        Path abandonedExport = Files.createTempFile(launcherCache, "profile-export-", ".zip");
        Path arbitrary = Files.write(launcherCache.resolve("profile-export-manual.zip"), new byte[]{1});
        Path shapedDirectory = Files.createDirectory(launcherCache.resolve("profile-export-0000.zip"));
        ProfileFiles.stageExport(root, launcherCache, original, (stage, size) -> {
            check(size > 0 && !Files.exists(abandonedExport), "export must retire an abandoned private spool");
            ProfileFiles.recoverExports(root, launcherCache);
            check(Files.size(stage) == size, "recreated launcher must leave the active export spool intact");
            rejects(() -> ProfileFiles.stageExport(root, launcherCache, original, (path, bytes) -> null),
                    "a concurrent exporter must not replace the first spool");
            return null;
        });
        Path startupOrphan = Files.createTempFile(launcherCache, "profile-export-", ".zip");
        ProfileFiles.recoverExports(root, launcherCache);
        check(!Files.exists(startupOrphan) && Files.isRegularFile(arbitrary) && Files.isDirectory(shapedDirectory) &&
            Files.readAllBytes(house)[0] == 42, "recovery removes only abandoned owned ZIPs");
        rejects(() -> ProfileFiles.stageExport(root, launcherCache, original, (stage, bytes) -> {
            throw new IOException("provider fault");
        }), "provider errors must reach the caller");
        try (java.nio.file.DirectoryStream<Path> pending = Files.newDirectoryStream(launcherCache, "profile-export-*.zip")) {
            int files = 0;
            for (Path unused : pending) files++;
            check(files == 2, "failed publish must clean its spool");
        }
        System.out.println("PASS abandoned export spool cleanup, active export protected, failure leaves earlier data intact");

        Path queue = ProfileFiles.directory(user, "Import");
        ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{47}), queue, "CIDADE.MTL", 10, false);
        check(ProfileFiles.exchangeName("CIDADE.MTL") && ProfileFiles.exchangeName("sim.mtf") &&
            !ProfileFiles.exchangeName("archive.iff") && Files.readAllBytes(queue.resolve("CIDADE.MTL"))[0] == 47,
            "authored extension and user import inbox must stay paired");
        rejects(() -> ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{0}), queue,
            "CIDADE.MTL", 10, false), "must not replace a queued document");
        rejects(() -> ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{0}), queue,
            "../NotUnderInbox.fam", 10, false), "must not overwrite another profile path");
        rejects(() -> ProfileFiles.profile(root, "../../outside.iff"), "profile selection must never be a path");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("../escape",
            "UserData/Neighborhood.iff"))), "ZIP traversal must fail");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("a\\b",
            "UserData/Neighborhood.iff"))), "ambiguous backslash paths must fail");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("UserData/Neighborhood.iff",
            "UserData/NEIGHBORHOOD.IFF"))), "a case-ambiguous ZIP must fail");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("UserData/Neighborhood.iff",
            "UserData/PhotoAlbum/first.jpg", "UserData/photoalbum/second.jpg"))),
            "case-ambiguous implicit directories must fail before publishing the profile");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("UserData/",
            "UserData/Neighborhood.iff"))), "a directory record carrying bytes must fail");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(zip("other.txt"))),
            "incomplete profile must fail");
        check(ProfileFiles.profiles(root).size() == 2 && Files.readAllBytes(house)[0] == 42,
            "negative cases must leave selected profiles untouched");
        System.out.println("PASS document collision, traversal, malformed ZIP, duplicate and incomplete recovery");

        Path late = ProfileFiles.directory(root, "late-neighbourhoods");
        for (int hood : new int[]{9, 10}) {
            Path group = ProfileFiles.directory(late, "UserData" + hood);
            Files.write(group.resolve("Neighborhood.iff"), new byte[]{(byte) hood});
            Path export = ProfileFiles.directory(group, "EXPORT");
            Files.write(export.resolve("Family.fam"), new byte[]{(byte) (hood + 1)});
            Files.write(export.resolve("Lot.rdt"), new byte[]{(byte) (hood + 2)});
        }
        check(ProfileFiles.hasNeighbourhood(late) && ProfileFiles.exports(late).size() == 4,
            "all ten neighbourhoods must be visible, including uppercase export directories");
        snapshot.reset();
        ProfileFiles.exportProfile(late, snapshot);
        Path lateRestored = ProfileFiles.profile(root, ProfileFiles.importProfile(root,
            new ByteArrayInputStream(snapshot.toByteArray())));
        for (int hood : new int[]{9, 10}) {
            check(Files.readAllBytes(lateRestored.resolve("UserData" + hood + "/Neighborhood.iff"))[0] == hood &&
                Files.readAllBytes(lateRestored.resolve("UserData" + hood + "/EXPORT/Lot.rdt"))[0] == hood + 2,
                "neighbourhood and exchange bytes must survive a profile round trip");
        }
        Path uppercase = ProfileFiles.directory(ProfileFiles.directory(late, "USERDATA"), "IMPORT");
        Files.write(uppercase.resolve("Previous.fam"), new byte[]{63});
        ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{64}), ProfileFiles.exchangeInbox(late),
            "New.fam", 10, false);
        check(Files.readAllBytes(uppercase.resolve("Previous.fam"))[0] == 63 &&
            Files.readAllBytes(uppercase.resolve("New.fam"))[0] == 64 && !Files.exists(late.resolve("UserData")),
            "import must reuse the directory consumed by the engine");

        Path album = ProfileFiles.directory(user, "PhotoAlbum");
        Files.write(album.resolve("Front.jpg"), new byte[]{11});
        Files.write(album.resolve("front.jpg"), new byte[]{12});
        rejects(() -> ProfileFiles.exportProfile(original, new ByteArrayOutputStream()),
            "export must reject a profile that its own restore cannot read");
        byte[] archive = zip("UserData/Neighborhood.iff", "UserData/Houses/House05.iff");
        byte[] prefix = null;
        for (int i = 4; i + 4 < archive.length; ++i) {
            if (archive[i] == 'P' && archive[i+1] == 'K' && archive[i+2] == 3 && archive[i+3] == 4) {
                prefix = Arrays.copyOf(archive, i);
                break;
            }
        }
        check(prefix != null, "fixture ZIP has two entries");
        try (ZipInputStream old = new ZipInputStream(new ByteArrayInputStream(prefix))) {
            check(old.getNextEntry().getName().equals("UserData/Neighborhood.iff") && old.read() == 37 &&
                old.getNextEntry() == null, "the cut ZIP can look complete to ZipInputStream");
        }
        byte[] incomplete = prefix;
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(incomplete)),
            "a prefix without a central directory must never become a profile");
        byte[] zip64 = withZip64Directory(archive);
        Path restoredZip64 = ProfileFiles.profile(root, ProfileFiles.importProfile(root, new ByteArrayInputStream(zip64)));
        check(Files.readAllBytes(restoredZip64.resolve("UserData/Houses/House05.iff"))[0] == 37,
            "accept ZIP64 with matching ordinary directory fields");
        rejects(() -> ProfileFiles.importProfile(root, new ByteArrayInputStream(Arrays.copyOf(zip64, zip64.length - 22))),
            "ZIP64 still requires the final ordinary directory record");
        Path profiles = root.resolve("profiles");
        Path abandoned = Files.createTempDirectory(profiles, ".incoming-");
        Files.write(abandoned.resolve("data"), new byte[]{1});
        Path unrelated = ProfileFiles.directory(profiles, ".incoming-do-not-remove");
        try (java.nio.channels.FileChannel channel = java.nio.channels.FileChannel.open(
                 profiles.resolve(".import.lock"), java.nio.file.StandardOpenOption.WRITE);
             java.nio.channels.FileLock active = channel.lock()) {
            ProfileFiles.recoverImports(root);
            check(Files.exists(abandoned), "cleanup must leave an active stage in place");
        }
        ProfileFiles.recoverImports(root);
        check(!Files.exists(abandoned) && Files.isDirectory(unrelated) && Files.isDirectory(lateRestored),
            "cleanup must remove only abandoned owned stages");
        System.out.println("PASS ten neighbourhoods, case-compatible exchange and ZIPs, interrupted import recovery");

        Path data = ProfileFiles.directory(root, "game");
        check(!ProfileFiles.gameDataAvailable(data), "missing GameData must prevent startup");
        ProfileFiles.directory(data, "GameData");
        check(ProfileFiles.gameDataAvailable(data) && !Files.exists(data.resolve("UserData")) &&
            ProfileFiles.hasNeighbourhood(restored), "GameData plus a private profile must pass the launcher without source UserData");
        Files.move(house, user.resolve("Neighborhood.iff.new"));
        check(ProfileFiles.hasNeighbourhood(original), "preserve interrupted neighbourhood recovery file on detection");
        System.out.println("PASS launcher accepts GameData with private saves and no external UserData");

        check(GameLanguages.CODES.length == 20 && new HashSet<>(Arrays.asList(GameLanguages.CODES)).size() == 20 &&
            GameLanguages.CODES[13].equals("pt-BR") && GameLanguages.CODES[19].equals("ko") &&
            GameLanguages.NAMES[11].equals("עברית"), "the native language order and names must reach Java intact");
        System.out.println("PASS Android language values and labels generated from all 20 native entries");

        Path cache = ProfileFiles.directory(root, "engine");
        ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{1}), cache, "intro.stv", 4, true);
        ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{2}), cache, "intro.wav", 4, true);
        rejects(() -> ProfileFiles.copyDocument(new ByteArrayInputStream(new byte[]{3, 4}), cache,
            "intro.wav", 1, true), "incomplete soundtrack replacement must fail");
        check(Files.readAllBytes(cache.resolve("intro.stv"))[0] == 1 &&
            Files.readAllBytes(cache.resolve("intro.wav"))[0] == 2, "failed update must keep both intro inputs");
        System.out.println("PASS Android introduction files use the engine names and publish safely");

        TransferState state = new TransferState();
        check(state.beginTransfer(), "first Activity may start a transfer");
        java.util.concurrent.CountDownLatch allowFinish = new java.util.concurrent.CountDownLatch(1);
        Thread copy = new Thread(() -> {
            try {
                allowFinish.await();
                state.finishTransfer(new TransferState.Result("Imported", second, null, false));
            } catch (InterruptedException error) {
                throw new AssertionError(error);
            }
        });
        copy.start();
        // A replacement observer has no state from the original Activity.
        check(state.isTransferring() && state.takeResult() == null &&
            !state.beginTransfer() && !state.reserveGame(), "replacement Activity must wait for the worker");
        allowFinish.countDown();
        copy.join();
        check(!state.isTransferring() && !state.reserveGame(), "unobserved result must be delivered before starting");
        TransferState.Result replacement = state.takeResult();
        check(replacement != null && second.equals(replacement.profile) && state.takeResult() == null,
            "replacement Activity must receive the imported profile once");
        check(state.reserveGame() && state.attachGame() && !state.beginTransfer(),
            "the game owns profile I/O until SDL has joined");
        state.finishGame();
        check(state.beginTransfer(), "the launcher may transfer again after game shutdown");
        System.out.println("PASS transfer survives Activity replacement and blocks concurrent Play/write before result");
    }

    private ProfileFilesContract() {}
}
