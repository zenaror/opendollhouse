/* SPDX-License-Identifier: MPL-2.0 */
package org.opendollhouse;
import org.libsdl.app.SDLActivity;
import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public class GameActivity extends SDLActivity {
    @Override protected String[] getLibraries(){ return new String[]{"SDL2","iconv","main"}; }
    @Override protected String[] getArguments(){
        File external=getExternalFilesDir(null);
        File data=new File(external,"game");
        File saves=new File(getFilesDir(),"saves");saves.mkdirs();
        File cache=new File(getCacheDir(),"engine");cache.mkdirs();
        String code=getIntent().getStringExtra("language");
        List<String> args = new ArrayList<>(Arrays.asList("--data-root", data.getAbsolutePath(), "--save-root", saves.getAbsolutePath(),
            "--cache-dir", cache.getAbsolutePath(), "--language", code == null ? "en-US" : code));
        if (external != null && getIntent().getBooleanExtra("import_reference_patches", false)) {
            args.add("--import-reference-patches");
            args.add(new File(external,"reference-patches-import").getAbsolutePath());
        }
        if (getIntent().getBooleanExtra("canvas_bands", false)) args.add("--canvas-bands");
        return args.toArray(new String[0]);
    }
}
