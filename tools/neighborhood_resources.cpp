// SPDX-License-Identifier: MPL-2.0
#include "odh/host_filesystem.hpp"
// These resource/profile implementations were moved from neighborhood_screen.cpp.
#include "neighborhood_resources.hpp"
#include "odh/lot_picture_placement.hpp"
#include "resource.hpp"
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <sstream>
namespace odh_host {
namespace {
constexpr std::array<std::uint8_t,4> kNeighborhoodMatte{32,36,44,255};
constexpr std::array<unsigned,6> kPickerModes{1,2,3,4,5,7};
bool neighborhood_mask_color(const std::array<std::uint8_t, 4>& pixel) {
    return (pixel[0] == 0xff && pixel[1] == 0x00 && pixel[2] == 0xff) ||
           (pixel[0] == 0xfe && pixel[1] == 0x02 && pixel[2] == 0xfe) ||
           (pixel[0] == 0xff && pixel[1] == 0x01 && pixel[2] == 0xff);
}

void apply_neighborhood_layers(odh::BitmapImage& base,
        const std::vector<odh::NeighborhoodMapLayer>& layers, const std::string& archive,
        std::vector<std::string>& missing_layers, bool matte = true) {
    if (matte) for (auto& pixel : base.pixels)
        if (neighborhood_mask_color(pixel)) pixel = kNeighborhoodMatte;

    for (const auto& layer : layers) {
        std::optional<odh::BitmapImage> image;
        try {
            with_far_entry(archive, layer.resource, [&](const auto& view) {
                image = odh::read_bmp(view);
            });
        } catch (const FarEntryNotFound&) {
            // Decorative layers are optional in base-game-only installations.
            missing_layers.push_back(layer.resource);
            continue;
        }
        if (!image || image->pixels.size() !=
                static_cast<std::size_t>(image->width) * image->height)
            throw odh::FormatError("neighborhood layer has inconsistent pixel data");
        for (std::uint32_t y = 0; y < image->height; ++y) {
            const auto target_y = static_cast<std::int64_t>(layer.y) + y;
            if (target_y < 0 || target_y >= base.height) continue;
            for (std::uint32_t x = 0; x < image->width; ++x) {
                const auto target_x = static_cast<std::int64_t>(layer.x) + x;
                if (target_x < 0 || target_x >= base.width) continue;
                const auto& pixel = image->pixels[static_cast<std::size_t>(y) * image->width + x];
                if (!neighborhood_mask_color(pixel))
                    base.pixels[static_cast<std::size_t>(target_y) * base.width +
                                static_cast<std::size_t>(target_x)] = pixel;
            }
        }
    }
}

// The expanded DVD map uses the independently rendered half-size pair.
// Keep the full-size pair and its own offsets together for older saves.
std::optional<NeighborhoodHouseArt> load_house_art(const std::filesystem::path& file,
        const odh::LotLocation& location,unsigned scale,std::size_t& remaining_pixels){
    struct PictureFamily {
        std::optional<odh::View> closed, open, metadata;
        bool duplicate = false;
    } full, half;
    std::optional<NeighborhoodHouseArt> art;
    with_iff_file(file.string(),[&](const odh::View& view){
        odh::iff_chunks(view,[&](const odh::Chunk& chunk){
            auto& family = chunk.id < 1024 ? full : half;
            const unsigned base = chunk.id < 1024 ? 512 : 1024;
            std::optional<odh::View>* slot = nullptr;
            if (chunk.type == "THMB" && chunk.id == base) slot = &family.metadata;
            if (chunk.type == "BMP_") {
                if (chunk.id == base) slot = &family.open;
                if (chunk.id == base + 1) slot = &family.closed;
            }
            if (!slot) return;
            if (*slot) family.duplicate = true;
            else *slot = chunk.payload;
        });
        auto prepare = [&](const PictureFamily& family, int divisor, bool requireOpen)
                -> std::optional<NeighborhoodHouseArt> {
            if (family.duplicate) throw odh::FormatError("duplicate house thumbnail resource");
            if (!family.closed || !family.metadata || (requireOpen && !family.open)) return std::nullopt;
            if (family.metadata->size() != 20)
                throw odh::FormatError("malformed house thumbnail offsets");
            std::array<int,5> offsets;
            for (unsigned n = 0; n < offsets.size(); ++n) {
                const auto value = family.metadata->le32(n * 4);
                const auto signedValue = value <= INT32_MAX ? int64_t(value) : int64_t(value) - 4294967296LL;
                if (signedValue < -32768 || signedValue > 32767)
                    throw odh::FormatError("house thumbnail offset out of bounds");
                offsets[n] = static_cast<int>(signedValue);
            }
            std::size_t pixelsLeft = remaining_pixels;
            auto decode = [&](const odh::View& input) {
                odh::BitmapLimits limits;
                limits.pixels = static_cast<uint32_t>(std::min<std::size_t>(pixelsLeft, limits.pixels));
                auto image = odh::read_bmp(input, limits, odh::BmpExtentPolicy::iff_container);
                pixelsLeft -= image.pixels.size();
                // Installed house thumbnails also use 248,0,248 for transparency.
                for (auto& pixel : image.pixels)
                    if (pixel[0]>=248 && pixel[2]>=248 && pixel[1]<=4) pixel={255,0,255,255};
                return image;
            };
            auto closed = decode(*family.closed);
            const int width = static_cast<int>(closed.width) / divisor;
            const int height = static_cast<int>(closed.height) / divisor;
            if (width < 1 || height < 2) return std::nullopt;
            const auto origins = odh::lot_picture_origins(location.x, location.y, offsets, divisor);
            const odh::UiBitmapRect closedBox{origins.roofed[0],origins.roofed[1],width,height};
            auto openBox = closedBox;
            openBox.x = origins.base[0];
            openBox.y = origins.base[1];
            std::optional<odh::BitmapImage> open;
            if (family.open) {
                open = decode(*family.open);
                openBox.width = static_cast<int>(open->width) / divisor;
                openBox.height = static_cast<int>(open->height) / divisor;
                if (openBox.width < 1 || openBox.height < 1) {
                    if (requireOpen) return std::nullopt;
                    pixelsLeft += open->pixels.size();
                    open.reset();
                }
            }
            remaining_pixels = pixelsLeft;
            return prepare_house_presentation(location.house, location, closedBox, openBox,
                std::move(closed), std::move(open));
        };
        if (scale > 1) {
            try { art = prepare(half, 1, true); }
            catch (const odh::FormatError&) { /* Try the full-size family from this same save. */ }
        }
        if (!art) art = prepare(full, static_cast<int>(scale), false);
    });
    return art;
}
}
PreparedNeighborhoodMap prepare_neighborhood_map_resources(
    const std::filesystem::path& user_data,const std::filesystem::path& ui_graphics,
    unsigned mode,std::uint8_t language,const std::function<bool(std::uint16_t)>& occupied){
    return prepare_neighborhood_map_resources(user_data,ui_graphics,mode,language,occupied,
                                              {(user_data/"LotLocations.iff").string()});
}

PreparedNeighborhoodMap prepare_neighborhood_map_resources(
    const std::filesystem::path& user_data,const std::filesystem::path& ui_graphics,
    unsigned mode,std::uint8_t language,const std::function<bool(std::uint16_t)>& occupied,
    const std::vector<std::string>& location_files){
    return prepare_neighborhood_map_resources(user_data,ui_graphics,mode,language,occupied,location_files,{});
}
PreparedNeighborhoodMap prepare_neighborhood_map_resources(
    const std::filesystem::path& user_data,const std::filesystem::path& ui_graphics,
    unsigned mode,std::uint8_t language,const std::function<bool(std::uint16_t)>& occupied,
    const std::vector<std::string>& location_files,const NeighborhoodHouseSources& sources){
    if(!odh::neighborhood_mode_supported(mode)||language<1||language>20)
        throw odh::FormatError("unsupported neighborhood screen profile");
    std::array<bool,8> region_available{};
    with_iff_file(ui_graphics.string(),[&](const auto& view){
        const auto index=odh::far1_index(view);
        for(const auto supported:kPickerModes){
            const auto entry=odh::neighborhood_map_config(supported);
            region_available[supported]=entry&&std::any_of(index.begin(),index.end(),[&](const auto& e){return e.name==entry->resource;});
        }
    });
    if(!region_available[mode]&&!(mode==1&&region_available[4]))
        throw FarEntryNotFound("exact archive entry not found");
    unsigned visual_mode=mode;
    std::array<bool,8> region_locations{};
    std::optional<odh::LotLocations> locations,expanded;
    for(const auto& path : location_files){
        const auto higher_priority = region_locations;
        with_iff_file(path,[&](const auto& view){
            odh::iff_chunks(view,[&](const odh::Chunk& chunk){
                if(chunk.type!="STR#" || chunk.id>=region_locations.size() || higher_priority[chunk.id])return;
                if(region_locations[chunk.id])throw odh::FormatError("ambiguous LotLocations STR# mode");
                region_locations[chunk.id]=true;
                if(chunk.id==mode)locations=odh::read_lot_locations(chunk.payload);
                else if(mode==1&&chunk.id==4&&region_available[4])expanded=odh::read_lot_locations(chunk.payload);
            });
        });
        if(std::all_of(kPickerModes.begin(),kPickerModes.end(),[&](unsigned id){
                return !region_available[id] || region_locations[id];
            }))break;
    }
    if(mode==1&&expanded){locations=std::move(expanded);visual_mode=4;}
    if(!locations)throw odh::FormatError("LotLocations mode STR# not found");
    const auto config=odh::neighborhood_map_config(visual_mode);
    std::optional<odh::BitmapImage> image;
    with_far_entry(ui_graphics.string(), config->resource,
        [&](const auto& view) { image = odh::read_bmp(view); });
    if (!image) throw odh::FormatError("neighborhood map resource was not decoded");
    std::vector<std::string> missing_layers;
    // The pinned Simitone UINeighborhoodSelectionPanel adds its authored map
    // layers after all house buttons. Keep the background separate so hovering
    // a roof cannot paint lots over trees, water edges or the studio canopy.
    for (const auto& resource : missing_layers)
        std::clog << "OpenDollhouse: neighborhood map layer is missing: " << resource << '\n';

    const auto user_root=odh::hostfs::canonical(user_data);
    const auto houses_root=user_root/"Houses";
    std::vector<std::filesystem::path> roots{houses_root};
    roots.insert(roots.end(),sources.roots.begin(),sources.roots.end());
    std::map<std::uint16_t,std::filesystem::path> resolved;
    std::vector<odh::NeighborhoodMarker> markers;
    for (const auto& loc : locations->lots) {
        std::ostringstream filename;
        filename << "House" << std::setw(2) << std::setfill('0') << loc.house << ".iff";
        const auto requested=sources.resolve?sources.resolve(loc.house):houses_root/filename.str();
        std::error_code error;
        const auto real=odh::hostfs::canonical(requested,error);
        bool permitted=!error&&std::filesystem::is_regular_file(real,error)&&!error;
        if(permitted){
            permitted=std::any_of(roots.begin(),roots.end(),[&](const auto& root){
                if(!odh::hostfs::is_absolute(root))return false;
                const auto relative=real.lexically_relative(root.lexically_normal());
                return !relative.empty()&&!odh::hostfs::is_absolute(relative)&&*relative.begin()!="..";
            });
        }
        if(permitted)resolved.emplace(loc.house,real);
        markers.push_back({loc,permitted,occupied&&occupied(loc.house)});
    }
    std::stable_sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) {
        return a.location.y < b.location.y;
    });

    for(const auto supported:kPickerModes)region_available[supported]=region_available[supported]&&region_locations[supported];
    region_available[1]=region_available[1]||region_available[4];
    std::vector<NeighborhoodHouseArt> houses;
    std::size_t remaining_pixels=8*1024*1024;
    for(auto& marker:markers){
        if(!marker.file_exists)continue;
        const auto& real=resolved.at(marker.location.house);
        try{
            auto house=load_house_art(real,marker.location,config->marker_scale,remaining_pixels);
            if(house){houses.push_back(std::move(*house));continue;}
        }catch(const odh::FormatError& e){
            std::clog<<"OpenDollhouse: "<<real.filename().string()<<" thumbnail unavailable: "<<e.what()<<'\n';
        }
    }
    PreparedNeighborhoodMap map{{},std::move(markers),config->marker_scale,mode,
        {},{},std::move(missing_layers),ui_graphics,region_available,language,std::move(houses),{},{},user_root/"Characters",visual_mode};
    const auto load_frames = [&](const std::vector<std::string>& resources) {
        std::vector<NeighborhoodOverlay> frames;
        std::size_t remaining=4*1024*1024;
        for(const auto& resource:resources){
            try{
                with_far_entry(ui_graphics.string(),resource,[&](const auto& view){
                    auto frame=odh::read_bmp(view);
                    if(frame.pixels.size()>remaining)throw odh::FormatError("neighborhood animation exceeds pixel budget");
                    remaining-=frame.pixels.size();
                    for(auto& pixel:frame.pixels)if(neighborhood_mask_color(pixel))pixel={255,0,255,255};
                    frames.emplace_back(std::move(frame));
                });
            }catch(const FarEntryNotFound&){map.missing_layers.push_back(resource);frames.clear();break;}
        }
        return frames;
    };
    if (visual_mode == 4 || mode == 2 || mode == 3) {
        map.nessie_frames = load_frames({"Community\\ness01.bmp", "Community\\ness02.bmp", "Community\\ness03.bmp"});
    }
    auto static_layers=config->first_frame_layers;
    if(config->animation_frames.size()>1&&!static_layers.empty()){
        NeighborhoodMapAnimation animation;animation.x=static_layers.front().x;animation.y=static_layers.front().y;
        animation.pulsates=config->animation_pulsates;animation.frame_ms=config->animation_frame_ms;
        animation.frames = load_frames(config->animation_frames);
        if(!animation.frames.empty()){
            map.animations.push_back(std::move(animation));static_layers.erase(static_layers.begin());
        }
    }
    if (!static_layers.empty()) {
        odh::BitmapImage foreground{};foreground.width=image->width;foreground.height=image->height;
        foreground.bit_count=24;foreground.pixels.assign(image->pixels.size(),{255,0,255,255});
        apply_neighborhood_layers(foreground,static_layers,ui_graphics.string(),map.missing_layers,false);
        map.foreground.push_back(std::move(foreground));
    }
    prepare_neighborhood_presentation(map,*image);
    return map;
}
}
