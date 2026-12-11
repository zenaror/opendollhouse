#!/usr/bin/env bash
# Isolated devkitARM build of the current integrated engine; no commercial assets.
set -euo pipefail
odh_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
odh_build=${ODH_3DS_BUILD_ROOT:-"$odh_root/build/new3ds-app"}
export DEVKITPRO=${DEVKITPRO:-"$HOME/Tools/devkitpro"}
export DEVKITARM=${DEVKITARM:-"$DEVKITPRO/devkitARM"}
export CTRULIB="$DEVKITPRO/libctru"
export PATH="$DEVKITPRO/tools/bin:$DEVKITARM/bin:$PATH"
[[ -f "$DEVKITARM/3ds_rules" && -f "$CTRULIB/lib/libctru.a" ]] || { echo 'Set DEVKITPRO/DEVKITARM to devkitARM + libctru.' >&2; exit 2; }
[[ -f "$DEVKITPRO/portlibs/3ds/include/iconv.h" && -f "$DEVKITPRO/portlibs/3ds/lib/libiconv.a" ]] || { echo 'Install the devkitPro 3DS libiconv portlib.' >&2; exit 2; }
[[ -f "$DEVKITPRO/portlibs/3ds/include/zlib.h" && -f "$DEVKITPRO/portlibs/3ds/lib/libz.a" ]] || { echo 'Install the devkitPro 3DS zlib portlib.' >&2; exit 2; }
mkdir -p "$odh_build"
python3 - "$odh_root" "$odh_build" <<'PY'
import pathlib,sys,hashlib,json,shutil
root,out=map(pathlib.Path,sys.argv[1:]);src=root/'engine/odh-engine/src';dest=out/'src';files={}
previous=json.loads((out/'source-inputs-before.json').read_text()) if (out/'source-inputs-before.json').exists() else {}
for p in src.rglob('*'):
 if not p.is_file():continue
 rel=p.relative_to(src);data=p.read_bytes();files[str(p.relative_to(root))]=hashlib.sha256(data).hexdigest();q=dest/rel;q.parent.mkdir(parents=True,exist_ok=True)
 if not q.exists() or q.read_bytes()!=data:shutil.copyfile(p,q)
# Shared portable services used by the integrated engine on every platform.
for p in sorted((root/'include/odh').rglob('*')):
 if not p.is_file():continue
 rel=p.relative_to(root/'include');data=p.read_bytes();files[str(p.relative_to(root))]=hashlib.sha256(data).hexdigest();q=dest/rel;q.parent.mkdir(parents=True,exist_ok=True)
 if not q.exists() or q.read_bytes()!=data:shutil.copyfile(p,q)
shared_sources={'src/pose.cpp':'common/odh_pose.cpp',
                'src/property_architecture_value.cpp':'common/odh_property_architecture_value.cpp',
                'src/formats.cpp':'common/odh_formats.cpp',
                'tools/selected_sim_crystal.cpp':'common/odh_selected_sim_crystal.cpp',
                'tools/selected_sim_crystal.hpp':'selected_sim_crystal.hpp',
                'src/mesh.cpp':'common/odh_mesh.cpp',
                'src/bitmap.cpp':'common/odh_bitmap.cpp',
                'src/skinning.cpp':'common/odh_skinning.cpp',
                'src/raster.cpp':'common/odh_raster.cpp',
                'src/projection.cpp':'common/odh_popup_projection.cpp',
                'src/compositor.cpp':'common/odh_popup_compositor.cpp',
                'src/animation.cpp':'common/odh_animation.cpp',
                'src/bcf_sections.hpp':'bcf_sections.hpp',
                'src/read_cursor.hpp':'read_cursor.hpp',
                'src/career.cpp':'common/odh_career.cpp',
                'src/named_float_constants.cpp':'common/odh_named_float_constants.cpp',
                'src/ts1_curve.cpp':'common/odh_ts1_curve.cpp',
                'src/sha256.cpp':'common/odh_sha256.cpp',
                'src/skeleton.cpp':'common/odh_cas_skeleton.cpp',
                'src/avatar_body.cpp':'common/odh_cas_avatar_body.cpp',
                'src/dgrp.cpp':'common/odh_cas_dgrp.cpp',
                'src/objd.cpp':'common/odh_cas_objd.cpp',
                'src/sprite.cpp':'common/odh_cas_sprite.cpp',
                'src/ui_bitmap.cpp':'common/odh_cas_ui_bitmap.cpp',
                'tools/linux_cas_preview.cpp':'common/odh_cas_linux_cas_preview.cpp',
                'tools/saved_appearance.cpp':'common/odh_cas_saved_appearance.cpp',
                'tools/scene_renderer.cpp':'common/odh_cas_scene_renderer.cpp',
                'tools/linux_cas_preview.hpp':'linux_cas_preview.hpp',
                'tools/linux_private_character_store.hpp':'linux_private_character_store.hpp',
                'tools/linux_private_family.hpp':'linux_private_family.hpp',
                'tools/linux_simitone_cas_member.hpp':'linux_simitone_cas_member.hpp',
                'tools/original_portrait.hpp':'original_portrait.hpp',
                'tools/preview_archive_inventory.hpp':'preview_archive_inventory.hpp',
                'tools/resource.hpp':'resource.hpp',
                'tools/saved_appearance.hpp':'saved_appearance.hpp',
                'tools/scene_renderer.hpp':'scene_renderer.hpp',
                'tools/portrait_name_cache.hpp':'portrait_name_cache.hpp',
                'tools/saved_appearance_far_index.hpp':'saved_appearance_far_index.hpp',
                'tools/reference_patch_setup.cpp':'common/odh_reference_patch_setup.cpp',
                'tools/reference_patch_setup.hpp':'reference_patch_setup.hpp',
                'tools/career_dialog_text.cpp':'common/odh_career_dialog_text.cpp',
                'tools/career_dialog_text.hpp':'career_dialog_text.hpp',
                'tools/catalog_object_thumbnail_prepared.cpp':'common/odh_popup_thumbnail.cpp',
                'tools/catalog_object_thumbnail_core.hpp':'catalog_object_thumbnail_core.hpp',
                'tools/catalog_object_thumbnail.hpp':'catalog_object_thumbnail.hpp',
                'tools/saved_object_renderer.hpp':'saved_object_renderer.hpp',
                'tools/linux_text_codec.cpp':'common/odh_legacy_text_codec.cpp',
                'tools/phonebook_candidates.cpp':'common/odh_phonebook_candidates.cpp',
                'tools/phonebook_candidates.hpp':'phonebook_candidates.hpp',
                'tools/live_panel_fields.hpp':'live_panel_fields.hpp',
                'tools/house_panel_metrics.cpp':'common/odh_house_panel_metrics.cpp',
                'tools/house_panel_metrics.hpp':'house_panel_metrics.hpp',
                'tools/house_panel_resources.cpp':'common/odh_house_panel_resources.cpp',
                'tools/house_panel_resources.hpp':'house_panel_resources.hpp',
                'tools/original_live_help.hpp':'original_live_help.hpp',
                'tools/linux_text_codec.hpp':'linux_text_codec.hpp'}
for path, target in shared_sources.items():
 p=root/path;q=dest/target;data=p.read_bytes();files[path]=hashlib.sha256(data).hexdigest()
 if not q.exists() or q.read_bytes()!=data:shutil.copyfile(p,q)
p=root/'tools/json.hpp';q=dest/'json.hpp';data=p.read_bytes();files[str(p.relative_to(root))]=hashlib.sha256(data).hexdigest()
if not q.exists() or q.read_bytes()!=data:shutil.copyfile(p,q)
# Remove only obsolete source files named by this build's previous mirror manifest.
for old in previous:
 if old.startswith('engine/sims3ds/src/'):
  old='engine/odh-engine/src/'+old.removeprefix('engine/sims3ds/src/')
 try:rel=pathlib.Path(old).relative_to('engine/odh-engine/src')
 except ValueError:
  try:rel=pathlib.Path('odh')/pathlib.Path(old).relative_to('include/odh')
  except ValueError:
   if old in shared_sources:rel=pathlib.Path(shared_sources[old])
   elif old=='tools/json.hpp':rel=pathlib.Path('json.hpp')
   else:continue
 if '..' in rel.parts:raise SystemExit('Invalid previous source mirror path')
 if old not in files and (dest/rel).is_file():(dest/rel).unlink()
for p in [*list((root/'engine/platform/new3ds').rglob('*')),root/'engine/cmake/build-new3ds-package.sh',root/'engine/odh-engine/LICENSE',root/'engine/odh-engine/CREDITS.md',*list((root/'engine/odh-engine/LICENSES').rglob('*'))]:
 if p.is_file():files[str(p.relative_to(root))]=hashlib.sha256(p.read_bytes()).hexdigest()
(out/'source-inputs-before.json').write_text(json.dumps(files,indent=2)+'\n')
PY
make -C "$odh_build/src/platform/3ds" -j"${ODH_BUILD_JOBS:-2}" TARGET=opendollhouse APP_TITLE=OpenDollhouse APP_DESCRIPTION='Native engine - requires your own game data' APP_AUTHOR='OpenDollhouse and Sims3DS contributors'
odh_package_dir=$(mktemp -d "$odh_build/.new3ds-package.XXXXXXXX")
trap 'rm -rf -- "$odh_package_dir"' EXIT
odh_payload="$odh_package_dir/payload"
odh_app="$odh_payload/3ds/OpenDollhouse"
mkdir -p "$odh_app/licenses"
cp "$odh_build/src/platform/3ds/opendollhouse.3dsx" "$odh_build/src/platform/3ds/opendollhouse.smdh" "$odh_app/"
cp "$odh_root/engine/odh-engine/LICENSE" "$odh_root/engine/odh-engine/CREDITS.md" "$odh_root/engine/odh-engine/LICENSES/"* "$odh_app/licenses/"
cp "$odh_root/engine/odh-engine/src/third_party/minimp3/LICENSE" "$odh_app/licenses/minimp3.txt"
cp "$odh_root/engine/platform/new3ds/licenses/"* "$odh_app/licenses/"
cp "$odh_root/engine/platform/new3ds/README.md" "$odh_app/README.md"
cp "$odh_root/engine/odh-engine/src/third_party/thai_dictionary/thai-breaks.bin" "$odh_app/thai-breaks.bin"
python3 - "$odh_root" "$odh_build" "$odh_payload" <<'PY'
import pathlib,sys,json,hashlib
root,out,pkg=map(pathlib.Path,sys.argv[1:])
before=json.loads((out/'source-inputs-before.json').read_text())
paths=set(before)
for directory in ('engine/odh-engine/src','include/odh','engine/platform/new3ds','engine/odh-engine/LICENSES'):
 paths.update(str(p.relative_to(root)) for p in (root/directory).rglob('*') if p.is_file())
after={path:hashlib.sha256((root/path).read_bytes()).hexdigest() for path in sorted(paths) if (root/path).is_file()}
(out/'source-inputs-after.json').write_text(json.dumps(after,indent=2)+'\n')
if before!=after:raise SystemExit('Sources changed during build: rerun incrementally before accepting this package.')
manifest={str(p.relative_to(pkg)):hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(pkg.rglob('*')) if p.is_file()};(pkg/'MANIFEST.json').write_text(json.dumps(manifest,indent=2)+'\n')
PY
odh_zip_name=OpenDollhouse-new3ds.zip
(cd "$odh_payload" && zip -qr "$odh_package_dir/$odh_zip_name" .)
mv -fT -- "$odh_package_dir/$odh_zip_name" "$odh_build/$odh_zip_name"
printf 'Built %s (no emulator/hardware execution implied).\n' "$odh_build/OpenDollhouse-new3ds.zip"
