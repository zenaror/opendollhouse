/* SPDX-License-Identifier: MPL-2.0 */
#include "VitaScenePlan.h"
#if defined(ODH_VITA_TERRAIN_STRIPS)
#include "world/PortableTerrainDelta.h"
#include "world/utils/PortableCameraWork.h"
#include "VitaCameraLayer.h"
#endif
#include "core/fast_clock.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

namespace odh::vita {
static DrawBounds Union(DrawBounds a,DrawBounds b) {
    return {std::min(a.x0,b.x0),std::min(a.y0,b.y0),std::max(a.x1,b.x1),std::max(a.y1,b.y1)};
}

// Terrain, architecture, each object's sprites and each Sim's mesh have a
// stable independent identity. An item bounds all of its actual draws.
static uint64_t ItemKey(uint64_t draw) {
    if(draw==0)return 0;
    if((draw>>32)==0)return 1;
    return ((draw>>32)<<1)+2+bool(draw&0x80000000u);
}

static void PrepareOdhVertices(ts::DrawMesh& mesh) {
    try {
        mesh.OdhVertices.reserve(mesh.tris.size()*3);
        for (const auto& triangle:mesh.tris) {
            const auto* image=triangle.texture;
            if (mesh.OdhRuns.empty() || mesh.OdhRuns.back().first!=image)
                mesh.OdhRuns.emplace_back(image,0);
            mesh.OdhRuns.back().second+=3;
            const float iw=1.f/image->width,ih=1.f/image->height;
            for (int i=0;i<3;++i)
                mesh.OdhVertices.push_back({triangle.px[i],triangle.py[i],
                    std::clamp(-triangle.dv[i]/ts::kDepthRange,-1.f,1.f),
                    triangle.u[i]*iw,triangle.v[i]*ih,triangle.tint[i]});
        }
    } catch (const std::bad_alloc&) {
        decltype(mesh.OdhVertices)().swap(mesh.OdhVertices);
        decltype(mesh.OdhRuns)().swap(mesh.OdhRuns);
    }
}

Scene::Scene(std::shared_ptr<const PortableSceneFrame> frame,bool grouped,const Scene* previous) : Frame(std::move(frame)) {
    if (!Frame->Terrain) return;
    const bool reuseStorage=FSO::LotView::PortableSceneFramePool::Enabled;
    if (reuseStorage && previous) {
        List.cmds.reserve(previous->List.cmds.size());
        Keys.reserve(previous->Keys.size());
        RetainedGroups.reserve(previous->RetainedGroups.size());
        RetainedMeshes.reserve(previous->RetainedMeshes.size());
        Censors.reserve(previous->Censors.size());
        Items.reserve(previous->Items.size());
    }
    List.sprite(*Frame->Terrain,0,0);
    Keys.push_back(0);
    std::unordered_map<int32_t,uint32_t> ordinals;
    // TS1 object ids fit in 16 bits. The scene worker's counters only need
    // clearing for ids encountered in the preceding publication. Preserve
    // the sparse fallback for synthetic or non-TS1 object identities.
    struct OrdinalScratch {
        std::vector<uint32_t> Counters;
        std::vector<uint16_t> Used;
        void Reset() {
            if (Counters.empty()) Counters.resize(65536);
            for (const auto id:Used) Counters[id]=0;
            Used.clear();
        }
        uint32_t Next(uint16_t id) {
            auto& count=Counters[id];
            if (!count) Used.push_back(id);
            return ++count;
        }
    };
    OrdinalScratch* scratch=nullptr;
    if (reuseStorage) {
        static thread_local OrdinalScratch retainedOrdinals;
        retainedOrdinals.Reset();
        scratch=&retainedOrdinals;
    }
    float depthScale = 0;
    auto prepareSprite=[&](const auto& source,const FSO::LotView::PortableSceneImage& image) {
        PreparedSprite result;
        auto& command=result.Command;
        command.image=&image;
        command.x=source.X;command.y=source.Y;
        command.src_w=image.width;command.src_h=image.height;
        command.color=source.Tint;
        command.owner=uint16_t(source.Object);
        result.Object=source.Object;
        if (source.HasDepth && source.Step<0) {
            result.DepthScale=ts::kSpriteDepthScale / -source.Step;
            command.depth=image.depth.empty()?ts::DepthMode::Plane:ts::DepthMode::Sprite;
            command.dc=-source.BackDepth*result.DepthScale;
            if (source.DepthPerRow != 0) {
                command.ground_shadow = true;
                command.db = -source.DepthPerRow * result.DepthScale;
                command.dc -= command.db * source.Y;
            }
        }
        return result;
    };
    auto appendSprite=[&](const PreparedSprite& source) {
        List.cmds.push_back(source.Command);
        if (source.Command.depth!=ts::DepthMode::None) depthScale=source.DepthScale;
        const auto ordinal=scratch && source.Object>=0 && source.Object<=65535?
            scratch->Next(uint16_t(source.Object)):++ordinals[source.Object];
        Keys.push_back((uint64_t(uint32_t(source.Object))<<32)|ordinal);
    };
#if defined(ODH_VITA_TERRAIN_STRIPS)
    // During a pan all placements change. Emit directly into the final
    // draw list, keeping the same global pass order. Frame owns the
    // sources and images until the last consumer releases the plan.
    if (FSO::LotView::PortableCameraWork::StreamMovingGroups && previous &&
        (Frame->ArchitectureSprites || !Frame->ObjectSprites.empty()) &&
        previous->Frame->Terrain && previous->Frame->Terrain!=Frame->Terrain &&
        Frame->TerrainScroll.Base.lock()==previous->Frame->Terrain) {
        if (!Frame->OwnedObjectSprites.empty() && Frame->OwnedObjectSprites.size()!=Frame->ObjectSprites.size())
            throw std::runtime_error("owned sprite group mismatch");
        const auto indexed=[&](const auto& source) {
            if (source.ImageIndex<Frame->Images.size())
                appendSprite(prepareSprite(source,*Frame->Images[source.ImageIndex]));
        };
        if (Frame->ArchitectureSprites)
            for (const auto& source:*Frame->ArchitectureSprites) indexed(source);
        for (unsigned pass=0;pass<3;++pass) {
            for (size_t i=0;i<Frame->ObjectSprites.size();++i) {
                if (!Frame->OwnedObjectSprites.empty() && Frame->OwnedObjectSprites[i]) {
                    for (const auto& item:*Frame->OwnedObjectSprites[i])
                        if (item.Image && std::min(unsigned(item.Sprite.OrderMode),2u)==pass)
                            appendSprite(prepareSprite(item.Sprite,*item.Image));
                } else if (const auto& group=Frame->ObjectSprites[i]) {
                    for (const auto& source:*group)
                        if (std::min(unsigned(source.OrderMode),2u)==pass) indexed(source);
                }
            }
        }
    } else
#endif
    if (Frame->ArchitectureSprites || !Frame->ObjectSprites.empty()) {
        std::unordered_map<const void*,std::shared_ptr<const PreparedGroup>> previousGroups;
        bool previousIndexed=false;
        // The collector invalidates all groups when its sprite image table changes.
        // Pose textures may independently extend the table without changing this prefix.
        auto retain=[&](const auto& group,bool architecture) {
            std::shared_ptr<const PreparedGroup> commands;
            if (previous) {
                const auto index=RetainedGroups.size();
                // The common case is a stable object order. Build an index
                // only after insertion/removal changes the slot sequence.
                if (index<previous->RetainedGroups.size() && previous->RetainedGroups[index].Source.get()==group.get())
                    commands=previous->RetainedGroups[index].Commands;
                else {
                    if (!previousIndexed) {
                        previousGroups.reserve(previous->RetainedGroups.size());
                        for (const auto& prior:previous->RetainedGroups)
                            previousGroups.emplace(prior.Source.get(),prior.Commands);
                        previousIndexed=true;
                    }
                    const auto found=previousGroups.find(group.get());
                    if (found!=previousGroups.end()) commands=found->second;
                }
            }
            if (commands) {
                ++GroupsReused;
            } else {
                auto prepared=std::make_shared<PreparedGroup>();
                using Group=typename std::decay_t<decltype(group)>::element_type;
                if constexpr (std::is_same_v<Group,const FSO::LotView::PortableOwnedSpriteGroup>) {
                    for (const auto& source:*group) {
                        if (!source.Image) continue;
                        const auto pass=std::min(unsigned(source.Sprite.OrderMode),2u);
                        prepared->Passes[pass].push_back(prepareSprite(source.Sprite,*source.Image));
                    }
                } else {
                    for (const auto& source:*group) {
                        if (source.ImageIndex>=Frame->Images.size()) continue;
                        const auto pass=architecture?0u:std::min(unsigned(source.OrderMode),2u);
                        prepared->Passes[pass].push_back(prepareSprite(source,*Frame->Images[source.ImageIndex]));
                    }
                }
                commands=std::move(prepared);
                ++GroupsBuilt;
            }
            RetainedGroups.push_back({group,commands});
            return commands;
        };
        if (Frame->ArchitectureSprites) {
            const auto architecture=retain(Frame->ArchitectureSprites,true);
            for (const auto& sprite:architecture->Passes[0]) appendSprite(sprite);
        }
        const auto firstObject=RetainedGroups.size();
        if (!Frame->OwnedObjectSprites.empty() && Frame->OwnedObjectSprites.size()!=Frame->ObjectSprites.size())
            throw std::runtime_error("owned sprite group mismatch");
        for (size_t i=0;i<Frame->ObjectSprites.size();++i) {
            const auto& group=Frame->ObjectSprites[i];
            if (!Frame->OwnedObjectSprites.empty() && Frame->OwnedObjectSprites[i])
                retain(Frame->OwnedObjectSprites[i],false);
            else if (group) retain(group,false);
        }
        for (unsigned pass=0;pass<3;++pass)
            for (size_t i=firstObject;i<RetainedGroups.size();++i)
                for (const auto& sprite:RetainedGroups[i].Commands->Passes[pass]) appendSprite(sprite);
    } else {
        for (const auto& source:Frame->Sprites) {
            if (source.ImageIndex>=Frame->Images.size()) continue;
            appendSprite(prepareSprite(source,*Frame->Images[source.ImageIndex]));
        }
    }
    std::unordered_map<int32_t,ts::DrawMesh*> actors;
    for (const auto& source : Frame->Triangles) {
        if (source.ImageIndex >= Frame->Images.size()) continue;
        auto [it, fresh] = actors.emplace(source.Object,nullptr);
        if (fresh) {
            Meshes.emplace_back();
            auto& mesh = Meshes.back();
            mesh.x0 = mesh.y0 = 1e9f;
            mesh.x1 = mesh.y1 = -1e9f;
            it->second = &mesh;
            List.mesh(mesh,uint16_t(source.Object));
            Keys.push_back((uint64_t(uint32_t(source.Object)) << 32) | 0x80000000u);
        }
        auto& mesh = *it->second;
        ts::MeshTri triangle{};
        triangle.texture = Frame->Images[source.ImageIndex].get();
        for (int i = 0; i < 3; ++i) {
            triangle.px[i] = source.X[i]; triangle.py[i] = source.Y[i];
            triangle.dv[i] = -source.Z[i] * depthScale;
            triangle.u[i] = source.U[i]; triangle.v[i] = source.V[i];
            triangle.tint[i] = source.Tint[i];
            mesh.x0 = std::min(mesh.x0,triangle.px[i]);
            mesh.x1 = std::max(mesh.x1,triangle.px[i]);
            mesh.y0 = std::min(mesh.y0,triangle.py[i]);
            mesh.y1 = std::max(mesh.y1,triangle.py[i]);
        }
        mesh.tris.push_back(triangle);
    }
    MeshDepthScale=depthScale;
    for (const auto& packet:Frame->AvatarMeshes) {
        if (!packet || packet->Triangles.empty()) continue;
        std::shared_ptr<const ts::DrawMesh> geometry;
        if (previous && previous->MeshDepthScale==depthScale) {
            const auto found=std::find_if(previous->RetainedMeshes.begin(),previous->RetainedMeshes.end(),
                [&](const RetainedMesh& mesh){return mesh.Source==packet;});
            if (found!=previous->RetainedMeshes.end()) geometry=found->Geometry;
        }
        if (geometry) ++MeshesReused;
        else {
            auto mesh=std::make_shared<ts::DrawMesh>();
            mesh->x0=mesh->y0=1e9f;
            mesh->x1=mesh->y1=-1e9f;
            mesh->tris.reserve(packet->Triangles.size());
            for (const auto& source:packet->Triangles) {
                if (source.ImageIndex>=packet->Images.size()) continue;
                const auto& image=packet->Images[source.ImageIndex];
                if (!image || image->width<=0 || image->height<=0) continue;
                ts::MeshTri triangle{};
                triangle.texture=image.get();
                for (int i=0;i<3;++i) {
                    triangle.px[i]=source.X[i];triangle.py[i]=source.Y[i];
                    triangle.dv[i]=-source.Z[i]*depthScale;
                    triangle.u[i]=source.U[i];triangle.v[i]=source.V[i];triangle.tint[i]=source.Tint[i];
                    mesh->x0=std::min(mesh->x0,triangle.px[i]);
                    mesh->x1=std::max(mesh->x1,triangle.px[i]);
                    mesh->y0=std::min(mesh->y0,triangle.py[i]);
                    mesh->y1=std::max(mesh->y1,triangle.py[i]);
                }
                mesh->tris.push_back(triangle);
            }
            if (mesh->tris.empty()) continue;
            PrepareOdhVertices(*mesh);
            geometry=std::move(mesh);
            ++MeshesBuilt;
        }
        List.mesh(*geometry,uint16_t(packet->Object));
        Keys.push_back((uint64_t(uint32_t(packet->Object))<<32)|0x80000000u);
        RetainedMeshes.push_back({packet,std::move(geometry)});
    }
    // A censor follows the published mesh, never the live VM. It must
    // refresh even when the geometry itself was retained.
    for (const auto& censor:Frame->Censors) {
        const auto key=(uint64_t(uint32_t(censor.Object))<<32)|0x80000000u;
        const auto found=std::find(Keys.begin(),Keys.end(),key);
        if (found==Keys.end()) continue;
        const auto& command=List.cmds[size_t(found-Keys.begin())];
        if (command.kind!=ts::DrawKind::Mesh || !command.mesh) continue;
        const auto& mesh=*command.mesh;
        auto bounds=ts::bounds_of(command);
        if (censor.Width>0 && censor.Height>0)
            bounds={float(censor.X),float(censor.Y),float(censor.X+censor.Width),float(censor.Y+censor.Height)};
        else {
            bounds.x0-=2;bounds.y0-=2;bounds.x1+=2;bounds.y1+=2;
        }
        bounds.x0=std::clamp(std::floor(bounds.x0),0.f,float(Frame->Width));
        bounds.y0=std::clamp(std::floor(bounds.y0),0.f,float(Frame->Height));
        bounds.x1=std::clamp(std::ceil(bounds.x1),0.f,float(Frame->Width));
        bounds.y1=std::clamp(std::ceil(bounds.y1),0.f,float(Frame->Height));
        if (bounds.x1<=bounds.x0 || bounds.y1<=bounds.y0 || mesh.tris.empty()) continue;
        float nearest=mesh.tris.front().dv[0];
        for (const auto& tri:mesh.tris)
            for (const auto depth:tri.dv) nearest=std::max(nearest,depth);
        Censors.push_back({bounds,nearest,std::max(2,censor.Block)});
    }
    if(!grouped)return;
    ItemOf.resize(Keys.size());
    if (reuseStorage && previous && previous->Sorted.size()==Keys.size() && previous->Keys==Keys) {
        Sorted=previous->Sorted;
    } else {
        Sorted.resize(Keys.size());
        std::iota(Sorted.begin(),Sorted.end(),size_t(0));
        std::sort(Sorted.begin(),Sorted.end(),[&](size_t a,size_t b){return Keys[a]<Keys[b];});
    }
    for(size_t i=0;i<Sorted.size();++i) {
        const auto index=Sorted[i];
        const auto key=ItemKey(Keys[index]);
        const auto bounds=ts::bounds_of(List.cmds[index]);
        if(Items.empty() || Items.back().Key!=key)Items.push_back({key,i,0,bounds});
        else Items.back().Bounds=Union(Items.back().Bounds,bounds);
        ++Items.back().Count;
        ItemOf[index]=Items.size()-1;
    }
}

static bool Same(const ts::DrawCmd& a, const ts::DrawCmd& b) {
    if (a.kind != b.kind) return false;
    if (a.kind == ts::DrawKind::Mesh) {
        if (a.mesh==b.mesh) return true;
        if (a.mesh->tris.size() != b.mesh->tris.size()) return false;
        for (size_t i = 0; i < a.mesh->tris.size(); ++i) {
            const auto& x = a.mesh->tris[i]; const auto& y = b.mesh->tris[i];
            if (x.texture != y.texture) return false;
            for (int j = 0; j < 3; ++j)
                if (x.px[j] != y.px[j] || x.py[j] != y.py[j] || x.dv[j] != y.dv[j] ||
                    x.u[j] != y.u[j] || x.v[j] != y.v[j] || x.tint[j] != y.tint[j]) return false;
        }
        return true;
    }
    return a.image == b.image && a.x == b.x && a.y == b.y &&
        a.color == b.color && a.depth == b.depth && a.db == b.db && a.dc == b.dc &&
        a.ground_shadow == b.ground_shadow;
}

DrawBounds Whole(int w,int h) { return {0,0,float(w),float(h)}; }
float Area(DrawBounds r) { return (r.x1-r.x0)*(r.y1-r.y0); }
static void AddClipped(std::vector<DrawBounds>& regions,DrawBounds r,int w,int h) {
    r.x0=std::max(0.f,std::floor(r.x0)-1);
    r.y0=std::max(0.f,std::floor(r.y0)-1);
    r.x1=std::min(float(w),std::ceil(r.x1)+1);
    r.y1=std::min(float(h),std::ceil(r.y1)+1);
    if(r.x0<r.x1 && r.y0<r.y1)regions.push_back(r);
}

// Treat moves, appearance/disappearance and order changes as damage to
// both old and new footprints. Merge only when the added area is small.
static std::vector<DrawBounds> CollectDamage(const Scene& a,const Scene& b,int w,int h) {
    std::vector<DrawBounds> regions;
    const auto add=[&](DrawBounds r){AddClipped(regions,r,w,h);};
    std::unordered_map<uint64_t,size_t> old,newer;
    for (size_t i = 0; i < a.Keys.size(); ++i) old.emplace(a.Keys[i],i);
    for (size_t i = 0; i < b.Keys.size(); ++i) newer.emplace(b.Keys[i],i);
    std::vector<uint64_t> commonA,commonB;
    for (size_t i = 0; i < a.Keys.size(); ++i) {
        auto other = newer.find(a.Keys[i]);
        if (other == newer.end()) add(ts::bounds_of(a.List.cmds[i]));
        else {
            commonA.push_back(a.Keys[i]);
            if (!Same(a.List.cmds[i],b.List.cmds[other->second])) {
                add(ts::bounds_of(a.List.cmds[i]));
                add(ts::bounds_of(b.List.cmds[other->second]));
            }
        }
    }
    for (size_t i = 0; i < b.Keys.size(); ++i) {
        if (old.count(b.Keys[i])) commonB.push_back(b.Keys[i]);
        else add(ts::bounds_of(b.List.cmds[i]));
    }
    for (size_t i = 0; i < commonA.size(); ++i) if (commonA[i] != commonB[i]) {
        add(ts::bounds_of(a.List.cmds[old.at(commonA[i])]));
        add(ts::bounds_of(b.List.cmds[newer.at(commonA[i])]));
    }
    return regions;
}

static std::vector<DrawBounds> MergeDamage(std::vector<DrawBounds> regions,int w,int h) {
    for (bool again = true; again;) {
        again = false;
        for (size_t i = 0; i < regions.size() && !again; ++i)
            for (size_t j = i+1; j < regions.size(); ++j) {
                const auto united = Union(regions[i],regions[j]);
                if (Area(united) <= 1.25f*(Area(regions[i])+Area(regions[j]))) {
                    regions[i] = united;
                    regions.erase(regions.begin()+j);
                    again = true;
                    break;
                }
            }
    }
    float pixels=0;
    for (auto rectangle : regions) pixels+=Area(rectangle);
    if (pixels>0.6f*w*h) return {Whole(w,h)};
    return regions;
}

std::vector<DrawBounds> Damage(const Scene& a,const Scene& b,int w,int h) {
    return MergeDamage(CollectDamage(a,b,w,h),w,h);
}

std::vector<DrawBounds> GroupedDamage(const Scene& a,const Scene& b,int w,int h) {
    if(a.Items.empty() || b.Items.empty())return Damage(a,b,w,h);
    std::vector<uint8_t> changedA(a.Items.size()),changedB(b.Items.size());
    size_t i=0,j=0;
    // The reference Vita motor compares sorted object/version records. ODH
    // retains exact sprite/mesh equality and its own painter ordering.
    while(i<a.Items.size() || j<b.Items.size()) {
        if(j==b.Items.size() || (i<a.Items.size() && a.Items[i].Key<b.Items[j].Key)) {changedA[i++]=1;continue;}
        if(i==a.Items.size() || b.Items[j].Key<a.Items[i].Key) {changedB[j++]=1;continue;}
        const auto& left=a.Items[i];const auto& right=b.Items[j];
        bool same=left.Count==right.Count;
        for(size_t k=0;k<left.Count && same;++k) {
            const auto ia=a.Sorted[left.First+k],ib=b.Sorted[right.First+k];
            same=a.Keys[ia]==b.Keys[ib] && Same(a.List.cmds[ia],b.List.cmds[ib]);
        }
        if(!same){changedA[i]=1;changedB[j]=1;}
        ++i;++j;
    }

    // Preserve the exact legacy common-order check without rebuilding a hash
    // table per draw. A change in order marks the complete affected items.
    std::vector<uint8_t> commonA(a.Keys.size()),commonB(b.Keys.size());
    i=j=0;
    while(i<a.Sorted.size() && j<b.Sorted.size()) {
        const auto ia=a.Sorted[i],ib=b.Sorted[j];
        if(a.Keys[ia]<b.Keys[ib]){++i;continue;}
        if(b.Keys[ib]<a.Keys[ia]){++j;continue;}
        commonA[ia]=1;commonB[ib]=1;++i;++j;
    }
    i=j=0;
    while(i<a.Keys.size() && j<b.Keys.size()) {
        if(!commonA[i]){++i;continue;}
        if(!commonB[j]){++j;continue;}
        if(a.Keys[i]!=b.Keys[j]){changedA[a.ItemOf[i]]=1;changedB[b.ItemOf[j]]=1;}
        ++i;++j;
    }
    std::vector<DrawBounds> regions;
    for(size_t k=0;k<a.Items.size();++k)if(changedA[k])AddClipped(regions,a.Items[k].Bounds,w,h);
    for(size_t k=0;k<b.Items.size();++k)if(changedB[k])AddClipped(regions,b.Items[k].Bounds,w,h);
    // Large simultaneous changes are cheaper as one complete draw than an
    // unbounded region merge. The whole draw retains identical scene order.
    if(regions.size()>64)return {Whole(w,h)};
    return MergeDamage(std::move(regions),w,h);
}

ScenePlan BuildNativeScenePlan(std::shared_ptr<const PortableSceneFrame> frame,
        const ScenePlan& previous,bool grouped,const std::function<ScenePlan()>& displayedBase,bool retainCameraLayer) {
    if (!frame || !frame->Terrain || frame->AvatarReadModel) return {};
    if (previous && previous->Data->Frame==frame) return previous;
    try {
        const auto started=ts::FastClock::now();
        auto plan=std::make_shared<PreparedScene>();
        plan->Data=std::make_shared<Scene>(std::move(frame),grouped,previous?previous->Data.get():nullptr);
        const auto made=ts::FastClock::now();
        plan->BuildMs=std::chrono::duration<double,std::milli>(made-started).count();
        // Retain geometry from the last known plan, but evaluate damage
        // against the latest actual presentation after scene construction.
        const auto damageBase=displayedBase?displayedBase():previous;
        if (damageBase) {
            const auto& before=*damageBase->Data->Frame;
            const auto& after=*plan->Data->Frame;
            if (before.Width==after.Width && before.Height==after.Height &&
                before.ImageGeneration==after.ImageGeneration && before.Terrain==after.Terrain) {
                plan->Base=damageBase->Data->Frame;
                plan->Dirty=grouped?GroupedDamage(*damageBase->Data,*plan->Data,after.Width,after.Height):
                    Damage(*damageBase->Data,*plan->Data,after.Width,after.Height);
            }
#if defined(ODH_VITA_TERRAIN_STRIPS)
            else if (retainCameraLayer && PlanCameraLayer(*damageBase->Data,*plan)) {
                plan->Base=damageBase->Data->Frame;
            }
#endif
        }
        plan->DamageMs=std::chrono::duration<double,std::milli>(ts::FastClock::now()-made).count();
        return plan;
    } catch (const std::bad_alloc&) { return {}; }
}

std::optional<int16_t> PickDisplayedObject(const Scene& scene,int x,int y,int radius,int scale) {
    if(!scene.Frame || !scene.Frame->Terrain || scale<1 || radius<0 || radius>8 || x<0 || y<0)
        return std::nullopt;
    const int extent=(radius+scale-1)/scale;
    const int left=std::max(0,x/scale-extent),top=std::max(0,y/scale-extent);
    const int right=std::min(scene.Frame->Width,x/scale+extent+1);
    const int bottom=std::min(scene.Frame->Height,y/scale+extent+1);
    if(left>=right || top>=bottom)return int16_t(0);
    struct Pixel { float depth=-ts::kDepthRange;int16_t owner=0; };
    std::array<Pixel,17*17> pixels{};
    const int pitch=right-left;
    const auto validOwner=[](uint16_t owner) {return owner<=32767?int16_t(owner):int16_t(0);};
    auto place=[&](int px,int py,float depth,bool test,uint16_t owner) {
        auto& pixel=pixels[(py-top)*pitch+px-left];
        if(!test || depth>=pixel.depth) {
            pixel.owner=validOwner(owner);
            if(test)pixel.depth=depth;
        }
    };
    const auto clampDepth=[](float d) {return std::clamp(d,-ts::kDepthRange,ts::kDepthRange);};
    const auto wrap=[](int value,int size,bool repeat) {
        return repeat?((value%size)+size)%size:std::clamp(value,0,size-1);
    };
    for(const auto& command:scene.List.cmds) {
        if((command.kind==ts::DrawKind::Sprite && !command.image) ||
            (command.kind==ts::DrawKind::Mesh && !command.mesh))return std::nullopt;
        const auto bounds=ts::bounds_of(command);
        const int x0=std::max(left,int(std::floor(bounds.x0))),y0=std::max(top,int(std::floor(bounds.y0)));
        const int x1=std::min(right,int(std::ceil(bounds.x1))),y1=std::min(bottom,int(std::ceil(bounds.y1)));
        if(x0>=x1 || y0>=y1)continue;
        if(command.kind==ts::DrawKind::Sprite) {
            // A ground shadow darkens a surface without replacing its hit target.
            if (command.ground_shadow) continue;
            if (!command.image) return std::nullopt;
#if defined(ODH_VITA_TERRAIN_STRIPS)
            // The terrain backdrop has no hit owner and does not write depth.
            if (command.image->TerrainDelta && command.image==scene.Frame->Terrain.get() &&
                !command.owner && command.depth==ts::DepthMode::None) continue;
#endif
            if (!command.image->has_pixels()) return std::nullopt;
            const auto& image=*command.image;
            const bool spriteDepth=command.depth==ts::DepthMode::Sprite;
            if(spriteDepth && image.depth.size()!=image.rgba.size())return std::nullopt;
            const auto tintAlpha=command.color?command.color>>24:255u;
            for(int py=y0;py<y1;++py)for(int px=x0;px<x1;++px) {
                const int sx=command.flip_h?image.width-1-(px-command.x):px-command.x;
                const int sy=command.flip_v?image.height-1-(py-command.y):py-command.y;
                if(sx<command.src_x || sy<command.src_y || sx>=command.src_x+command.src_w ||
                    sy>=command.src_y+command.src_h || sx<0 || sy<0 || sx>=image.width || sy>=image.height)continue;
                const size_t index=size_t(sy)*image.width+sx;
                if((image.rgba[index]>>24)*tintAlpha<261u)continue;
                float depth=clampDepth(command.da*(px+.5f)+command.db*(py+.5f)+command.dc);
                if(spriteDepth)depth=clampDepth(depth+(255-image.depth[index])*ts::kSpriteDepthScale);
                place(px,py,depth,command.depth!=ts::DepthMode::None,command.owner);
            }
        } else if(command.kind==ts::DrawKind::Mesh && command.mesh) {
            for(const auto& tri:command.mesh->tris) {
                const auto ax=tri.px[1]-tri.px[0],ay=tri.py[1]-tri.py[0];
                const auto bx=tri.px[2]-tri.px[0],by=tri.py[2]-tri.py[0];
                const float area=ax*by-ay*bx;
                if(std::abs(area)<1e-6f)continue;
                const int tx0=std::max(x0,int(std::floor(std::min({tri.px[0],tri.px[1],tri.px[2]}))));
                const int ty0=std::max(y0,int(std::floor(std::min({tri.py[0],tri.py[1],tri.py[2]}))));
                const int tx1=std::min(x1,int(std::ceil(std::max({tri.px[0],tri.px[1],tri.px[2]}))));
                const int ty1=std::min(y1,int(std::ceil(std::max({tri.py[0],tri.py[1],tri.py[2]}))));
                if(tx0>=tx1 || ty0>=ty1)continue;
                if(!tri.texture || !tri.texture->has_pixels())return std::nullopt;
                const auto& image=*tri.texture;
                const bool repeat=!(image.width&(image.width-1)) && !(image.height&(image.height-1));
                for(int py=ty0;py<ty1;++py)for(int px=tx0;px<tx1;++px) {
                    const float dx=px+.5f-tri.px[0],dy=py+.5f-tri.py[0];
                    const float w1=(dx*by-dy*bx)/area,w2=(ax*dy-ay*dx)/area,w0=1-w1-w2;
                    if(w0<0 || w1<0 || w2<0)continue;
                    const int sx=wrap(int(std::floor(w0*tri.u[0]+w1*tri.u[1]+w2*tri.u[2])),image.width,repeat);
                    const int sy=wrap(int(std::floor(w0*tri.v[0]+w1*tri.v[1]+w2*tri.v[2])),image.height,repeat);
                    const float alpha=w0*(tri.tint[0]>>24)+w1*(tri.tint[1]>>24)+w2*(tri.tint[2]>>24);
                    if((image.rgba[size_t(sy)*image.width+sx]>>24)*alpha<260.1f)continue;
                    const float depth=w0*clampDepth(tri.dv[0])+w1*clampDepth(tri.dv[1])+w2*clampDepth(tri.dv[2]);
                    place(px,py,depth,true,command.owner);
                }
            }
        } else return std::nullopt;
    }
    int bestDistance=radius+1;
    float bestDepth=-ts::kDepthRange;
    int16_t best=0;
    for(int py=top;py<bottom;++py)for(int px=left;px<right;++px) {
        const auto& pixel=pixels[(py-top)*pitch+px-left];
        if(!pixel.owner)continue;
        const int dx=std::abs(x-std::clamp(x,px*scale,(px+1)*scale-1));
        const int dy=std::abs(y-std::clamp(y,py*scale,(py+1)*scale-1));
        const int distance=std::max(dx,dy);
        if(distance<=radius && (distance<bestDistance || (distance==bestDistance && pixel.depth>bestDepth))) {
            bestDistance=distance;bestDepth=pixel.depth;best=pixel.owner;
        }
    }
    return best;
}

}
