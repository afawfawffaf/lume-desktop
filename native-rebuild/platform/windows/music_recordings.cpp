#include "platform/windows/music_recordings.h"
#include "platform/windows/text_util.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <set>
#include <tuple>

namespace lume::music {
std::wstring RecordingKey(std::string_view value) {
    auto key = text::Wide(value);
    if (key.empty()) return {};
    const int size = static_cast<int>(key.size());
    std::wstring simplified(key.size(), L'\0');
    if (LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, key.data(), size,
                      simplified.data(), size, nullptr, nullptr, 0) == size) key.swap(simplified);
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    std::vector<WORD> types(key.size());
    if (!GetStringTypeW(CT_CTYPE1, key.data(), size, types.data())) return key;
    std::size_t used = 0;
    for (std::size_t i=0; i<key.size(); ++i)
        if (!(types[i] & (C1_PUNCT | C1_SPACE | C1_CNTRL))) key[used++] = key[i];
    key.resize(used);
    return key;
}

namespace {
using Microsoft::WRL::ComPtr;
constexpr DWORD Audio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr int Bins = 750;
using Envelope = std::array<float, Bins>;
struct Signature {
    std::array<Envelope,2> sections{};
    unsigned kbps = 0;
    bool valid = false;
};
struct Media {
    HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ready = (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) &&
                 SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    ~Media() { if (ready) MFShutdown(); if (SUCCEEDED(apartment)) CoUninitialize(); }
};

// Two short sections of 10 ms energy bins. No whole song or decoded PCM is retained.
bool Section(IMFSourceReader* reader, double start, unsigned rate, unsigned channels,
             Envelope& out, const std::function<bool()>& cancelled) {
    PROPVARIANT position{};
    position.vt = VT_I8;
    position.hVal.QuadPart = static_cast<LONGLONG>(start * 10000000.0);
    if (FAILED(reader->SetCurrentPosition(GUID_NULL, position))) return false;
    unsigned frames = 0, count = 0, bin = 0;
    double energy = 0;
    for (int reads=0; reads<4096 && bin<out.size(); ++reads) {
        if (cancelled && cancelled()) return false;
        ComPtr<IMFSample> sample;
        DWORD flags = 0;
        LONGLONG time = 0;
        if (FAILED(reader->ReadSample(Audio, 0, nullptr, &flags, &time, &sample)) ||
            (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))) return false;
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) ||
                FAILED(buffer->Lock(&data, nullptr, &length))) return false;
            const auto pcm = reinterpret_cast<const short*>(data);
            const auto n = length / (channels * sizeof(short));
            for (std::size_t i=0; i<n && bin<out.size(); ++i) {
                for (unsigned ch=0; ch<channels; ++ch) {
                    const double x = pcm[i*channels+ch];
                    energy += x*x;
                }
                ++count;
                if (++frames * 100 >= (bin+1)*rate) {
                    out[bin++] = static_cast<float>(std::log1p(energy / (count*channels)));
                    count = 0;
                    energy = 0;
                }
            }
            buffer->Unlock();
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    return bin == out.size();
}

Signature Inspect(const LibraryEntry& entry, const std::function<bool()>& cancelled) {
    Signature result;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> requested, actual, original;
    UINT32 channels=0, rate=0, bits=0, bytes=0;
    if (FAILED(MFCreateSourceReaderFromURL(text::Wide(entry.track.source).c_str(), nullptr, &reader)) ||
        FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE)) ||
        FAILED(reader->SetStreamSelection(Audio, TRUE))) return result;
    if (SUCCEEDED(reader->GetNativeMediaType(Audio, 0, &original)))
        original->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &bytes);
    result.kbps = static_cast<unsigned>(std::clamp(std::round(
        (bytes ? static_cast<double>(bytes) : static_cast<double>(entry.bytes) / entry.track.duration) / 125.), 0., 100000.));
    if (FAILED(MFCreateMediaType(&requested)) ||
        FAILED(requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(requested->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) ||
        FAILED(requested->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) ||
        FAILED(reader->SetCurrentMediaType(Audio, nullptr, requested.Get())) ||
        FAILED(reader->GetCurrentMediaType(Audio, &actual)) ||
        FAILED(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) ||
        FAILED(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) ||
        FAILED(actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) ||
        bits!=16 || !channels || channels>8 || rate<8000 || rate>192000) return result;
    const double span = entry.track.duration - 8;
    result.valid = Section(reader.Get(), span*.22, rate, channels, result.sections[0], cancelled) &&
                   Section(reader.Get(), span*.74, rate, channels, result.sections[1], cancelled);
    return result;
}

bool Similar(const Envelope& a, const Envelope& b) {
    // The first half second after a seek can hold decoder padding; drop it.
    // Average the remaining 10 ms bins into 200 ms windows: different bitrates
    // produce noticeably different 10 ms envelopes for the same recording.
    constexpr int Onset = 50, Group = 20;
    constexpr int Count = (Bins - Onset) / Group;
    constexpr int Range = 120 / Group;
    std::array<double, Count> x{}, y{};
    for (int i=0; i<Count; ++i) {
        double sa=0, sb=0;
        for (int j=0; j<Group; ++j) {
            sa += a[Onset + i*Group + j];
            sb += b[Onset + i*Group + j];
        }
        x[i]=sa/Group; y[i]=sb/Group;
    }
    // Allow small differences in the two seek positions.
    for (int shift=-Range; shift<=Range; ++shift) {
        double sx=0, sy=0, xx=0, yy=0, xy=0;
        const int n = Count - std::abs(shift);
        for (int i=0; i<n; ++i) {
            const double u=x[i+std::max(0,shift)], v=y[i+std::max(0,-shift)];
            sx+=u; sy+=v; xx+=u*u; yy+=v*v; xy+=u*v;
        }
        xx-=sx*sx/n; yy-=sy*sy/n;
        if (xx > .01*n && yy > .01*n && xy-sx*sy/n > .88*std::sqrt(xx*yy)) return true;
    }
    return false;
}
}

RecordingGroups FindRecordings(const std::vector<LibraryEntry>& entries, const std::function<bool()>& cancelled) {
    using Entry = const LibraryEntry*;
    std::map<std::wstring, std::vector<Entry>> candidates;
    for (const auto& e : entries) {
        if (!e.unavailable.empty() || e.track.duration < 25 || e.track.duration > 86400) continue;
        const auto artist = RecordingKey(e.track.artist), title = RecordingKey(e.track.title);
        if (!title.empty() && !artist.empty()) candidates[artist + L"\n" + title].push_back(&e);
        const auto stem = RecordingKey(std::filesystem::u8path(e.track.source).stem().u8string());
        if (!stem.empty()) candidates[L"\n" + stem].push_back(&e);
    }
    RecordingGroups groups;
    std::unique_ptr<Media> media;
    std::map<Entry,Signature> samples;
    std::set<Entry> assigned;
    for (auto& bucket : candidates) {
        auto& songs = bucket.second;
        if (songs.size()<2) continue;
        std::stable_sort(songs.begin(), songs.end(), [](Entry a, Entry b){return a->track.duration<b->track.duration;});
        samples.clear();
        const auto sample = [&](Entry e) -> const Signature& {
            auto [it, added] = samples.try_emplace(e);
            if (added) it->second=Inspect(*e, cancelled);
            return it->second;
        };
        for (std::size_t i=0; i+1<songs.size(); ++i) {
            auto a=songs[i];
            if (assigned.count(a)) continue;
            std::vector<Entry> group{a};
            for (std::size_t j=i+1; j<songs.size() && songs[j]->track.duration-a->track.duration<=1.0; ++j) {
                if (cancelled && cancelled()) return {};
                auto b=songs[j];
                if (assigned.count(b)) continue;
                if (!media) media=std::make_unique<Media>();
                if (!media->ready) return {};
                const auto& x=sample(a);
                if (!x.valid) break;
                const auto& y=sample(b);
                if (y.valid && Similar(x.sections[0],y.sections[0]) && Similar(x.sections[1],y.sections[1]))
                    group.push_back(b);
            }
            if (group.size()<2) continue;
            const auto format=[](Entry e) {
                auto ext=std::filesystem::u8path(e->track.source).extension().u8string();
                if (!ext.empty()) ext.erase(0,1);
                for(auto& c:ext) if(c>='a' && c<='z') c=static_cast<char>(c-'a'+'A');
                return ext;
            };
            const auto rank=[&](Entry e) {
                const auto ext=format(e);
                return std::make_tuple(ext=="FLAC" || ext=="WAV", sample(e).kbps, !e->track.artwork.empty());
            };
            const auto best=*std::max_element(group.begin(),group.end(),[&](Entry x,Entry y){return rank(x)<rank(y);});
            for (auto e : group) {
                assigned.insert(e);
                groups.emplace(e->track.id,RecordingVersion{best->track.id,
                    format(e)+" · ~"+std::to_string(sample(e).kbps)+" kbps"});
            }
        }
    }
    return groups;
}
}
