#pragma once
#include <turbojpeg.h>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace uvf {
using Bytes = std::span<const uint8_t>;
constexpr unsigned rgb565 = 3, jpeg98 = 4;
constexpr size_t max_payload = 4u * 1024 * 1024;

// Optional capability advertisement. UVN1 remains byte-for-byte unchanged.
inline bool supports_extended(Bytes p, uint64_t session) {
    if (!session || p.size() != 16 || std::memcmp(p.data(), "UVT1\x01\x03\0\0", 8))
        return false;
    for (unsigned i = 0; i < 8; ++i)
        if (p[15-i] != uint8_t(session >> (8*i))) return false;
    return true;
}
class Handle {
  protected:
    tjhandle handle = nullptr;
    void reset() {
        if (handle) tj3Destroy(handle);
        handle = nullptr;
    }
  public:
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
};

class Encoder : private Handle {
    std::vector<uint8_t> buffer;
  public:
    // The returned view is valid until the next encode on this instance.
    Bytes encode(Bytes bgra, int w, int h, unsigned format) {
        if (w < 1 || w > 1024 || h < 1 || h > 1024 || bgra.size() != size_t(w*h*4))
            throw std::invalid_argument("Invalid BGRA crop");
        if (format == rgb565) {
            buffer.resize(size_t(w*h*2));
            for (int i=0; i<w*h; ++i) {
                const auto* p = bgra.data()+4*i;
                const unsigned v = ((p[2] & 248u)<<8) | ((p[1] & 252u)<<3) | (p[0]>>3);
                buffer[2*i] = uint8_t(v);
                buffer[2*i+1] = uint8_t(v>>8);
            }
            return buffer;
        }
        if (format != jpeg98) throw std::invalid_argument("Unknown video codec");
        if (!handle) {
            handle = tj3Init(TJINIT_COMPRESS);
            if (!handle || tj3Set(handle,TJPARAM_QUALITY,98) ||
                tj3Set(handle,TJPARAM_SUBSAMP,TJSAMP_420) || tj3Set(handle,TJPARAM_NOREALLOC,1)) {
                reset();
                throw std::runtime_error("JPEG encoder initialization failed");
            }
        }
        buffer.resize(tj3JPEGBufSize(w,h,TJSAMP_420));
        auto* dst=buffer.data();
        size_t n=buffer.size();
        if (tj3Compress8(handle,bgra.data(),w,0,h,TJPF_BGRA,&dst,&n) || n>max_payload)
            throw std::runtime_error("JPEG encode failed");
        return {dst,n};
    }
};

class Decoder : private Handle {
  public:
    bool decode(Bytes data, int w, int h, unsigned format, std::span<uint8_t> rgb) {
        if (w<1 || h<1 || w>1024 || h>1024 || rgb.size()<size_t(w*h*3)) return false;
        if (format == rgb565) {
            if (data.size()!=size_t(w*h*2)) return false;
            for (int i=0; i<w*h; ++i) {
                const unsigned v = data[2*i] | (unsigned(data[2*i+1])<<8);
                rgb[3*i]=uint8_t((v>>8)&248);
                rgb[3*i+1]=uint8_t((v>>3)&252);
                rgb[3*i+2]=uint8_t((v<<3)&248);
            }
            return true;
        }
        if (format!=jpeg98 || data.size()<4 || data.size()>max_payload ||
            data[0]!=255 || data[1]!=216 || data[data.size()-2]!=255 || data.back()!=217) return false;
        if (!handle) handle=tj3Init(TJINIT_DECOMPRESS);
        if (!handle || tj3Set(handle,TJPARAM_STOPONWARNING,1) || tj3Set(handle,TJPARAM_MAXPIXELS,w*h) ||
            tj3Set(handle,TJPARAM_MAXMEMORY,16) || tj3DecompressHeader(handle,data.data(),data.size()) ||
            tj3Get(handle,TJPARAM_JPEGWIDTH)!=w || tj3Get(handle,TJPARAM_JPEGHEIGHT)!=h ||
            tj3Get(handle,TJPARAM_PRECISION)!=8 || tj3Get(handle,TJPARAM_PROGRESSIVE) ||
            tj3Get(handle,TJPARAM_LOSSLESS) || tj3Get(handle,TJPARAM_SUBSAMP)!=TJSAMP_420 ||
            tj3Decompress8(handle,data.data(),data.size(),rgb.data(),0,TJPF_RGB)) {
            reset();
            return false;
        }
        return true;
    }
};
} // namespace uvf
