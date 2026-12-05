/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. https://mozilla.org/MPL/2.0/ */
// Resource-free service fixtures. Build with the complete matching engine and
// headers. The argument is a NEW disposable output directory; no game assets
// are read, and these fixtures make no gameplay or save-continuity claim.
#include "app/buy/UICatalog.h"
#include "content/ContentManager.h"
#include "content/TS1ExpansionContent.h"
#include "content/TS1JobProvider.h"
#include "files/FAR1/FAR1Archive.h"
#include "files/formats/iff/IffRawFile.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/CTSS.h"
#include "files/formats/iff/chunks/PIFF.h"
#include "files/formats/iff/chunks/OBJD.h"
#include "files/formats/iff/chunks/STR.h"
#include "files/formats/iff/chunks/SPR2.h"
#include "core/io.h"
#include "files/FilePool.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <functional>
#include <sys/stat.h>
namespace fs=std::filesystem;
using namespace FSO::Files::Formats::IFF;
using namespace FSO::Files::Formats::IFF::Chunks;
using FSO::Content::Content;
using FSO::Content::TS1::TS1ExpansionContent;
using Bytes=std::vector<uint8_t>;
void require(bool b,const std::string& s){if(!b)throw std::runtime_error(s);}
void bytes(const fs::path& p,const Bytes& b){fs::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);f.write((const char*)b.data(),b.size());require(bool(f),"write fixture "+p.string());}
Bytes read(const fs::path& p){Bytes b;require(st::ReadAllBytes(p.string(),b),"read fixture");return b;}
void text(const fs::path&p,const std::string&s){bytes(p,Bytes(s.begin(),s.end()));}
IffRawFile raw(){IffRawFile f;f.Header=Bytes(64);std::string h="IFF FILE 2.5:TYPE FOLLOWED BY SIZE JAMIE DOORNBOS & MAXIS 1";std::copy(h.begin(),h.end(),f.Header.begin());f.HadRsmp=true;f.RsmpIndex=0;return f;}
Bytes strings(const std::vector<std::string>& english,
              const std::vector<std::string>& portuguese = {}) {
 st::Writer writer(st::Endian::Little);
 writer.WriteInt16(-3);
 writer.WriteUInt16(english.size() + portuguese.size());
 auto write = [&](STRLangCode code, const std::vector<std::string>& entries) {
  for (const auto& entry : entries) {
   writer.WriteByte(uint8_t(code));
   writer.WriteNullTerminatedString(entry);
   writer.WriteByte(0);
  }
 };
 write(STRLangCode::EnglishUS, english);
 write(STRLangCode::Portuguese, portuguese);
 return writer.ToArray();
}
Bytes obj(uint32_t guid,bool person=false,bool global=false){OBJD o;o.GUID=guid;o.ObjectType=person?OBJDType::Person:OBJDType::Normal;o.Global=global;o.SubIndex=-1;st::Writer w(st::Endian::Little);o.Write(nullptr,w);return w.ToArray();}
Bytes career(const std::string& n){st::Writer w(st::Endian::Little);w.WriteUInt32(0);w.WriteUInt32(1);w.WriteUInt32(0);w.WriteByte(1);w.WriteNullTerminatedString(n);if(n.size()%2)w.WriteByte(0);w.WriteByte(0);return w.ToArray();}
PIFFEntry replace(const std::string&t,uint16_t id,const Bytes&a,const Bytes&b,uint16_t target=0){PIFFEntry e;e.Type=t;e.ChunkID=id;e.NewChunkID=target?target:id;e.NewDataSize=b.size();e.ChunkLabel="selected";e.ChunkFlags=0x1234;e.Comment="entry comment";PIFFPatch rm;rm.Size=a.size();rm.Mode=PIFFPatchMode::Remove;PIFFPatch add;add.Size=b.size();add.Mode=PIFFPatchMode::Add;add.Data=b;e.Patches={rm,add};return e;}
PIFFEntry remove(const std::string&t,uint16_t id){PIFFEntry e;e.Type=t;e.ChunkID=id;e.EntryType=PIFFEntryType::Remove;return e;}
Bytes piffBytes(const std::string&source,const std::vector<PIFFEntry>& entries,int version){PIFF p;p.SourceIff=source;p.Comment="file comment";p.Entries=entries;st::Writer w(st::Endian::Little);
 if(version==2)p.Write(nullptr,w);else{w.WriteUInt16(version);w.WriteVariableLengthPascalString(source);w.WriteUInt16(entries.size());for(auto&e:entries){w.WriteCString(e.Type,4);w.WriteUInt16(e.ChunkID);w.WriteByte((uint8_t)e.EntryType);if(e.EntryType==PIFFEntryType::Patch){w.WriteVariableLengthPascalString(e.ChunkLabel);w.WriteUInt16(e.ChunkFlags);if(version)w.WriteUInt16(e.NewChunkID);w.WriteUInt32(e.NewDataSize);w.WriteUInt32(e.Patches.size());uint32_t last=0;for(auto&d:e.Patches){w.WriteVarLen(d.Offset-last);last=d.Offset;w.WriteVarLen(d.Size);w.WriteByte((uint8_t)d.Mode);if(d.Mode==PIFFPatchMode::Add)w.WriteBytes(d.Data);}}}}
 return w.ToArray();}
void patch(const fs::path&p,const std::string&source,const std::vector<PIFFEntry>&e,int version=2,const std::vector<IffRawFile::Chunk>&donors={}){auto f=raw();f.Set("PIFF",256,piffBytes(source,e,version));for(auto&d:donors)f.Set(d.Type,d.ID,d.Data,d.Label,d.Flags);bytes(p,f.Write());}
IffRawFile::Chunk donor(const std::string&t,uint16_t id,const Bytes&b){IffRawFile::Chunk c;c.Type=t;c.ID=id;c.Data=b;c.Label="donor";return c;}
void far(const fs::path&p,const std::vector<std::pair<std::string,Bytes>>&files){st::Writer w(st::Endian::Little);w.WriteCString("FAR!byAZ",8);w.WriteUInt32(1);uint32_t table=16;for(auto&f:files)table+=f.second.size();w.WriteUInt32(table);for(auto&f:files)w.WriteBytes(f.second);w.WriteUInt32(files.size());uint32_t off=16;for(auto&f:files){w.WriteUInt32(f.second.size());w.WriteUInt32(f.second.size());w.WriteUInt32(off);w.WriteUInt32(f.first.size());w.WriteBytes(Bytes(f.first.begin(),f.first.end()));off+=f.second.size();}bytes(p,w.ToArray());}
Bytes boundedSprite(uint16_t width,uint16_t height,uint8_t index=1){
 st::Writer body(st::Endian::Little);body.WriteUInt16(width);body.WriteUInt16(height);body.WriteUInt32(3);
 body.WriteUInt16(0);body.WriteUInt16(0);body.WriteUInt16(0);body.WriteUInt16(0);
 body.WriteUInt16(6);body.WriteUInt16(0x2001);body.WriteByte(128);body.WriteByte(index);body.WriteUInt16(0xA000);
 st::Writer sprite(st::Endian::Little);sprite.WriteUInt32(1001);sprite.WriteUInt32(0);sprite.WriteUInt32(1);
 sprite.WriteUInt32(1001);sprite.WriteUInt32(body.ToArray().size());sprite.WriteBytes(body.ToArray());return sprite.ToArray();
}
template<class F>void rejects(F f,const std::string&message){bool rejected=false;try{f();}catch(const std::exception&e){rejected=true;std::cout<<"REJECT "<<message<<" "<<e.what()<<"\n";}require(rejected,message+" was accepted");}
int main(int argc,char**argv){try{require(argc==2||argc==3,"usage: matrix NEW_PRIVATE_DIRECTORY [CASE_FILTER]");fs::path root=fs::absolute(argv[1]);require(!fs::exists(root),"output must be new");fs::create_directories(root);int cases=0;auto test=[&](const std::string&n,const std::function<void()>&f){if(argc==3&&n.find(argv[2])==std::string::npos)return;f();++cases;std::cout<<"PASS "<<n<<"\n";};
 const auto base=strings({"base","10","base description"}), selected=strings({"selected","23","selected description"});
 test("nested-loose-download-index-and-catalog", [&] {
  constexpr uint32_t guid=0xeebca031, outsideGuid=0xeebca032, archiveGuid=0xeebca033;
  const auto install=root/"download-install", cache=root/"download-cache";
  fs::create_directories(cache);
  const auto definition=[](uint32_t id,const char* name){
   OBJD object;
   object.GUID=id;object.ObjectType=OBJDType::Normal;object.SubIndex=-1;
   object.Price=51;object.FunctionFlags=1;object.StackSize=8;object.NumGraphics=1;
   st::Writer payload(st::Endian::Little);object.Write(nullptr,payload);
   auto iff=raw();iff.Set("OBJD",1,payload.ToArray(),name);
   return iff.Write();
  };
  const auto nested=install/"Downloads"/"Fixture"/"Deep";
  const auto objectPath=nested/"Unique.IFF";
  bytes(objectPath,definition(guid,"Loose custom fixture"));
  bytes(nested/"Not-an-object.bak",definition(outsideGuid,"Ignored extension"));
  bytes(install/"outside.iff",definition(outsideGuid,"Outside Downloads"));
  far(install/"Downloads"/"Fixture"/"Pack.far",{{"separate.iff",definition(archiveGuid,"Pack object")}});
#if defined(__linux__) && !defined(__ANDROID__)
  fs::create_symlink(install/"outside.iff",nested/"outside.IFF");
  fs::create_directory_symlink(install/"Downloads",nested/"cycle");
#endif
  auto* content=Content::Get();
  content->SimsCompleteDir=install.string();content->BasePath=install.string();content->CacheDir=cache.string();
  auto& objects=*content->WorldObjects;
  PIFFRegistry::Init("");
  objects.Init(false);
  const auto entry=objects.Entries.find(guid);
  require(entry!=objects.Entries.end() && entry->second.Source==FSO::Content::GameObjectSource::Standalone &&
          fs::path(entry->second.FileName)==objectPath,"nested loose IFF was not indexed");
  require(!objects.Get(outsideGuid,true),"a false extension, link or outside resource entered the index");
  require(objects.Entries.at(archiveGuid).Source==FSO::Content::GameObjectSource::Far,"the FAR route lost its separate definition");
  simapp::UICatalog catalog;
  catalog.Init(cache.string());
  const auto* item=catalog.ByGUID(guid);
  const auto* object=objects.Get(guid,true);
  require(item && object && item->Price==51 && item->Price==object->OBJ->Price &&
          item->FarIndex==-1,"catalog and lot object authority disagree for loose IFF");
  const auto saved=cache/"objects.cache";
  const auto cachedBytes=read(saved);
  fs::rename(objectPath,root/"unique-fixture-preimage.iff");
  objects.Init(false);
  simapp::UICatalog reopened;
  reopened.Init(cache.string());
  require(!objects.Get(guid,true) && !reopened.ByGUID(guid) && reopened.ByGUID(archiveGuid),
          "warm cache kept removed loose content or hid the FAR");
  require(cachedBytes==read(saved),"loose definitions polluted the shared archive cache");
 });
 test("OBJD verification skips unrelated payloads in an unmapped IFF", [&] {
    using FSO::Files::FilePool;
    const auto path = root / "verify" / "definitions.iff";
    auto file = raw();
    file.HadRsmp = false;
    file.Set("BMP_", 10, Bytes(256 * 1024, 0x5a));
    for (const uint32_t guid : {0x1234u, 0x5678u}) {
        file.Set("OBJD", 1, obj(guid), "definition");
        const auto image = file.Write();
        FilePool::CloseAll();
        bytes(path, image);
        const auto before = FilePool::Stats.BytesRead;
        IffFile result;
        result.ReadFromFile(path.string(), 0, uint32_t(image.size()), true, "OBJD");
        const auto* entry = result.Get<OBJD>(1);
        require(entry && entry->GUID == guid, "stale or missing object definition");
        require(FilePool::Stats.BytesRead - before < 16 * 1024, "verification read the bitmap payload");
    }
 });
 test("IFF reuses its read prefix in loose files and FAR slices", [&] {
    using FSO::Files::FilePool;
    constexpr size_t prefix = 8 * 1024;
    const auto savedLanguage = STR::DefaultLangCode;
    STR::DefaultLangCode = STRLangCode::Portuguese;
    const auto readCase = [&](const fs::path& path, int64_t start, size_t length,
                              uint64_t expectedReads, uint64_t expectedBytes, bool deferred) {
        FilePool::CloseAll();
        const auto before = FilePool::Stats;
        IffFile resource;
        resource.ReadCatalogFromFile(path.string(), start, uint32_t(length));
        require(FilePool::Stats.Reads - before.Reads == expectedReads &&
                FilePool::Stats.BytesRead - before.BytesRead == expectedBytes,
                "unexpected reads of an IFF prefix");
        const auto* object = resource.Get<OBJD>(1);
        require(object && object->GUID == 0x1234u, "wrong object in the selected IFF");
        auto* stringsChunk = resource.Get<CTSS>(7);
        require(stringsChunk && stringsChunk->CatalogText[0] == "Mesa",
                "localized name was lost");
        require(FilePool::Stats.Reads - before.Reads == expectedReads + (deferred ? 1 : 0),
                "a mapped string chunk must remain deferred");
    };
    auto item = raw();
    item.HadRsmp = false;
    item.Set("OBJD", 1, obj(0x1234u));
    item.Set("CTSS", 7, strings({"Table"}, {"Mesa"}));
    const auto loose = root / "prefix" / "item.iff";
    const auto small = item.Write();
    bytes(loose, small);
    readCase(loose, 0, small.size(), 1, small.size(), false);

    item.Set("PAD ", 0, Bytes(prefix, 0xCF));
    const auto large = item.Write();
    const auto archived = root / "prefix" / "items.far";
    far(archived, {{"first.iff", small}, {"item.iff", large}});
    FSO::Files::FAR1::FAR1Archive archive(archived.string(), false);
    const auto& entry = archive.GetAllFarEntries().at(1);
    require(entry.DataOffset > 16, "fixture must exercise a nonzero member offset");
    readCase(archived, entry.DataOffset, large.size(), 2, large.size(), false);

    auto mapped = raw();
    mapped.Set("PAD ", 0, Bytes(prefix - 400, 0xAF));
    mapped.Set("OBJD", 1, obj(0x1234u));
    mapped.Set("CTSS", 7, strings({"Table"}, {"Mesa"}));
    mapped.RsmpIndex = 0;
    const auto valid = mapped.Write();
    const auto mappedPath = root / "prefix" / "mapped.iff";
    bytes(mappedPath, valid);
    IffRawFile layout;
    require(layout.Parse(valid), "mapped fixture layout");
    const auto object = layout.Find("OBJD", 1);
    const auto catalogText = layout.Find("CTSS", 7);
    require(object && catalogText && layout.RsmpOrder.size() == 3, "mapped fixture object and resource map");
    // The resource map is first, followed by padding and an OBJD spanning
    // the prefix. The final CTSS remains deferred.
    const auto textSize = 76 + catalogText->Data.size();
    const auto objectEnd = valid.size() - textSize;
    const auto objectStart = objectEnd - 76 - object->Data.size();
    require(objectStart < prefix && objectEnd > prefix, "fixture must cross the prefix");
    readCase(mappedPath, 0, valid.size(), 2, objectEnd, true);
    STR::DefaultLangCode = savedLanguage;
 });
 test("deferred IFF retains exact payload across detach and retry", [&] {
    using FSO::Files::FilePool;
    auto payload = strings({"deferred"});
    payload.resize(512 * 1024, 0xA3);
    for (const size_t padding : {0u, 64u * 1024}) {
        auto fixture = raw();
        fixture.Set("STR#", 42, payload, "large deferred chunk", 0x1234);
        fixture.RsmpIndex = 0;
        auto original = fixture.Write();
        original.resize(original.size() + padding, 0xCD);
        const auto path = (root / (padding ? "padded.iff" : "contiguous.iff")).string();
        bytes(path, original);
        auto resource = IffFile::OpenReadOnly(path);
        auto* rawChunk = resource->SilentListAll().at(0);
        const auto offset = rawChunk->DeferredOffset;
        require(offset >= 0 && rawChunk->DeferredSize == 76 + payload.size() + padding,
                "fixture did not defer the expected range");
        auto damaged = original;
        damaged[size_t(offset)] = '?';
        FilePool::Close(path);
        bytes(path, damaged);
        rejects([&] { IffFile::DetachSource(path); }, "deferred header mismatch");
        require(rawChunk->DeferredOffset == offset && rawChunk->ChunkData.empty(),
                "failed read consumed the deferred offset");
        FilePool::Close(path);
        bytes(path, original);
        const auto before = FilePool::Stats;
        require(IffFile::DetachSource(path) == 1 && rawChunk->DeferredOffset < 0,
                "detach did not materialize the validated chunk");
        require(FilePool::Stats.Reads - before.Reads == 1 &&
                FilePool::Stats.BytesRead - before.BytesRead == 76 + payload.size() + padding,
                "deferred materialization changed the read pattern");
        require(rawChunk->ChunkData == payload && rawChunk->ChunkLabel == "large deferred chunk" &&
                rawChunk->ChunkFlags == 0x1234, "payload or metadata changed on detach");
        require(resource->Get<STR>(42)->GetString(0) == "deferred", "retry lost the decoded string");
    }
 });
 for(int version:{0,1,2})test("wire-v"+std::to_string(version)+"-patch-remove-add-comments",[&]{auto dir=root/("v"+std::to_string(version));auto e=replace("STR#",0,base,selected);PIFFEntry add;add.Type="STR#";add.ChunkID=7;add.EntryType=PIFFEntryType::Add;patch(dir/"a.piff","CASE.IFF",{e,remove("STR#",2),add},version,{donor("STR#",7,strings({"added"}))});PIFFRegistry::Init(dir.string());auto f=raw();f.Set("STR#",0,base);f.Set("STR#",2,base);IffFile a;a.Read(f.Write());a.SetFilename("folder/case.iff");require(a.Get<STR>(0)->GetString(0)=="selected","delta not consumed");require(!a.Get<STR>(2),"remove");require(a.Get<STR>(7)->GetString(0)=="added","add");auto pp=PIFFRegistry::GetPIFFs("case.iff")->front()->Get<PIFF>(256);require(pp->Version==version,"version");if(version==2)require(pp->Comment=="file comment"&&pp->Entries[0].Comment=="entry comment","comments");a.SetFilename("CASE.IFF");rejects([&]{a.SetFilename("else.iff");},"rebind");});
 test("independent-clones-deferred-move-flags-label",[&]{auto dir=root/"clone";patch(dir/"a.piff","clone.iff",{replace("STR#",1,base,selected,3) },2,{donor("STR#",7,base)});PIFFRegistry::Init(dir.string());auto f=raw();f.Set("STR#",1,base);f.Set("STR#",3,strings({"swap"}));bytes(root/"clone.iff",f.Write());auto a=IffFile::OpenReadOnly((root/"clone.iff").string());auto b=IffFile::OpenReadOnly((root/"clone.iff").string());require(a->Get<STR>(3)->SourceOffset==-1,"source invalidation");require(a->Get<STR>(3)->GetString(0)=="selected"&&a->Get<STR>(1)->GetString(0)=="swap","move swap");require(a->Get<STR>(3)->ChunkFlags==0x1234&&a->Get<STR>(3)->ChunkLabel=="selected","metadata");auto ap=a->Get<STR>(7),bp=b->Get<STR>(7);require(ap!=bp&&ap->ChunkParent==a.get()&&bp->ChunkParent==b.get(),"clone ownership");ap->SetString(0,"mutated");require(bp->GetString(0)=="base","shared clone data");auto d=PIFFRegistry::GetPIFFs("clone.iff")->front();require(d->Get<STR>(7)->GetString(0)=="base","donor mutated");});
 test("late-binding-rejected",[&]{PIFFRegistry::Init("");auto f=raw();f.Set("STR#",0,base);IffFile a;a.Read(f.Write());a.Get<STR>(0);auto dir=root/"late";patch(dir/"a.piff","late.iff",{replace("STR#",0,base,selected)});PIFFRegistry::Init(dir.string());rejects([&]{a.SetFilename("late.iff");},"late bind");});
 test("normal-user-composition-root-relative-otf-reinit",[&]{auto dir=root/"User"/"selected-root";patch(dir/"A-normal.piff","case.iff",{replace("STR#",0,base,strings({"earlier normal"}))});patch(dir/"a-normal.piff","case.iff",{replace("STR#",0,base,strings({"normal"}))});patch(dir/"User/a-user.piff","case.iff",{replace("STR#",0,base,strings({"user"}))});patch(dir/"User/b-user.piff","case.iff",{replace("STR#",0,strings({"user"}),selected)});text(dir/"A/CASE.OTF","<T i=\"1\"><K i=\"2\" v=\"11\"/></T>");text(dir/"z/CASE.OTF","<T i=\"1\"><K i=\"2\" v=\"33\"/></T>");PIFFRegistry::Init(dir.string());auto ps=PIFFRegistry::GetPIFFs("CASE.IFF");require(ps&&ps->size()==2,"User suppression relative root");auto f=raw();f.Set("STR#",0,base);IffFile a;a.Read(f.Write());a.SetFilename("case.iff");require(a.Get<STR>(0)->GetString(0)=="selected","User compose");require(PIFFRegistry::GetOTFRewrite("case.otf").find("/z/CASE.OTF")!=std::string::npos,"OTF normalization/ordering");PIFFRegistry::Init(dir.string());require(PIFFRegistry::GetPIFFs("case.iff")->size()==2,"repeat init");PIFFRegistry::Init("");require(!PIFFRegistry::GetPIFFs("case.iff")&&PIFFRegistry::GetOTFRewrite("case.otf").empty(),"clear selection");});
 test("explicit-root-subdir-stat-malformed-errors-visible",[&]{rejects([&]{PIFFRegistry::Init((root/"missing").string());},"missing directory");auto dir=root/"unreadable";fs::create_directories(dir);chmod(dir.c_str(),0000);try{rejects([&]{PIFFRegistry::Init(dir.string());},"unreadable root");}catch(...){chmod(dir.c_str(),0700);throw;}chmod(dir.c_str(),0700);fs::create_directories(dir/"nested");chmod((dir/"nested").c_str(),0000);try{rejects([&]{PIFFRegistry::Init(dir.string());},"unreadable subdirectory");}catch(...){chmod((dir/"nested").c_str(),0700);throw;}chmod((dir/"nested").c_str(),0700);fs::create_symlink(root/"missing",dir/"broken");rejects([&]{PIFFRegistry::Init(dir.string());},"stat failure");fs::remove(dir/"broken");text(dir/"bad.piff","not an IFF");rejects([&]{PIFFRegistry::Init(dir.string());},"malformed IFF");fs::remove(dir/"bad.piff");auto f=raw();auto b=piffBytes("x.iff",{},2);b[0]=3;f.Set("PIFF",256,b);bytes(dir/"bad.piff",f.Write());rejects([&]{PIFFRegistry::Init(dir.string());},"unsupported version");});
 test("extended-normal-compose-and-unknown-type-mode",[&]{auto dir=root/"normal";patch(dir/"a.piff","case.iff",{replace("STR#",0,base,strings({"first"}))});patch(dir/"z.piff","case.iff",{replace("STR#",0,strings({"first"}),selected)});PIFFRegistry::Init(dir.string());auto f=raw();f.Set("STR#",0,base);IffFile a;a.Read(f.Write());a.SetFilename("case.iff");require(a.Get<STR>(0)->GetString(0)=="selected","normal ordering");PIFFEntry bad;bad.Type="STR#";bad.EntryType=static_cast<PIFFEntryType>(3);patch(root/"badtype/a.piff","case.iff",{bad});rejects([&]{PIFFRegistry::Init((root/"badtype").string());},"unknown entry type");auto mode=replace("STR#",0,base,selected);mode.Patches[0].Mode=static_cast<PIFFPatchMode>(7);patch(root/"badmode/a.piff","case.iff",{mode});rejects([&]{PIFFRegistry::Init((root/"badmode").string());},"unknown mode");});
 test("extended-deferred-SPR2-decode-drop-redecode-no-base-reread",[&]{auto sprite=[](int width){st::Writer w(st::Endian::Little);w.WriteUInt32(1001);w.WriteUInt32(0);w.WriteUInt32(1);w.WriteUInt32(1001);w.WriteUInt32(20);w.WriteUInt16(width);w.WriteUInt16(1);w.WriteUInt32(1);w.WriteUInt16(0);w.WriteUInt16(0);w.WriteUInt16(0);w.WriteUInt16(0);w.WriteUInt16(0x8001);w.WriteUInt16(0xA000);return w.ToArray();};auto before=sprite(1),after=sprite(2);auto f=raw();f.Set("SPR2",1,before);bytes(root/"sprite.iff",f.Write());PIFFRegistry::Init("");auto unpatched=IffFile::OpenReadOnly((root/"sprite.iff").string());auto& uf=*unpatched->Get<SPR2>(1)->Frames[0];uf.DecodeIfRequired();require(uf.Width==1&&uf.PalData.size()==1,"unpatched decode");require(uf.DropDecoded()>0,"unpatched drop");uf.DecodeIfRequired();require(uf.Width==1&&uf.PalData.size()==1,"unpatched redecode");unpatched.reset();patch(root/"sprite-patches/a.piff","sprite.iff",{replace("SPR2",1,before,after)});PIFFRegistry::Init((root/"sprite-patches").string());auto selectedFile=IffFile::OpenReadOnly((root/"sprite.iff").string());auto spr=selectedFile->Get<SPR2>(1);require(spr->SourceOffset<0,"patched source offset");auto& sf=*spr->Frames[0];sf.DecodeIfRequired();require(sf.Width==2&&sf.PalData.size()==2&&sf.SrcOffset<0,"selected decode");sf.DropDecoded();sf.DecodeIfRequired();require(sf.Width==2&&sf.PalData.size()==2,"selected drop/reaccess reread base");require(read(root/"sprite.iff")==f.Write(),"commercial fixture changed");});
 test("bounded-SPR2-patched-memory-oversize-before-pixel-buffers",[&]{
  const auto before=boundedSprite(1,1),oversized=boundedSprite(65535,65535);
  auto f=raw();f.Set("SPR2",1,before);bytes(root/"bounded-memory.iff",f.Write());
  patch(root/"bounded-memory-patches/a.piff","bounded-memory.iff",{replace("SPR2",1,before,oversized)});
  PIFFRegistry::Init((root/"bounded-memory-patches").string());
  auto resource=IffFile::OpenReadOnly((root/"bounded-memory.iff").string());auto sprite=resource->Get<SPR2>(1);
  auto& frame=*sprite->Frames[0];require(sprite->SourceOffset<0&&frame.SrcOffset<0&&frame.Width==0,"patched fixture must be cold in memory");
  const auto io=FSO::Files::FilePool::Stats.BytesRead;
  rejects([&]{frame.DecodeIfRequiredBounded(2048,2*1048576,64);},"oversized patched frame");
  rejects([&]{frame.DecodeIfRequiredBounded(2048,2*1048576,16);},"oversized encoded memory frame");
  require(frame.Width==0&&frame.Height==0&&frame.PixelData.empty()&&frame.PalData.empty()&&frame.AlphaData.empty()&&frame.ZBufferData.empty(),"rejected memory frame allocated decoded buffers");
  require(FSO::Files::FilePool::Stats.BytesRead==io,"memory frame unexpectedly reread disk");
  PIFFRegistry::Init("");
 });
 test("bounded-SPR2-disk-oversize-and-encoded-cap-before-read",[&]{
  PIFFRegistry::Init("");auto f=raw();f.Set("SPR2",1,boundedSprite(65535,65535));bytes(root/"bounded-disk.iff",f.Write());
  auto resource=IffFile::OpenReadOnly((root/"bounded-disk.iff").string());auto& frame=*resource->Get<SPR2>(1)->Frames[0];
  require(frame.SrcOffset>=0&&frame.Width==0,"disk fixture must retain real cold frame offset");
  const auto size=frame.SrcSize;frame.SrcSize=65;
  auto io=FSO::Files::FilePool::Stats.BytesRead;
  rejects([&]{frame.DecodeIfRequiredBounded(2048,2*1048576,64);},"encoded disk frame exceeds cap");
  require(FSO::Files::FilePool::Stats.BytesRead==io,"encoded cap checked after disk read");frame.SrcSize=size;
  rejects([&]{frame.DecodeIfRequiredBounded(2048,2*1048576,64);},"oversized disk frame");
  require(FSO::Files::FilePool::Stats.BytesRead-io==size,"bounded frame must read only its capped encoded extent");
  require(frame.Width==0&&frame.Height==0&&frame.PixelData.empty()&&frame.PalData.empty()&&frame.AlphaData.empty()&&frame.ZBufferData.empty(),"rejected disk frame allocated decoded buffers");
 });
 test("bounded-SPR2-valid-selected-memory-disk-cold-warm-equivalence",[&]{
  PIFFRegistry::Init("");const auto before=boundedSprite(1,1,0),selected=boundedSprite(1,1,1);
  st::Writer palette(st::Endian::Little);palette.WriteUInt32(0);palette.WriteUInt32(2);palette.WriteBytes(Bytes(8));
  for(const auto value:{0,0,0,31,127,223})palette.WriteByte(uint8_t(value));
  auto fixture=[&](const Bytes& sprite){auto f=raw();f.Set("SPR2",1,sprite);f.Set("PALT",0,palette.ToArray());return f;};
  bytes(root/"bounded-valid-disk.iff",fixture(selected).Write());
  auto disk=IffFile::OpenReadOnly((root/"bounded-valid-disk.iff").string());auto& df=*disk->Get<SPR2>(1)->Frames[0];
  require(df.Width==0&&df.SrcOffset>=0,"valid disk must start cold");df.DecodeIfRequiredBounded(1,1,64);
  require(df.Width==1&&df.Height==1&&df.Flags==3&&df.ZBufferData.size()==1&&df.ZBufferData[0]==128&&df.ColorAt(0).R==31&&df.ColorAt(0).A==255,"valid native pixels/depth changed");
  const auto pixels=df.ExpandColors();const auto z=df.ZBufferData;
  auto io=FSO::Files::FilePool::Stats.BytesRead;df.DecodeIfRequiredBounded(1,1,64);
  require(FSO::Files::FilePool::Stats.BytesRead==io&&df.ExpandColors()==pixels&&df.ZBufferData==z,"warm bounded frame changed or reread");
  require(df.DropDecoded()>0,"valid disk drop must be real");df.DecodeIfRequiredBounded(1,1,64);
  require(df.ExpandColors()==pixels&&df.ZBufferData==z,"bounded disk reaccess differs");
  bytes(root/"bounded-valid-memory.iff",fixture(before).Write());
  patch(root/"bounded-valid-patches/a.piff","bounded-valid-memory.iff",{replace("SPR2",1,before,selected)});
  PIFFRegistry::Init((root/"bounded-valid-patches").string());
  auto memory=IffFile::OpenReadOnly((root/"bounded-valid-memory.iff").string());auto sprite=memory->Get<SPR2>(1);auto& mf=*sprite->Frames[0];
  require(sprite->SourceOffset<0&&mf.SrcOffset<0&&mf.Width==0,"selected memory frame must start cold");mf.DecodeIfRequiredBounded(1,1,64);
  require(mf.ExpandColors()==pixels&&mf.ZBufferData==z&&mf.Flags==df.Flags,"patched memory/disk bounded decode differs");
  io=FSO::Files::FilePool::Stats.BytesRead;mf.DecodeIfRequiredBounded(1,1,64);
  require(FSO::Files::FilePool::Stats.BytesRead==io&&mf.ExpandColors()==pixels&&mf.ZBufferData==z,"warm selected frame changed or reread base");
  PIFFRegistry::Init("");
 });
 test("extended-global-OTF-selected-consumer-unavailable-visible",[&]{auto data=root/"globals-data",dir=root/"globals-patches";auto f=raw();f.Set("STR#",0,base);far(data/"GameData/Global/Global.far",{{"global.iff",f.Write()}});patch(dir/"global.piff","global.iff",{replace("STR#",0,base,selected)});text(dir/"global.otf","<T i=\"1\"><K i=\"2\" v=\"33\"/></T>");auto c=Content::Get();c->SimsCompleteDir=data.string();c->BasePath=data.string();PIFFRegistry::Init(dir.string());c->WorldObjectGlobals->Init();auto g=c->WorldObjectGlobals->Get("global",true);require(g&&g->Resource->Iff->Get<STR>(0)->GetString(0)=="selected","global PIFF binding");require(g->Resource->Tuning->GetTable(1)->GetKey(2)->Value==33,"global OTF consumer");c->WorldObjectGlobals->Init();fs::remove(dir/"global.otf");rejects([&]{c->WorldObjectGlobals->Get("global",true);},"missing selected global OTF");});
 auto data=root/"data",cache=root/"cache",patches=root/"provider-patches";fs::create_directories(cache);auto a=raw();a.Set("OBJD",1,obj(100));auto b=raw();b.Set("OBJD",2,obj(100));b.Set("OBJD",4,obj(200,true,true));auto later=raw();later.Set("OBJD",9,obj(500));auto zeta=raw();zeta.Set("OBJD",8,obj(800));auto work=raw();work.Set("CARR",1,career("BaseCareer"));work.Set("STR#",1,strings({"Base career text"}));const auto patternBase = strings({"base","10","base description"}, {"base PT","11","base description PT"});
 const auto patternSelected = strings({"selected","23","selected description"}, {"selected PT","24","selected description PT"});
 auto wall=raw();wall.Set("STR#",0,patternBase);far(data/"GameData/Objects/Objects.far",{{"same.iff",a.Write()},{"zeta.iff",zeta.Write()}});far(data/"ExpansionPack/ExpansionPack.far",{{"same.iff",b.Write()},{"later.iff",later.Write()},{"work.iff",work.Write()},{"wall.wll",wall.Write()},{"floor.flr",wall.Write()}});
 patch(patches/"same.piff","same.iff",{remove("OBJD",1)},2,{donor("OBJD",3,obj(300)),donor("OBJD",5,obj(500)),donor("OBJD",6,obj(600))});patch(patches/"zeta.piff","zeta.iff",{},2,{donor("OBJD",6,obj(600))});patch(patches/"work.piff","work.iff",{remove("CARR",1),replace("STR#",1,strings({"Base career text"}),strings({"Selected career text"}))},2,{donor("CARR",2,career("SelectedCareer")),donor("STR#",2,strings({"Added career text"}))});patch(patches/"wall.piff","wall.wll",{replace("STR#",0,patternBase,patternSelected)});patch(patches/"floor.piff","floor.flr",{replace("STR#",0,patternBase,patternSelected)});text(patches/"same.otf","<T i=\"1\"><K i=\"2\" v=\"33\"/></T>");
 auto c=Content::Get();c->SimsCompleteDir=data.string();c->BasePath=data.string();c->CacheDir=cache.string();
 auto setup=[&](bool selectedPatches){PIFFRegistry::Init(selectedPatches?patches.string():"");c->WorldObjects->Init(false);};
 auto snapshot=[&]{std::string s;for(uint32_t id:{100,200,300,500,600,800}){auto i=c->WorldObjects->Entries.find(id);require(i!=c->WorldObjects->Entries.end(),"missing GUID "+std::to_string(id));auto o=c->WorldObjects->Get(id,true);require(o&&o->OBJ->GUID==id,"index/load mismatch");s+=std::to_string(id)+":"+std::to_string(i->second.FarIndex)+":"+i->second.FileName+";";}return s;};std::string cold;Bytes baseCache;
 test("OBJD-cold-all-FAR-duplicates-collisions-fallback-indices",[&]{setup(true);cold=snapshot();auto&p=*c->WorldObjects;require(p.Entries.at(100).FarIndex==1,"removed winner fallback");require(p.Entries.at(200).FarIndex==1&&p.PersonGUIDs.count(200),"later distinct GUID/person");require(p.Entries.at(500).FarIndex==0&&p.Entries.at(500).FileName=="same","earlier addition winner");require(p.Entries.at(600).FarIndex==0&&p.Entries.at(600).FileName=="same","two additions data-order");require(p.Get(uint32_t(300),true)->Resource->Tuning->GetTable(1)->GetKey(2)->Value==33,"object OTF consumer");baseCache=read(cache/"objects.cache");});
 test("OBJD-warm-equivalence-base-cache-not-polluted",[&]{setup(true);require(snapshot()==cold,"cold/warm difference");require(read(cache/"objects.cache")==baseCache,"overlay persisted");});
 test("career-full-map-CARR-STR-add-remove-archive-and-loose",[&]{FSO::Content::TS1::TS1JobProvider jobs(c);jobs.Init();require(!jobs.GetJob(1)&&jobs.GetJob(2)&&jobs.GetJob(2)->Name=="SelectedCareer","career add remove");require(jobs.JobStrings(1)->GetString(0)=="Selected career text"&&jobs.JobStrings(2)->GetString(0)=="Added career text","career strings");bytes(root/"work.iff",work.Write());IffFile loose((root/"work.iff").string());require(!loose.Get<CARR>(1)&&loose.Get<CARR>(2)->Name=="SelectedCareer"&&loose.Get<STR>(2)->GetString(0)=="Added career text","loose/archive mismatch");});
 for(auto ext:{".wll",".flr"})test(std::string("wallfloor-cold-warm-overlay-clear-")+ext,[&]{auto coldList=TS1ExpansionContent::ListArchiveItems(c,ext);require(coldList.size()==1&&coldList[0].Name=="selected"&&coldList[0].Price==23,"cold overlay");auto cacheBytes=read(cache/(std::string("wallfloor")+std::string(ext).substr(1)+".cache"));auto warm=TS1ExpansionContent::ListArchiveItems(c,ext);require(warm[0].Name=="selected","warm overlay");auto iff=TS1ExpansionContent::LoadArchiveIff(c,TS1ExpansionContent::MakeReference(warm[0]));require(iff->Get<STR>(0)->GetString(0)==warm[0].Name,"lazy selected resource");iff.reset();PIFFRegistry::Init("");auto unselected=TS1ExpansionContent::ListArchiveItems(c,ext);require(unselected[0].Name=="base"&&unselected[0].Price==10,"clear restores base");require(read(cache/(std::string("wallfloor")+std::string(ext).substr(1)+".cache"))==cacheBytes,"base cache polluted");PIFFRegistry::Init(patches.string());});
 for (const auto* ext : {".wll", ".flr"}) {
  test(std::string("wallfloor-shared-cache-language-switch-") + ext, [&] {
   const auto previous = STR::DefaultLangCode;
   const auto path = cache / (std::string("wallfloor") + (ext + 1) + ".cache");
   setup(false);
   auto expect = [&](STRLangCode code, const char* name, int price, const char* description) {
    STR::DefaultLangCode = code;
    const auto items = TS1ExpansionContent::ListArchiveItems(c, ext);
    require(items.size() == 1 && items[0].Name == name && items[0].Price == price &&
            items[0].Description == description, "cache resolved strings for a different locale");
   };
   // Seed the old wire format with the other locale's metadata.
   text(path, "STWF1 " + std::to_string(c->WorldObjects->Archives.size()) +
        " 1\nfar:1:" + (ext[1] == 'w' ? "wall.wll" : "floor.flr") +
        "\tbase PT\t11\tbase description PT\n");
   expect(STRLangCode::EnglishUS, "base", 10, "base description");
   const auto english = read(path);
   expect(STRLangCode::Portuguese, "base PT", 11, "base description PT");
   const auto portuguese = read(path);
   require(english != portuguese, "locale has to replace the cached metadata");
   PIFFRegistry::Init(patches.string());
   expect(STRLangCode::Portuguese, "selected PT", 24, "selected description PT");
   require(read(path) == portuguese, "selected patch polluted base cache");
   PIFFRegistry::Init("");
   expect(STRLangCode::EnglishUS, "base", 10, "base description");
   require(read(path) == english, "round trip did not restore English base metadata");
   STR::DefaultLangCode = previous;
   PIFFRegistry::Init(patches.string());
  });
 }
 test("loose-index-final-load-override-new-GUID",[&]{auto loose=raw();loose.Set("OBJD",1,obj(500));bytes(data/"Downloads/loose.iff",loose.Write());patch(patches/"loose.piff","loose.iff",{},2,{donor("OBJD",2,obj(900))});setup(true);require(c->WorldObjects->Get(uint32_t(900),true)&&c->WorldObjects->Get(uint32_t(500),true),"loose selected added GUID");require(c->WorldObjects->Entries.at(500).Source==FSO::Content::GameObjectSource::Standalone,"loose override");});
 test("final-object-OTF-unavailable-visible-and-unrelated-negative",[&]{setup(true);fs::remove(patches/"same.otf");rejects([&]{c->WorldObjects->Get(uint32_t(300),true);},"missing selected object OTF");auto f=raw();f.Set("STR#",0,base);IffFile unrelated;unrelated.Read(f.Write());unrelated.SetFilename("unrelated.iff");require(unrelated.Get<STR>(0)->GetString(0)=="base","unrelated resource patched");});
 test("NPC costume and localized name, character file and patch", [&] {
  const fs::path install = root / "npc-install", npcCache = root / "npc-cache";
  fs::create_directories(npcCache);
  auto stringsFor = [](const std::string& portugueseBody) {
   st::Writer w(st::Endian::Little);
   w.WriteInt16(-3); w.WriteUInt16(24);
   for (const int language : {1, 14}) {
    for (int i = 0; i < 12; ++i) {
     w.WriteByte(language);
     std::string value;
     if (i == 1) value = language == 1 ? "authored-costume" : portugueseBody;
     if (i == 11) value = language == 1 ? "Mystery" : "Misterio";
     w.WriteNullTerminatedString(value); w.WriteByte(0);
    }
   }
   return w.ToArray();
  };
  auto npc = raw();
  npc.Set("OBJD", 1, obj(0xabad00, true)); // synthetic OBJD uses BodyStringID zero
  const auto packaged = stringsFor("unused-template");
  npc.Set("STR#", 0, packaged);
  far(install / "ExpansionPack7/ExpansionPack7.far", {{"actor.iff", npc.Write()}});
  c->SimsCompleteDir = install.string();
  c->CacheDir = npcCache.string();
  STR::DefaultLangCode = STRLangCode::Portuguese;
  PIFFRegistry::Init("");
  auto load = [&](bool ts1 = true) {
   auto* actor = c->WorldObjects->Get(uint32_t(0xabad00), ts1);
   require(actor != nullptr, "missing NPC fixture");
   return actor->Resource->Get<STR>(actor->OBJ->BodyStringID);
  };
  c->WorldObjects->Init(false);
  auto* body = load(false); // Saved-lot preloading can be the first lookup.
  require(load() == body, "runtime did not reuse the preloaded resource");
  require(body && body->GetString(1) == "authored-costume" && body->GetString(11) == "Misterio", "base NPC outfit or localized name lost");
  require(body->GetString(1, STRLangCode::Portuguese) == "unused-template", "original resource row changed");
  const auto custom = stringsFor("custom-costume");
  auto dir = root / "npc-patch";
  patch(dir / "actor.piff", "actor.iff", {replace("STR#", 0, packaged, custom)});
  PIFFRegistry::Init(dir.string());
  c->WorldObjects->Init(false);
  require(load()->GetString(1) == "custom-costume", "localized PIFF override lost");
  PIFFRegistry::Init("");
  c->WorldObjects->Init(false);
  npc.Set("STR#", 0, stringsFor("saved-costume"));
  auto personal = root / "UserData/Characters/User00001.iff";
  bytes(personal, npc.Write());
  c->WorldObjects->AddStandaloneIff(personal.string(), true, true);
  require(load()->GetString(1) == "saved-costume", "character file costume lost");
  STR::DefaultLangCode = STRLangCode::EnglishUS;
 });
 test("catalog-definition-overlay-cold-warm-and-clear",[&]{
  const auto game=root/"catalog-data", cacheDir=root/"catalog-cache", edits=root/"catalog-patches";
  fs::create_directories(cacheDir);
  auto definition=[](uint32_t guid,uint16_t price,uint16_t category) {
   OBJD object;
   object.GUID=guid;
   object.ObjectType=OBJDType::Normal;
   object.NumGraphics=1;
   object.Price=price;
   object.FunctionFlags=category;
   object.CatalogStringsID=2;
   st::Writer payload(st::Endian::Little);
   object.Write(nullptr,payload);
   return payload.ToArray();
  };
  const auto seat=definition(1000,50,1), desk=definition(1001,80,2), light=definition(1002,100,0x80);
  auto archive=raw();
  archive.Set("OBJD",1,seat,"Seat");
  archive.Set("OBJD",2,desk,"Desk");
  archive.Set("OBJD",3,light,"Light");
  archive.Set("OBJD",5,definition(1004,175,1),"Original counter");
  archive.Set("OBJD",6,definition(1005,20,0),"Hidden");
  far(game/"GameData/Objects/Objects.far",{{"fixtures/catalog.iff",archive.Write()}});
  auto expansion=raw();
  expansion.Set("OBJD",1,definition(1004,225,2),"Expansion counter");
  far(game/"ExpansionPack/ExpansionPack.far",{{"expansion.iff",expansion.Write()}});
  auto loose=raw();
  loose.Set("OBJD",1,definition(2000,70,1),"Custom seat");
  const auto loosePath=game/"custom.iff";
  bytes(loosePath,loose.Write());
  patch(edits/"catalog.piff","catalog.iff",
        {replace("OBJD",1,seat,definition(1000,125,2)),remove("OBJD",2),remove("OBJD",5)},2,
        {donor("OBJD",4,definition(1003,95,1)),donor("OBJD",7,definition(1005,75,1))});
  patch(edits/"custom.piff","custom.iff",{},2,{donor("OBJD",4,definition(2001,150,1))});
  const auto looseOnly=root/"catalog-loose-only";
  bytes(looseOnly/"custom.piff",read(edits/"custom.piff"));
  auto* provider=c->WorldObjects.get();
  c->SimsCompleteDir=game.string();
  c->BasePath=game.string();
  c->CacheDir=cacheDir.string();
  auto load=[&](const fs::path& selectedPatches){
   PIFFRegistry::Init(selectedPatches.string());
   provider->Init(false);
   require(provider->AddStandaloneIff(loosePath.string(),true)>0,"loose definitions");
   simapp::UICatalog catalog;
   catalog.Init(cacheDir.string());
   return catalog;
  };
  auto checkBase=[](const simapp::UICatalog& catalog){
   auto seat=catalog.ByGUID(1000);
   require(seat&&seat->Price==50&&seat->FunctionFlags==1,"base seat");
   require(catalog.ByGUID(1001)&&catalog.ByGUID(1002)&&catalog.ByGUID(2000),"base membership");
   require(!catalog.ByGUID(1003)&&!catalog.ByGUID(2001),"patch membership leaked");
   auto counter=catalog.ByGUID(1004);
   require(counter&&counter->Price==175&&!catalog.ByGUID(1005),"base archive winners");
  };
  auto checkOverlay=[&](const simapp::UICatalog& catalog){
   auto seat=catalog.ByGUID(1000);
   require(seat&&seat->Price==125&&seat->FunctionFlags==2,"patched seat price and category");
   require(!catalog.ByGUID(1001)&&catalog.ByGUID(1002)&&catalog.ByGUID(2000),"effective membership");
   auto counter=catalog.ByGUID(1004);
   require(counter&&counter->Price==225&&counter->FarIndex==1,"fallback archive winner");
   require(!catalog.ByGUID(1005),"later visible duplicate leaked past hidden winner");
   for(const auto guid:{1003u,2001u}){
    auto entry=catalog.ByGUID(guid);
    auto object=provider->Get(guid,true);
    require(entry&&object&&entry->Price==object->OBJ->Price,"added definition unavailable in catalog");
   }
  };
  checkOverlay(load(edits));
  require(!fs::exists(cacheDir/"catalog.cache"),"cold overlay wrote a shared cache");
  checkBase(load({}));
  const auto cacheBytes=read(cacheDir/"catalog.cache");
  checkOverlay(load(edits));
  require(read(cacheDir/"catalog.cache")==cacheBytes,"warm overlay changed base cache");
  auto onlyLoose=load(looseOnly);
  require(onlyLoose.ByGUID(2001)&&onlyLoose.ByGUID(1001)&&!onlyLoose.ByGUID(1003),"loose-only overlay");
  require(read(cacheDir/"catalog.cache")==cacheBytes,"loose-only overlay changed base cache");
  checkBase(load({}));
 });
 test("catalog-archive-layout-invalidates-warm-cache",[&]{
  const auto game=root/"layout-game", relocated=root/"layout-copy", cacheDir=root/"layout-cache";
  const auto archivePath=fs::path("GameData/Objects/Objects.far");
  fs::create_directories(cacheDir);
  auto writeArchive=[&](const fs::path& installation,const std::string& member,uint32_t extraGuid,uint16_t price){
   auto archive=raw();
   auto definition=[&](uint32_t guid,uint16_t value){
    OBJD object;
    object.GUID=guid;
    object.ObjectType=OBJDType::Normal;
    object.NumGraphics=1;
    object.Price=value;
    object.FunctionFlags=1;
    st::Writer payload(st::Endian::Little);
    object.Write(nullptr,payload);
    return payload.ToArray();
   };
   archive.Set("OBJD",1,definition(3000,price),"Chair");
   archive.Set("OBJD",2,definition(extraGuid,100),"Desk");
   far(installation/archivePath,{{member,archive.Write()}});
  };
  writeArchive(game,"first.iff",3001,50);
  auto* provider=c->WorldObjects.get();
  PIFFRegistry::Init("");
  c->CacheDir=cacheDir.string();
  bool scanned=false;
  provider->ScanProgress=[&](size_t,size_t){scanned=true;};
  auto load=[&](const fs::path& installation){
   scanned=false;
   c->SimsCompleteDir=installation.string();
   c->BasePath=installation.string();
   provider->Init(false);
   simapp::UICatalog catalog;
   catalog.Init(cacheDir.string());
   return catalog;
  };
  auto initial=load(game);
  require(scanned&&initial.ByGUID(3000)&&initial.ByGUID(3000)->Price==50,"cold synthetic catalog");
  fs::create_directories((relocated/archivePath).parent_path());
  fs::copy_file(game/archivePath,relocated/archivePath);
  const auto catalogPath=cacheDir/"catalog.cache";
  auto catalogCache=read(catalogPath);
  const auto firstNewline=std::find(catalogCache.begin(),catalogCache.end(),'\n');
  require(firstNewline!=catalogCache.end(),"complete catalog header");
  catalogCache.insert(firstNewline,' ');
  bytes(catalogPath,catalogCache);
  auto readStart=FSO::Files::FilePool::Stats.BytesRead;
  auto warm=load(relocated);
  const auto relocationReads=FSO::Files::FilePool::Stats.BytesRead-readStart;
  require(!scanned&&warm.ByGUID(3001),"relocated archives should reuse the index");
  require(read(catalogPath)==catalogCache,"relocated archives should reuse the catalog cache");
  const auto relocatedArchive=relocated/archivePath;
  const auto relocatedTime=fs::last_write_time(relocatedArchive);
  const auto relocatedSize=fs::file_size(relocatedArchive);
  const auto layout=provider->Archives.front().Far->LayoutSignature();
  const auto replacement=root/"layout-replacement";
  FSO::Files::FilePool::Close(relocatedArchive.string());
  writeArchive(replacement,"first.iff",3001,63);
  fs::last_write_time(replacement/archivePath,relocatedTime);
  fs::rename(replacement/archivePath,relocatedArchive);
  require(fs::file_size(relocatedArchive)==relocatedSize,"price update must keep archive size");
  require(fs::last_write_time(relocatedArchive)==relocatedTime,"price replacement must keep its timestamp");
  auto repriced=load(relocated);
  require(provider->Archives.front().Far->LayoutSignature()==layout,"price update must keep archive layout");
  require(repriced.ByGUID(3000)&&repriced.ByGUID(3000)->Price==63,"same-layout price update must refresh buy price");
  writeArchive(relocated,"first.iff",3002,63);
  auto replacedDefinition=load(relocated);
  require(provider->Archives.front().Far->LayoutSignature()==layout,"definition update must keep archive layout");
  require(replacedDefinition.ByGUID(3002)&&!replacedDefinition.ByGUID(3001),"same-layout definition update must refresh buy membership");
  readStart=FSO::Files::FilePool::Stats.BytesRead;
  auto warmAgain=load(relocated);
  const auto warmReads=FSO::Files::FilePool::Stats.BytesRead-readStart;
  require(!scanned&&warmAgain.ByGUID(3002),"reopening unchanged replacement must reuse the index");
  require(warmReads < relocationReads,"unchanged archive should skip payload verification");
  std::cout<<"CACHE_READS relocated="<<relocationReads<<" unchanged="<<warmReads<<'\n';
  const auto size=fs::file_size(game/archivePath);
  FSO::Files::FilePool::Close((game/archivePath).string());
  writeArchive(game,"other.iff",3003,75);
  require(fs::file_size(game/archivePath)==size,"replacement must keep the size and object count");
  auto replaced=load(game);
  require(scanned&&provider->Entries.count(3003)&&!provider->Entries.count(3002),"changed archive must rebuild the object index");
  require(replaced.ByGUID(3003)&&!replaced.ByGUID(3002),"changed archive must refresh buy membership");
  require(replaced.ByGUID(3000)&&replaced.ByGUID(3000)->Price==75,"changed archive must refresh buy price");
  const auto index=cacheDir/"objects.cache";
  auto cached=read(index);
  require(cached.size()>1&&cached.back()=='\n',"complete index");
  cached.pop_back();
  while(!cached.empty()&&cached.back()!='\n') cached.pop_back();
  bytes(index,cached);
  auto repaired=load(game);
  require(scanned&&repaired.ByGUID(3003)&&repaired.ByGUID(3000),"truncated index must rebuild");
  provider->ScanProgress=nullptr;
 });
 for (const auto* ext : {".wll", ".flr"}) {
  test(std::string("wallfloor-archive-replacement-") + ext, [&] {
   const std::string suffix=ext+1;
   const auto game=root/("pattern-source-"+suffix);
   const auto replacement=root/("pattern-replacement-"+suffix);
   const auto cacheDir=root/("pattern-cache-"+suffix);
   const auto archive=fs::path("GameData/Objects/Objects.far");
   fs::create_directories(cacheDir);
   const auto makeArchive=[&](const fs::path& install, const std::vector<std::string>& values) {
    auto object=raw();
    object.Set("OBJD",1,obj(6500));
    auto first=raw();
    first.Set("STR#",0,strings(values));
    auto second=raw();
    second.Set("STR#",0,strings({"Second","5","Second details"}));
    far(install/archive,{{"object.iff",object.Write()},
        {"first"+std::string(ext),first.Write()},{"second"+std::string(ext),second.Write()}});
   };
   makeArchive(game,{"First","10","Old details"});
   PIFFRegistry::Init("");
   c->SimsCompleteDir=game.string();
   c->BasePath=game.string();
   c->CacheDir=cacheDir.string();
   STR::DefaultLangCode=STRLangCode::EnglishUS;
   c->WorldObjects->Init(false);
   auto list=[&] { return TS1ExpansionContent::ListArchiveItems(c,ext); };
   const auto initial=list();
   require(initial.size()==2 && initial[0].Name=="First" && initial[0].Price==10,"initial pattern");
   const auto size=fs::file_size(game/archive);
   const auto time=fs::last_write_time(game/archive);
   const auto layout=c->WorldObjects->ArchiveLayoutSignature();
   const auto definitions=c->WorldObjects->ArchiveDefinitionSignature();
   makeArchive(replacement,{"Fresh","27","New details"});
   fs::last_write_time(replacement/archive,time);
   FSO::Files::FilePool::Close((game/archive).string());
   fs::rename(replacement/archive,game/archive);
   c->WorldObjects->Init(false);
   require(size==fs::file_size(game/archive) && time==fs::last_write_time(game/archive) &&
           layout==c->WorldObjects->ArchiveLayoutSignature() &&
           definitions==c->WorldObjects->ArchiveDefinitionSignature(),"mutation must preserve size, time, layout and OBJDs");
   const auto updated=list();
   require(updated.size()==2 && updated[0].Name=="Fresh" && updated[0].Price==27 &&
           updated[0].Description=="New details" && updated[1].Price==5,"same-layout update left stale pattern metadata");
   const auto actual=TS1ExpansionContent::LoadArchiveIff(c,TS1ExpansionContent::MakeReference(updated[0]));
   require(actual && actual->Get<STR>(0)->GetString(0)==updated[0].Name,"cached metadata differs from the actual resource");
   const auto cacheFile=cacheDir/("wallfloor"+suffix+".cache");
   const auto complete=read(cacheFile);
   const auto previousReads=FSO::Files::FilePool::Stats.BytesRead;
   require(list()[0].Price==27 && FSO::Files::FilePool::Stats.BytesRead-previousReads==complete.size(),
           "unchanged warm catalog reread its archived patterns");
   const std::string contents(complete.begin(),complete.end());
   const auto firstRow=contents.find('\n')+1;
   const auto secondRow=contents.find('\n',firstRow)+1;
   const auto firstPrice=contents.find("\t27\t",firstRow);
   require(firstRow>0 && secondRow>firstRow && firstPrice<secondRow,"expected complete test cache");
   auto badPrice=contents;
   badPrice.replace(firstPrice+1,2,"2x");
   for (const auto& damaged : {contents.substr(0,secondRow), contents.substr(0,secondRow)+
           contents.substr(firstRow,secondRow-firstRow),badPrice,contents.substr(0,contents.size()-1)}) {
    text(cacheFile,damaged);
    const auto repaired=list();
    require(repaired.size()==2 && repaired[0].Price==27 && repaired[1].Name=="Second" &&
            repaired[1].Price==5 && read(cacheFile)==complete,"damaged pattern cache was not rebuilt");
   }
   // A provider that cannot establish a file identity still reuses the
   // catalog. This fixture supplies its already opened archives directly.
   auto provider=std::move(c->WorldObjects);
   c->WorldObjects=std::make_unique<FSO::Content::WorldObjectProvider>(c);
   provider->Archives.swap(c->WorldObjects->Archives);
   // A previous run on SD can leave a complete cache with matching layout,
   // locale and zero filesystem identity but different strings in the FAR.
   auto zeroHeader = contents.substr(0, firstRow);
   const auto countSeparator = zeroHeader.rfind(' ');
   const auto identityStart = zeroHeader.rfind(' ', countSeparator - 1) + 1;
   zeroHeader.replace(identityStart, countSeparator - identityStart, "0");
   auto staleRows = contents.substr(firstRow);
   staleRows.replace(staleRows.find("\t27\t") + 1, 2, "87");
   text(cacheFile, zeroHeader + staleRows);
   require(!c->WorldObjects->ArchiveIdentityStamp() && list()[0].Price==27,"identity-free catalog refresh");
   const auto fallback=read(cacheFile);
   const auto beforeFallback=FSO::Files::FilePool::Stats.BytesRead;
   require(list()[0].Price==27 && FSO::Files::FilePool::Stats.BytesRead-beforeFallback==fallback.size(),
           "missing filesystem identity disabled the warm catalog");
   provider->Archives.swap(c->WorldObjects->Archives);
   c->WorldObjects=std::move(provider);
  });
 }
 PIFFRegistry::Init("");std::cout<<"MATRIX_COMPLETE cases="<<cases<<" fixtures-only\n";return 0;
 }catch(const std::exception&e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
