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
import android.widget.AdapterView;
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
import java.util.LinkedHashMap;
import java.util.Map;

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
    private final Map<TextView, String[]> launcherLabels = new LinkedHashMap<>();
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
        if (install == null) {
            label("External app storage is unavailable.", "O armazenamento externo do aplicativo está indisponível.");
        } else {
            label("Game data: " + install.getAbsolutePath() +
                    "\nGameData is required. UserData supplies neighbourhoods when a profile has no saves.",
                "Dados do jogo: " + install.getAbsolutePath() +
                    "\nGameData é obrigatório. UserData fornece bairros para perfis sem jogos salvos.");
        }
        label("Game language", "Idioma do jogo");
        languages = new Spinner(this);
        languages.setAdapter(adapter(GameLanguages.NAMES));
        String savedLanguage = getPreferences(0).getString("language", "en-US");
        if (state != null) savedLanguage = state.getString("selected_language", savedLanguage);
        for (int i = 0; i < GameLanguages.CODES.length; i++)
            if (GameLanguages.CODES[i].equals(savedLanguage)) languages.setSelection(i);
        box.addView(languages);

        label("Save profile", "Perfil de jogos salvos");
        profiles = new Spinner(this);
        box.addView(profiles);
        status = new TextView(this);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        String savedProfile = getPreferences(0).getString("profile", ProfileFiles.DEFAULT);
        refreshProfiles(state == null ? savedProfile : state.getString("selected_profile", savedProfile));
        button("Import profile ZIP", "Importar ZIP de perfil", () -> pick(IMPORT_PROFILE, "application/zip", false));
        button("Export selected profile ZIP", "Exportar o perfil selecionado em ZIP", () -> chooseExportFolder(EXPORT_PROFILE));
        button("Import a family or lot file", "Importar arquivo de família ou lote", () -> pick(IMPORT_EXCHANGE, "*/*", false));
        button("Export a family or lot file", "Exportar arquivo de família ou lote", this::chooseExport);

        label("Resource patches", "Patches de recursos");
        patchStatus = label("");
        showPatchChoice();
        button("Import verified reference PIFFs", "Importar PIFFs de referência verificados", () -> pick(PATCH_IMPORT, "*/*", true));
        button("Use a PIFF folder for one launch", "Usar pasta de PIFFs uma vez", () ->
            launchPicker(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PATCH_OVERRIDE));
        if (external != null) {
            Path oldInbox = new File(external, "reference-patches-import").toPath();
            if (Files.isDirectory(oldInbox)) {
                button("Import reference PIFFs from existing folder", "Importar PIFFs de referência de uma pasta existente", () -> {
                    clearPatchChoice();
                    legacyImport = true;
                    showPatchChoice();
                });
            }
        }
        button("Use the saved PIFF selection", "Usar a seleção de PIFFs salva", this::clearPatchChoice);

        label("Optional introduction", "Introdução opcional");
        button("Choose intro.stv", "Escolher intro.stv", () -> pick(INTRO_VIDEO, "*/*", false));
        button("Choose intro.wav", "Escolher intro.wav", () -> pick(INTRO_AUDIO, "*/*", false));
        button("Play", "Jogar", () -> play(install));
        box.addView(status);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(box);
        setContentView(scroll);
        refreshLanguageLabels();
        languages.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                refreshLanguageLabels();
                refreshProfiles(selectedProfile());
                if (TRANSFERS.isTransferring()) showTransferState();
            }
            @Override public void onNothingSelected(AdapterView<?> parent) {}
        });
        Path root = privateRoot();
        Path cache = getCacheDir().toPath();
        new Thread(() -> {
            try {
                ProfileFiles.recoverImports(root);
            } catch (IOException error) {
                android.util.Log.w("OpenDollhouse", "Could not clean abandoned profile imports", error);
            }
            try {
                ProfileFiles.recoverExports(root, cache);
            } catch (IOException error) {
                android.util.Log.w("OpenDollhouse", "Could not clean abandoned profile exports", error);
            }
            try {
                ProfileFiles.recoverDocumentStages(root);
            } catch (IOException error) {
                android.util.Log.w("OpenDollhouse", "Could not clean abandoned document transfers", error);
            }
        }, "ODH profile recovery").start();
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
            status.setText(localized("Transferring selected files…", "Transferindo os arquivos selecionados…"));
        }
        boolean ready = !TRANSFERS.isTransferring() && !TRANSFERS.isGameActive();
        for (Button button : buttons) button.setEnabled(ready);
        profiles.setEnabled(ready);
    }

    @Override protected void onSaveInstanceState(Bundle state) {
        state.putString("selected_profile", selectedProfile());
        state.putString("selected_language", selectedLanguage());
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

    private TextView label(String english, String portuguese) {
        TextView view = label(english);
        launcherLabels.put(view, new String[]{english, portuguese});
        return view;
    }

    private String localized(String english, String portuguese) {
        return languages != null && selectedLanguage().equals("pt-BR") ? portuguese : english;
    }

    private void refreshLanguageLabels() {
        for (Map.Entry<TextView, String[]> entry : launcherLabels.entrySet()) {
            String[] labels = entry.getValue();
            entry.getKey().setText(localized(labels[0], labels[1]));
        }
        showPatchChoice();
    }

    private void button(String english, String portuguese, Runnable action) {
        Button button = new Button(this);
        launcherLabels.put(button, new String[]{english, portuguese});
        button.setText(localized(english, portuguese));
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

    private String selectedLanguage() {
        return GameLanguages.CODES[Math.max(0, languages.getSelectedItemPosition())];
    }

    private void refreshProfiles(String selected) {
        try {
            profileIds = ProfileFiles.profiles(privateRoot());
            String[] names = new String[profileIds.size()];
            names[0] = localized("Default profile", "Perfil padrão");
            DateFormat format = DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT);
            for (int i = 1; i < names.length; i++) {
                String id = profileIds.get(i);
                names[i] = localized("Imported ", "Importado ") + format.format(new Date(Long.parseLong(id.substring(0, 13)))) +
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
            message(localized("Copy GameData into the displayed game folder before playing.",
                "Copie GameData para a pasta do jogo indicada antes de jogar."));
            return;
        }
        if (!TRANSFERS.reserveGame()) return;
        String profile = selectedProfile();
        String language = selectedLanguage();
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
            message(localized("Could not start the game: ", "Não foi possível iniciar o jogo: ") + error.getMessage());
        }
    }

    private void pick(int request, String mime, boolean multiple) {
        requestProfile = selectedProfile();
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType(mime).putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
        launchPicker(intent, request);
    }

    private void chooseExportFolder(int request) {
        requestProfile = selectedProfile();
        launchPicker(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), request);
    }

    private void launchPicker(Intent intent, int request) {
        try {
            startActivityForResult(intent, request);
        } catch (android.content.ActivityNotFoundException error) {
            message(localized("This Android installation has no document picker.",
                "Esta instalação do Android não tem um seletor de documentos."));
        }
    }

    private void chooseExport() {
        try {
            Path profile = ProfileFiles.profile(privateRoot(), selectedProfile());
            List<Path> paths = ProfileFiles.exports(profile);
            if (paths.isEmpty()) {
                message(localized("Save a family or lot in the game to create an export.",
                    "Salve uma família ou um lote no jogo para criar um arquivo de exportação."));
                return;
            }
            String[] names = new String[paths.size()];
            for (int i = 0; i < names.length; i++) names[i] = profile.relativize(paths.get(i)).toString();
            new AlertDialog.Builder(this).setTitle(localized("Choose a family or lot export",
                "Escolher um arquivo de família ou lote"))
                .setItems(names, (dialog, index) -> {
                    requestedExport = names[index];
                    chooseExportFolder(EXPORT_EXCHANGE);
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
        patchStatus.setText(legacyImport || (patchToken != null && verifyPatchSet)
            ? localized("Next launch: import and verify reference PIFFs.", "Ao jogar: importar e verificar os PIFFs de referência.")
            : patchToken != null
                ? localized("Next launch: temporary PIFF override.", "Ao jogar: usar os PIFFs temporários.")
                : localized("Next launch: use this profile’s saved selection.", "Ao jogar: usar a seleção salva neste perfil."));
    }

    private void message(String text) {
        status.setText(text);
        if (text != null && !text.isEmpty())
            android.widget.Toast.makeText(this, text, android.widget.Toast.LENGTH_SHORT).show();
    }
}
