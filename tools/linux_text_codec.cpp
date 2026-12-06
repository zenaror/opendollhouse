#include "linux_text_codec.hpp"

#include <algorithm>
#include <cerrno>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <iconv.h>
#endif
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace odh_host {
namespace {
unsigned code_page(std::uint8_t language) {
    switch(language) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
    case 8: case 9: case 10: case 11: case 14: return 1252;
    case 12: return 1255; // Hebrew; this mapping remains to be checked against a localized original string.
    case 13: return 1251; // Russian; this mapping remains to be checked against a localized original string.
    case 15: return 932;
    case 16: return 1250;
    case 17: return 936;
    case 18: return 950;
    case 19: return 874;
    case 20: return 949;
    default: throw std::invalid_argument("unsupported STR language code");
    }
}
#if !defined(_WIN32)
std::string encoding(std::uint8_t language){return "CP"+std::to_string(code_page(language));}
#endif

void append(std::string& output,const char* data,std::size_t size,std::size_t limit) {
    if(size>limit-output.size())throw std::length_error("converted text exceeds configured byte limit");
    output.append(data,size);
}
constexpr char replacement[]="\xEF\xBF\xBD";

// The PC accepts these CP932 aliases with the same bytes as their canonical
// Windows-31J characters. Normalise only those pairs, without best-fit.
struct LegacyAlias { uint16_t source; std::string_view target; };
constexpr LegacyAlias JapaneseAliases[] = {
    {0x00A2,"\xEF\xBF\xA0"}, {0x00A3,"\xEF\xBF\xA1"}, {0x00A5,"\\"},
    {0x00AC,"\xEF\xBF\xA2"}, {0x2014,"\xE2\x80\x95"}, {0x2016,"\xE2\x88\xA5"},
    {0x203E,"~"}, {0x2212,"\xEF\xBC\x8D"}, {0x301C,"\xEF\xBD\x9E"},
};

// CP1255 stores Hebrew presentation forms as a letter and its marks. These
// are the forms accepted by the reference encoder. Keep the same mark order.
constexpr LegacyAlias HebrewAliases[] = {
    {0xFB1D,"\xD7\x99\xD6\xB4"},
    {0xFB1F,"\xD7\xB2\xD6\xB7"},
    {0xFB2A,"\xD7\xA9\xD7\x81"},
    {0xFB2B,"\xD7\xA9\xD7\x82"},
    {0xFB2C,"\xD7\xA9\xD6\xBC\xD7\x81"},
    {0xFB2D,"\xD7\xA9\xD6\xBC\xD7\x82"},
    {0xFB2E,"\xD7\x90\xD6\xB7"},
    {0xFB2F,"\xD7\x90\xD6\xB8"},
    {0xFB30,"\xD7\x90\xD6\xBC"},
    {0xFB31,"\xD7\x91\xD6\xBC"},
    {0xFB32,"\xD7\x92\xD6\xBC"},
    {0xFB33,"\xD7\x93\xD6\xBC"},
    {0xFB34,"\xD7\x94\xD6\xBC"},
    {0xFB35,"\xD7\x95\xD6\xBC"},
    {0xFB36,"\xD7\x96\xD6\xBC"},
    {0xFB38,"\xD7\x98\xD6\xBC"},
    {0xFB39,"\xD7\x99\xD6\xBC"},
    {0xFB3A,"\xD7\x9A\xD6\xBC"},
    {0xFB3B,"\xD7\x9B\xD6\xBC"},
    {0xFB3C,"\xD7\x9C\xD6\xBC"},
    {0xFB3E,"\xD7\x9E\xD6\xBC"},
    {0xFB40,"\xD7\xA0\xD6\xBC"},
    {0xFB41,"\xD7\xA1\xD6\xBC"},
    {0xFB43,"\xD7\xA3\xD6\xBC"},
    {0xFB44,"\xD7\xA4\xD6\xBC"},
    {0xFB46,"\xD7\xA6\xD6\xBC"},
    {0xFB47,"\xD7\xA7\xD6\xBC"},
    {0xFB48,"\xD7\xA8\xD6\xBC"},
    {0xFB49,"\xD7\xA9\xD6\xBC"},
    {0xFB4A,"\xD7\xAA\xD6\xBC"},
    {0xFB4B,"\xD7\x95\xD6\xB9"},
    {0xFB4C,"\xD7\x91\xD6\xBF"},
    {0xFB4D,"\xD7\x9B\xD6\xBF"},
    {0xFB4E,"\xD7\xA4\xD6\xBF"},
};

std::string PortableLegacyInput(std::string_view text,unsigned cp) {
    if (text.find('\0')!=std::string_view::npos)
        throw std::invalid_argument("user text contains an embedded NUL");
    if (std::all_of(text.begin(),text.end(),[](unsigned char ch){return ch<0x80;}))
        return std::string(text);
    std::string normalized;
    normalized.reserve(text.size());
    for (size_t begin=0;begin<text.size();) {
        const auto first=static_cast<unsigned char>(text[begin]);
        const size_t len=first<0x80 ? 1 : first>=0xC2 && first<=0xDF ? 2 :
            first>=0xE0 && first<=0xEF ? 3 : first>=0xF0 && first<=0xF4 ? 4 : 0;
        if (!len || len>text.size()-begin) throw std::invalid_argument("invalid user UTF-8");
        uint32_t point=first & (len==1 ? 0x7F : (0x7F>>len));
        for (size_t i=1;i<len;++i) {
            const auto next=static_cast<unsigned char>(text[begin+i]);
            if ((next&0xC0)!=0x80) throw std::invalid_argument("invalid user UTF-8");
            point=(point<<6)|(next&0x3F);
        }
        constexpr uint32_t minimum[]{0,0,0x80,0x800,0x10000};
        if (point<minimum[len] || (point>=0xD800 && point<=0xDFFF) || point>0x10FFFF)
            throw std::invalid_argument("invalid user UTF-8");

        // Undeclared WinAPI user-defined byte slots are absent on the PC
        // reference. Its two explicitly mapped private ranges stay available.
        if (((point>=0x80 && point<=0x9F) && !(cp==950 && point==0x80)) ||
            (point>=0xE000 && point<=0xF8FF &&
                !(cp==932 && point<=0xE757) && !(cp==950 && point>=0xF6B1 && point<=0xF848)) ||
            (cp==1255 && point==0x05BA))
            throw std::invalid_argument("user text cannot be represented in selected game language");

        auto token=text.substr(begin,len);
        if (cp==932 || cp==1255) {
            const auto* records=cp==932 ? JapaneseAliases : HebrewAliases;
            const auto* end=cp==932 ? std::end(JapaneseAliases) : std::end(HebrewAliases);
            const auto* entry=std::lower_bound(records,end,point,
                [](const LegacyAlias& alias,uint32_t value){return alias.source<value;});
            if (entry!=end && entry->source==point) token=entry->target;
        }
        normalized.append(token);
        begin+=len;
    }
    return normalized;
}

// CP1255 decoders may compose a letter and marks to a presentation
// code point. Expose the same editable Unicode sequence on both backends.
std::string CanonicalHebrew(std::string text,size_t limit) {
    const auto first=text.find("\xEF\xAC");
    if (first==std::string::npos && text.find("\xEF\xAD")==std::string::npos) return text;
    std::string normalized;
    normalized.reserve(text.size());
    for (size_t i=0;i<text.size();) {
        const auto ch=static_cast<unsigned char>(text[i]);
        if (ch==0xEF && i+2<text.size()) {
            const auto second=static_cast<unsigned char>(text[i+1]);
            if (second==0xAC || second==0xAD) {
                const auto third=static_cast<unsigned char>(text[i+2]);
                const auto point=((ch&15)<<12)|((second&63)<<6)|(third&63);
                const auto* entry=std::lower_bound(std::begin(HebrewAliases),std::end(HebrewAliases),point,
                    [](const LegacyAlias& alias,int value){return alias.source<value;});
                if (entry!=std::end(HebrewAliases) && entry->source==point) {
                    append(normalized,entry->target.data(),entry->target.size(),limit);
                    i+=3;
                    continue;
                }
            }
        }
        append(normalized,text.data()+i,1,limit);
        ++i;
    }
    return normalized;
}

// CP950 has four duplicate box-drawing bytes. Use the PC's primary codes.
void CanonicalBig5(std::string& bytes) {
    for (size_t i=0;i+1<bytes.size();++i) {
        const auto lead=static_cast<unsigned char>(bytes[i]);
        if (lead<0x81 || lead>0xFE) continue;
        const auto trail=static_cast<unsigned char>(bytes[i+1]);
        if (lead==0xF9) {
            const unsigned primary=trail==0xF9 ? 0xA4 : trail==0xE9 ? 0xA5 :
                trail==0xEA ? 0xA6 : trail==0xEB ? 0xA7 : 0;
            if (primary) {bytes[i]=char(0xA2);bytes[i+1]=char(primary);}
        }
        ++i;
    }
}
#ifdef __3DS__
constexpr size_t conversionChunk = 256; // Small chunks keep the ARM11 UI call stack shallow.
#else
constexpr size_t conversionChunk = 4096;
#endif
}

#if defined(_WIN32)
namespace {
std::wstring wide_text(std::string_view bytes,unsigned cp){
    if(bytes.size()>size_t(std::numeric_limits<int>::max()))throw std::length_error("text exceeds WinAPI limit");
    if(bytes.empty())return {};
    const int length=MultiByteToWideChar(cp,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
    if(!length)throw std::invalid_argument("invalid bytes for selected text encoding");
    std::wstring result(size_t(length),L'\0');
    if(MultiByteToWideChar(cp,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),result.data(),length)!=length)
        throw std::runtime_error("Windows text conversion failed");
    return result;
}
std::string narrow_text(const std::wstring& text,unsigned cp,size_t limit){
    if(text.empty())return {};
    BOOL usedDefault=FALSE;
    const DWORD flags=cp==CP_UTF8?WC_ERR_INVALID_CHARS:WC_NO_BEST_FIT_CHARS;
    BOOL* defaultFlag=cp==CP_UTF8?nullptr:&usedDefault;
    const int length=WideCharToMultiByte(cp,flags,text.data(),int(text.size()),nullptr,0,nullptr,defaultFlag);
    if(!length||usedDefault)throw std::invalid_argument("user text cannot be represented in selected game language");
    if(size_t(length)>limit)throw std::length_error("converted text exceeds configured byte limit");
    std::string result(size_t(length),'\0');
    if(WideCharToMultiByte(cp,flags,text.data(),int(text.size()),result.data(),length,nullptr,defaultFlag)!=length||usedDefault)
        throw std::invalid_argument("Windows text conversion would substitute characters");
    return result;
}
}
std::string legacy_text_to_utf8(std::string_view bytes,std::uint8_t language,size_t limit){
    if(bytes.size()>limit)throw std::length_error("source text exceeds configured byte limit");
    const unsigned cp=code_page(language);
    // The iconv presentation path replaces invalid source bytes. WinAPI can
    // decode supported legacy pages with its documented replacement policy.
    if(bytes.empty())return {};
    if(bytes.size()>size_t(std::numeric_limits<int>::max()))throw std::length_error("text exceeds WinAPI limit");
    const int count=MultiByteToWideChar(cp,0,bytes.data(),int(bytes.size()),nullptr,0);
    if(!count)throw std::runtime_error("Windows cannot decode selected game language");
    std::wstring wide(size_t(count),L'\0');
    if(MultiByteToWideChar(cp,0,bytes.data(),int(bytes.size()),wide.data(),count)!=count)throw std::runtime_error("Windows text decode failed");
    auto result=narrow_text(wide,CP_UTF8,limit);
    return cp==1255 ? CanonicalHebrew(std::move(result),limit) : std::move(result);
}
std::string utf8_to_legacy_text(std::string_view text,std::uint8_t language,size_t limit){
    if(text.size()>limit)throw std::length_error("source text exceeds configured byte limit");
    const auto cp=code_page(language);
    auto result=narrow_text(wide_text(PortableLegacyInput(text,cp),CP_UTF8),cp,limit);
    if (cp==950) CanonicalBig5(result);
    return result;
}
#else
std::string legacy_text_to_utf8(std::string_view bytes,std::uint8_t language,std::size_t output_limit) {
    if(bytes.size()>output_limit)throw std::length_error("source text exceeds configured byte limit");
    iconv_t converter=iconv_open("UTF-8",encoding(language).c_str());
    if(converter==reinterpret_cast<iconv_t>(-1))throw std::runtime_error("iconv cannot open the requested legacy encoding");
    struct Close { iconv_t value; ~Close(){iconv_close(value);} } close{converter};

    std::string output;
    output.reserve(bytes.size());
    const auto finish=[&] {
        // CP1255 can buffer a base letter while looking for a following mark.
        char tail[32];
        char* destination=tail;
        size_t available=sizeof(tail);
        if (iconv(converter,nullptr,nullptr,&destination,&available)==static_cast<size_t>(-1))
            throw std::runtime_error("iconv could not finish decoding game text");
        append(output,tail,sizeof(tail)-available,output_limit);
    };
    const char* source=bytes.data();
    std::size_t remaining=bytes.size();
    while(remaining) {
        char buffer[conversionChunk];char* destination=buffer;std::size_t available=sizeof(buffer);
        char* mutable_source=const_cast<char*>(source);
        errno=0;
        const auto converted=iconv(converter,&mutable_source,&remaining,&destination,&available);
        source=mutable_source;
        append(output,buffer,sizeof(buffer)-available,output_limit);
        if(converted!=static_cast<std::size_t>(-1))continue;
        if(errno==E2BIG)continue;
        if(errno!=EILSEQ&&errno!=EINVAL)throw std::runtime_error("iconv failed while converting game text");
        finish();
        append(output,replacement,sizeof(replacement)-1,output_limit);
        ++source;--remaining;
    }
    finish();
    return language==12 ? CanonicalHebrew(std::move(output),output_limit) : std::move(output);
}

std::string utf8_to_legacy_text(std::string_view text,std::uint8_t language,std::size_t output_limit) {
    if(text.size()>output_limit)throw std::length_error("source text exceeds configured byte limit");
    const auto cp=code_page(language);
    const auto normalized=PortableLegacyInput(text,cp);
    iconv_t converter=iconv_open(encoding(language).c_str(),"UTF-8");
    if(converter==reinterpret_cast<iconv_t>(-1))throw std::runtime_error("iconv cannot open the requested legacy encoding");
    struct Close { iconv_t value; ~Close(){iconv_close(value);} } close{converter};

    std::string output;
    output.reserve(text.size());
    const char* source=normalized.data();
    std::size_t remaining=normalized.size();
    while(remaining) {
        char buffer[conversionChunk];char* destination=buffer;std::size_t available=sizeof(buffer);
        char* mutable_source=const_cast<char*>(source);
        errno=0;
        const auto converted=iconv(converter,&mutable_source,&remaining,&destination,&available);
        source=mutable_source;
        append(output,buffer,sizeof(buffer)-available,output_limit);
        if(converted!=static_cast<std::size_t>(-1)){
            if(converted)throw std::invalid_argument("user text conversion would substitute characters");
            continue;
        }
        if(errno==E2BIG)continue;
        if(errno==EILSEQ||errno==EINVAL)
            throw std::invalid_argument("user text is invalid UTF-8 or cannot be represented in the selected game language");
        throw std::runtime_error("iconv failed while encoding user text");
    }
    char buffer[32];char* destination=buffer;std::size_t available=sizeof(buffer);
    if(iconv(converter,nullptr,nullptr,&destination,&available)==static_cast<std::size_t>(-1))
        throw std::runtime_error("iconv could not finish encoding user text");
    append(output,buffer,sizeof(buffer)-available,output_limit);
    if (cp==950) CanonicalBig5(output);
    return output;
}
#endif
} // namespace odh_host
