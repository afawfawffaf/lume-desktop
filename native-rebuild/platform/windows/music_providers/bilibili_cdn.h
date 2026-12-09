#pragma once
#include "core/music/music_mv.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace lume::music::mv {

// Reads one resolved DASH video track from Bilibili's CDN on demand.
//
// This exists because the CDN enforces a Referer/UA check: a <video> element
// cannot set request headers, so it gets 403. Verified against the live CDN —
// without the headers the first request is 403, with them it is 206.
//
// Reads are Range requests issued by the media server's own threads, so the
// implementation must be safe to call concurrently and must never block on
// anything but its own socket.
class CdnReader final {
public:
    // `url` is the signed track URL; `totalBytes` comes from a HEAD/Range probe.
    // Returns null when the probe fails, which is the caller's cue to re-resolve.
    static std::shared_ptr<CdnReader> Open(const std::string& url, std::string& error);
    ~CdnReader();
    CdnReader(const CdnReader&) = delete;
    CdnReader& operator=(const CdnReader&) = delete;

    std::uint64_t Size() const noexcept { return size_; }

    // Fills up to `capacity` bytes at `offset`. False means the CDN refused or
    // the connection failed; the caller should treat the lease as dead and
    // re-resolve rather than retry blindly, because a 403 means the URL expired.
    bool Read(std::uint64_t offset, char* buffer, std::size_t capacity, std::size_t& read);

    // True once a request came back 403/404/410: the signed URL is gone.
    bool Expired() const noexcept { return expired_; }

private:
    CdnReader() = default;
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::uint64_t size_ = 0;
    bool expired_ = false;
};

}  // namespace lume::music::mv
