/*
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
 * If a copy of the MPL was not distributed with this file, You can obtain one at
 * http://mozilla.org/MPL/2.0/.
 */
// TS1(sims): see TS1ExpansionContent.h
#include "files/SafeFile.h" // FIX(sims) SAVE
#include "content/TS1ExpansionContent.h"
#include "content/ContentManager.h"
#include "files/formats/iff/IffFile.h"
#include "files/formats/iff/PIFFRegistry.h"
#include "files/formats/iff/chunks/STR.h"
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string_view>

namespace FSO { namespace Content { namespace TS1 {

using FSO::Files::Formats::IFF::IffFile;
using FSO::Files::Formats::IFF::Chunks::STR;

static std::string Clean(std::string s) {
    for (auto& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

static std::string KeyOf(const std::string& entry) {
    auto slash = entry.find_last_of("\\/");
    auto n = (slash == std::string::npos) ? entry : entry.substr(slash + 1);
    auto dot = n.find('.');
    if (dot != std::string::npos) n = n.substr(0, dot);
    return ToLowerInvariant(n);
}

static void SetPatternMetadata(TS1ExpansionContent::ArchiveItem& item, STR* strings) {
    const int count = strings ? strings->Length() : 0;
    item.Name = count > 0 ? Clean(strings->GetString(0)) : std::string();
    item.Price = count > 1 ? atoi(strings->GetString(1).c_str()) : 0;
    item.Description = count > 2 ? Clean(strings->GetString(2)) : std::string();
}

static bool ReadPatternCache(const std::string& path, const std::string& header,
        std::vector<TS1ExpansionContent::ArchiveItem>& items, bool compareOnly = false) {
    std::vector<uint8_t> bytes;
    if (!ReadAllBytes(path, bytes) || bytes.empty()) return false;
    std::string_view rows(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const auto headerEnd = rows.find('\n');
    if (headerEnd == std::string_view::npos || rows.substr(0, headerEnd) != header) return false;
    rows.remove_prefix(headerEnd + 1);
    // The writer emits exactly one row in manifest order for each entry.
    for (auto& item : items) {
        const auto end = rows.find('\n');
        if (end == std::string_view::npos) return false;
        const auto line = rows.substr(0, end);
        rows.remove_prefix(end + 1);
        std::array<size_t, 3> tabs;
        size_t from = 0;
        for (auto& tab : tabs) {
            tab = line.find('\t', from);
            if (tab == std::string_view::npos) return false;
            from = tab + 1;
        }
        if (line.substr(0, tabs[0]) != TS1ExpansionContent::MakeReference(item) ||
            line.find('\t', from) != std::string_view::npos) return false;
        const auto* priceStart = line.data() + tabs[1] + 1;
        const auto* priceEnd = line.data() + tabs[2];
        int32_t price;
        const auto parsed = std::from_chars(priceStart, priceEnd, price);
        if (parsed.ec != std::errc{} || parsed.ptr != priceEnd) return false;
        const auto name = line.substr(tabs[0] + 1, tabs[1] - tabs[0] - 1);
        const auto description = line.substr(from);
        if (compareOnly) {
            if (item.Name != name || item.Price != price || item.Description != description) return false;
        } else {
            item.Name = name;
            item.Price = price;
            item.Description = description;
        }
    }
    return rows.empty();
}

std::string TS1ExpansionContent::MakeReference(const ArchiveItem& item)
{
    return "far:" + std::to_string(item.Far) + ":" + item.Entry;
}

std::unique_ptr<IffFile> TS1ExpansionContent::LoadArchiveIff(Content* content, const std::string& reference)
{
    if (!IsArchiveReference(reference) || content == nullptr || !content->WorldObjects) return nullptr;
    auto colon = reference.find(':', 4);
    if (colon == std::string::npos) return nullptr;
    int32_t far = atoi(reference.substr(4, colon - 4).c_str());
    auto entry = reference.substr(colon + 1);
    auto& archives = content->WorldObjects->Archives;
    if (far < 0 || far >= (int32_t)archives.size()) return nullptr;
    auto it = archives[(size_t)far].EntriesByName.find(ToLowerInvariant(entry));
    if (it == archives[(size_t)far].EntriesByName.end()) return nullptr;
    std::unique_ptr<IffFile> iff(new IffFile());
    try { iff->ReadFromFile(archives[(size_t)far].Path, it->second.DataOffset, (uint32_t)it->second.DataLength, IffFile::DEFER_HEAVY_CHUNKS); } // TS1(sims)
    catch (...) { return nullptr; }
    iff->SetFilename(entry);
    return iff;
}

std::vector<TS1ExpansionContent::ArchiveItem> TS1ExpansionContent::ListArchiveItems(Content* content, const std::string& ext)
{
    std::vector<ArchiveItem> result;
    if (content == nullptr || !content->WorldObjects) return result;
    auto& archives = content->WorldObjects->Archives;
    for (size_t fi = 0; fi < archives.size(); fi++) {
        std::map<std::string, std::string> sorted; // lower name -> real entry name, sorted (the far order is arbitrary)
        for (auto& kv : archives[fi].EntriesByName) {
            auto& l = kv.first;
            if (l.size() > ext.size() && l.compare(l.size() - ext.size(), ext.size(), ext) == 0) sorted[l] = kv.second.Filename;
        }
        for (auto& kv : sorted) {
            ArchiveItem item;
            item.Far = (int32_t)fi;
            item.Entry = kv.second;
            item.Key = KeyOf(kv.second);
            result.push_back(item);
        }
    }
    if (result.empty()) return result;

    // Pattern prices and strings may change independently of object definitions
    // or manifest layout. Use the provider's local identity and locale together.
    const std::string cachePath = content->CacheDir + "/wallfloor" + ext.substr(1) + ".cache";
    const auto identity = content->WorldObjects->ArchiveIdentityStamp();
    // A zero identity means an off-device edit could have preserved all metadata.
    // Read pattern strings once per opened archive set before trusting this cache.
    auto& refreshed = content->WorldObjects->RefreshedPatternCaches;
    const std::string expectedHeader = "STWF3 " + std::to_string(int(STR::DefaultLangCode)) +
        " " + std::to_string(content->WorldObjects->ArchiveLayoutSignature()) +
        " " + std::to_string(identity) + " " + std::to_string(result.size());
    const bool verify = !identity && !refreshed.count(cachePath);
    if (verify || !ReadPatternCache(cachePath, expectedHeader, result)) {
        for (auto& r : result) {
            const auto& archive = archives[(size_t)r.Far];
            const auto found = archive.EntriesByName.find(ToLowerInvariant(r.Entry));
            IffFile iff;
            bool read = false;
            if (found != archive.EntriesByName.end()) {
                try {
                    iff.ReadFromFile(archive.Path, found->second.DataOffset,
                        (uint32_t)found->second.DataLength, true, "STR#");
                    read = true;
                } catch (...) { /* An unreadable pattern has no catalog metadata. */ }
            }
            SetPatternMetadata(r, read ? iff.Get<STR>(0) : nullptr);
        }
        if (verify && ReadPatternCache(cachePath, expectedHeader, result, true)) {
            refreshed.insert(cachePath);
        } else if (FILE* f = FSO::Files::SafeFile::BeginWrite(cachePath)) {
            fprintf(f, "%s\n", expectedHeader.c_str());
            for (auto& r : result) fprintf(f, "%s\t%s\t%d\t%s\n", MakeReference(r).c_str(), r.Name.c_str(), (int)r.Price, r.Description.c_str());
            if (FSO::Files::SafeFile::EndWrite(cachePath, f) && !identity) refreshed.insert(cachePath);
        }
    }
    // Overlay selected catalog strings after the unpatched disk-cache pass.
    // Never write patch-derived strings back into the shared base cache.
    for (auto& r : result) {
        if (!FSO::Files::Formats::IFF::PIFFRegistry::GetPIFFs(r.Entry)) continue;
        auto iff = LoadArchiveIff(content, MakeReference(r));
        SetPatternMetadata(r, iff ? iff->Get<STR>(0) : nullptr);
    }
    return result;
}

}}}
