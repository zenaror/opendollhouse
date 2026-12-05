// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import android.os.Bundle;
import android.util.Log;
import java.io.File;
import java.io.IOException;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import org.libsdl.app.SDLActivity;

public class GameActivity extends SDLActivity {
    private boolean ownsGameSlot;

    @Override protected void onCreate(Bundle state) {
        ownsGameSlot = LauncherActivity.TRANSFERS.attachGame();
        super.onCreate(state);
        if (!ownsGameSlot) finish();
    }
    @Override protected String[] getLibraries() {
        return new String[]{"SDL2", "iconv", "main"};
    }

    static Path patchDirectory(Path cache, String token) throws IOException {
        if (token == null || !token.matches("patch-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}")) throw new IOException("Invalid temporary PIFF selection.");
        Path base = cache.resolve("startup-patches");
        if (java.nio.file.Files.isSymbolicLink(base)) throw new IOException("Invalid temporary PIFF directory.");
        return base.resolve(token);
    }

    @Override protected String[] getArguments() {
        if (!ownsGameSlot) return new String[]{"--help"};
        try {
            File external = getExternalFilesDir(null);
            if (external == null) throw new IOException("External game storage is unavailable.");
            Path files = getFilesDir().toPath(), cache = getCacheDir().toPath();
            String profile = getIntent().getStringExtra("profile");
            Path saves = profile == null || ProfileFiles.DEFAULT.equals(profile)
                ? ProfileFiles.directory(files, "saves") : ProfileFiles.profile(files, profile);
            Path engineCache = ProfileFiles.directory(cache, "engine");
            String code = getIntent().getStringExtra("language");
            List<String> args = new ArrayList<>(Arrays.asList("--data-root", new File(external, "game").getAbsolutePath(),
                "--save-root", saves.toString(), "--cache-dir", engineCache.toString(),
                "--language", code == null ? "en-US" : code));
            String token = getIntent().getStringExtra("patch_token");
            if (token != null) {
                args.add(getIntent().getBooleanExtra("verify_patch_set", false) ? "--import-reference-patches" : "--resource-patches");
                args.add(patchDirectory(cache, token).toString());
            } else if (getIntent().getBooleanExtra("import_reference_patches", false)) {
                args.add("--import-reference-patches");
                args.add(new File(external, "reference-patches-import").getAbsolutePath());
            }
            if (getIntent().getBooleanExtra("canvas_bands", false)) args.add("--canvas-bands");
            return args.toArray(new String[0]);
        } catch (IOException error) {
            throw new IllegalStateException(error.getMessage(), error);
        }
    }

    @Override protected void onDestroy() {
        try {
            // SDL joins the native thread here; the registry no longer uses the patch directory.
            super.onDestroy();
            String token = getIntent().getStringExtra("patch_token");
            if (ownsGameSlot && !isChangingConfigurations() && token != null) {
                try {
                    ProfileFiles.deleteStage(patchDirectory(getCacheDir().toPath(), token));
                } catch (IOException error) {
                    Log.w("OpenDollhouse", "Could not remove temporary patch input", error);
                }
            }
        } finally {
            if (ownsGameSlot) {
                LauncherActivity.TRANSFERS.finishGame();
                LauncherActivity.transferStateChanged();
            }
        }
    }
}
