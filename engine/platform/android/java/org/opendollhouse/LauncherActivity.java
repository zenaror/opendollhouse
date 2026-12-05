// SPDX-License-Identifier: MPL-2.0
package org.opendollhouse;

import static org.opendollhouse.LauncherDocuments.*;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import java.io.File;
import java.io.IOException;
import java.lang.ref.WeakReference;
import java.nio.file.Files;
import java.nio.file.Path;
import java.text.DateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;

/** Startup and file exchange. The game surface and active profile stay in GameActivity. */
public class LauncherActivity extends Activity {
    static final TransferState TRANSFERS = new TransferState();
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static WeakReference<LauncherActivity> current = new WeakReference<>(null);

    private LinearLayout box;
    private Spinner profiles, languages;
    private TextView status, patchStatus;
    private List<String> profileIds = new ArrayList<>();
    private final List<Button> buttons = new ArrayList<>();
    private String requestProfile = ProfileFiles.DEFAULT;
    private String requestedExport;
    private String patchToken;
    private boolean verifyPatchSet;
    private boolean legacyImport;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        if (state != null) {
            requestProfile = state.getString("request_profile", ProfileFiles.DEFAULT);
            requestedExport = state.getString("requested_export");
            patchToken = state.getString("patch_token");
            verifyPatchSet = state.getBoolean("verify_patch_set");
            legacyImport = state.getBoolean("legacy_import");
        }
        File external = getExternalFilesDir(null);
        File install = external == null ? null : new File(external, "game");
        if (install != null) install.mkdirs();
        box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(32,16,32,16);
        label("OpenDollhouse");
        label(install == null ? "External app storage is unavailable." :
            "Game data: " + install.getAbsolutePath() +
            "\nGameData is required. UserData supplies neighbourhoods when a profile has no saves.");
        label("Game language");
        languages = new Spinner(this);
        languages.setAdapter(adapter(GameLanguages.NAMES));
        String savedLanguage = getPreferences(0).getString("language", "en-US");
        for (int i = 0; i < GameLanguages.CODES.length; i++)
            if (GameLanguages.CODES[i].equals(savedLanguage)) languages.setSelection(i);
        box.addView(languages);

        label("Save profile");
        profiles = new Spinner(this);
        box.addView(profiles);
        status = new TextView(this);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        refreshProfiles(getPreferences(0).getString("profile", ProfileFiles.DEFAULT));
        button("Import profile ZIP", () -> pick(IMPORT_PROFILE, "application/zip", false));
        button("Export selected profile ZIP", () -> create(EXPORT_PROFILE, "application/zip", "OpenDollhouse-profile.zip"));
        button("Import a family or lot file", () -> pick(IMPORT_EXCHANGE, "*/*", false));
        button("Export a family or lot file", this::chooseExport);

        label("Resource patches");
        patchStatus = label("");
        showPatchChoice();
        button("Import verified reference PIFFs", () -> pick(PATCH_IMPORT, "*/*", true));
        button("Use a PIFF folder for one launch", () ->
            launchPicker(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PATCH_OVERRIDE));
        if (external != null) {
            Path oldInbox = new File(external, "reference-patches-import").toPath();
            if (Files.isDirectory(oldInbox)) {
                button("Import reference PIFFs from existing folder", () -> {
                    clearPatchChoice();
                    legacyImport = true;
                    showPatchChoice();
                });
            }
        }
        button("Use the saved PIFF selection", this::clearPatchChoice);

        label("Optional introduction");
        button("Choose intro.stv", () -> pick(INTRO_VIDEO, "*/*", false));
        button("Choose intro.wav", () -> pick(INTRO_AUDIO, "*/*", false));
        button("Play", () -> play(install));
        box.addView(status);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(box);
        setContentView(scroll);
    }

    @Override protected void onStart() {
        super.onStart();
        current = new WeakReference<>(this);
        showTransferState();
    }

    @Override protected void onStop() {
        if (current.get() == this) current.clear();
        super.onStop();
    }

    static void transferStateChanged() {
        MAIN.post(() -> {
            LauncherActivity activity = current.get();
            if (activity != null) activity.showTransferState();
        });
    }

    private void showTransferState() {
        TransferState.Result result = TRANSFERS.takeResult();
        if (result != null) {
            if (result.profile != null) {
                refreshProfiles(result.profile);
                getPreferences(0).edit().putString("profile", result.profile).apply();
            }
            if (result.patches != null) {
                clearPatchChoice();
                patchToken = result.patches;
                verifyPatchSet = result.verifyPatches;
                showPatchChoice();
            }
            message(result.message);
        } else if (TRANSFERS.isTransferring()) {
            status.setText("Transferring selected files…");
        }
        boolean ready = !TRANSFERS.isTransferring() && !TRANSFERS.isGameActive();
        for (Button button : buttons) button.setEnabled(ready);
        profiles.setEnabled(ready);
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        state.putString("request_profile", requestProfile);
        state.putString("requested_export", requestedExport);
        state.putString("patch_token", patchToken);
        state.putBoolean("verify_patch_set", verifyPatchSet);
        state.putBoolean("legacy_import", legacyImport);
        super.onSaveInstanceState(state);
    }

    private ArrayAdapter<String> adapter(String[] items) {
        return new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, items);
    }

    private TextView label(String text) {
        TextView label = new TextView(this);
        label.setText(text);
        box.addView(label);
        return label;
    }

    private void button(String text, Runnable action) {
        Button button = new Button(this);
        button.setText(text);
        button.setOnClickListener(view -> action.run());
        buttons.add(button);
        box.addView(button);
    }

    private Path privateRoot() {
        return getFilesDir().toPath();
    }

    private Path cacheRoot() {
        return getCacheDir().toPath();
    }

    private String selectedProfile() {
        int index = profiles.getSelectedItemPosition();
        return index >= 0 && index < profileIds.size() ? profileIds.get(index) : ProfileFiles.DEFAULT;
    }

    private void refreshProfiles(String selected) {
        try {
            profileIds = ProfileFiles.profiles(privateRoot());
            String[] names = new String[profileIds.size()];
            names[0] = "Default profile";
            DateFormat format = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT);
            for (int i = 1; i < names.length; i++) {
                String id = profileIds.get(i);
                names[i] = "Imported " + format.format(new Date(Long.parseLong(id.substring(0, 13)))) +
                    " (" + id.substring(14, 18) + ")";
            }
            profiles.setAdapter(adapter(names));
            profiles.setSelection(Math.max(0, profileIds.indexOf(selected)));
        } catch (IOException error) {
            message(error.getMessage());
        }
    }

    private void play(File install) {
        if (!ProfileFiles.gameDataAvailable(install == null ? null : install.toPath())) {
            message("Copy GameData into the displayed game folder before playing.");
            return;
        }
        if (!TRANSFERS.reserveGame()) return;
        String profile = selectedProfile();
        String language = GameLanguages.CODES[Math.max(0, languages.getSelectedItemPosition())];
        getPreferences(0).edit().putString("profile", profile).putString("language", language).apply();
        Intent game = new Intent(this, GameActivity.class).putExtra("profile", profile).putExtra("language", language)
            .putExtra("canvas_bands", getIntent().getBooleanExtra("canvas_bands", false));
        if (patchToken != null) game.putExtra("patch_token", patchToken).putExtra("verify_patch_set", verifyPatchSet);
        if (legacyImport) game.putExtra("import_reference_patches", true);
        try {
            startActivity(game);
            patchToken = null;
            legacyImport = false;
            showPatchChoice();
            showTransferState();
        } catch (RuntimeException error) {
            TRANSFERS.finishGame();
            message("Could not start the game: " + error.getMessage());
        }
    }

    private void pick(int request, String mime, boolean multiple) {
        requestProfile = selectedProfile();
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType(mime).putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
        launchPicker(intent, request);
    }

    private void create(int request, String mime, String name) {
        requestProfile = selectedProfile();
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType(mime).putExtra(Intent.EXTRA_TITLE, name);
        launchPicker(intent, request);
    }

    private void launchPicker(Intent intent, int request) {
        try {
            startActivityForResult(intent, request);
        } catch (android.content.ActivityNotFoundException error) {
            message("This Android installation has no document picker.");
        }
    }

    private void chooseExport() {
        try {
            Path profile = ProfileFiles.profile(privateRoot(), selectedProfile());
            List<Path> paths = ProfileFiles.exports(profile);
            if (paths.isEmpty()) {
                message("Save a family or lot in the game to create an export.");
                return;
            }
            String[] names = new String[paths.size()];
            for (int i = 0; i < names.length; i++) names[i] = profile.relativize(paths.get(i)).toString();
            new AlertDialog.Builder(this).setTitle("Choose a family or lot export")
                .setItems(names, (dialog, index) -> {
                    requestedExport = names[index];
                    create(EXPORT_EXCHANGE, "application/octet-stream", paths.get(index).getFileName().toString());
                }).show();
        } catch (IOException error) {
            message(error.getMessage());
        }
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null) return;
        List<Uri> selected = new ArrayList<>();
        if (data.getClipData() != null) {
            for (int i = 0; i < data.getClipData().getItemCount(); i++)
                selected.add(data.getClipData().getItemAt(i).getUri());
        } else if (data.getData() != null) {
            selected.add(data.getData());
        }
        if (selected.isEmpty() || !TRANSFERS.beginTransfer()) return;
        showTransferState();
        final String profile = requestProfile;
        final String export = requestedExport;
        final LauncherDocuments documents = new LauncherDocuments(getApplicationContext());
        new Thread(() -> {
            TransferState.Result outcome;
            try {
                outcome = documents.transfer(request, selected, profile, export);
            } catch (IOException | RuntimeException error) {
                outcome = new TransferState.Result("Transfer failed: " + error.getMessage(), null, null, false);
            }
            TRANSFERS.finishTransfer(outcome);
            transferStateChanged();
        }, "ODH document transfer").start();
    }

    private void clearPatchChoice() {
        if (patchToken != null) {
            try {
                ProfileFiles.deleteStage(GameActivity.patchDirectory(cacheRoot(), patchToken));
            } catch (IOException error) {
                message(error.getMessage());
            }
        }
        patchToken = null;
        legacyImport = false;
        showPatchChoice();
    }

    private void showPatchChoice() {
        patchStatus.setText(legacyImport || (patchToken != null && verifyPatchSet) ? "Next launch: import and verify reference PIFFs." :
            patchToken != null ? "Next launch: temporary PIFF override." : "Next launch: use this profile’s saved selection.");
    }

    private void message(String text) {
        status.setText(text);
        if (text != null && !text.isEmpty())
            android.widget.Toast.makeText(this, text, android.widget.Toast.LENGTH_SHORT).show();
    }
}
