#include "icons.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ui::icons {
namespace {

// ---- the cache (render thread only) --------------------------------------------------------------------------------------------
enum class State { Queued, Ready, Failed };

struct Entry {
    State state = State::Queued;
    Icon icon;
    ID3D11ShaderResourceView* srv = nullptr;
    uint64_t used = 0; // the frame it was last asked for
    bool large = false;
};

std::unordered_map<std::string, Entry> g_cache; // "S:path" / "L:path"
ID3D11Device* g_device = nullptr;
uint64_t g_frame = 0;
constexpr size_t kMaxSmall = 400; // ~65 KB each with their mips
constexpr size_t kMaxLarge = 8;   // ~1 MB each
constexpr int kUploadsPerFrame = 6;

// ---- the helper thread's side ------------------------------------------------------------------------------------------------
struct Job {
    std::string key;
    std::string path;
    bool large = false;
};

struct Picture { // RGBA8, its mip chain (level 0 first)
    std::string key;
    bool ok = false;
    int w = 0, h = 0;          // level 0
    int canvas_w = 0, canvas_h = 0; // the file's own size (the aspect to draw with)
    std::vector<std::vector<uint8_t>> levels;
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<Job> g_jobs;
std::deque<Picture> g_done;
std::thread g_thread;
bool g_stop = false;
std::atomic<bool> g_busy{false};
std::wstring g_dir; // ...\game\csgo
std::unordered_map<std::string, std::vector<uint8_t>> g_images; // set_image()'s pictures by name (under g_mutex)

// ---- VPK: the directory of csgo/pak01_dir.vpk, only the econ pictures --------------------------------------------------------------
struct VpkFile {
    uint16_t archive = 0;
    uint32_t offset = 0;
    uint32_t length = 0;
    std::string preload; // the bytes kept in the directory itself (rare)
};

struct Vpk {
    bool loaded = false;
    uint32_t data_start = 0; // where archive 0x7FFF's data starts in the directory file
    std::unordered_map<std::string, VpkFile> files; // "econ/weapons/base_weapons/weapon_ak47_png"
    std::unordered_map<uint16_t, std::ifstream> archives;
} g_vpk; // helper thread only

std::wstring find_game_dir() {
    wchar_t path[MAX_PATH]{};
    const HMODULE client = GetModuleHandleW(L"client.dll");
    if (!client || !GetModuleFileNameW(client, path, MAX_PATH))
        return {};
    std::wstring p = path; // ...\game\csgo\bin\win64\client.dll -> ...\game\csgo
    for (int i = 0; i < 3; ++i) {
        const size_t cut = p.find_last_of(L"\\/");
        if (cut == std::wstring::npos)
            return {};
        p.resize(cut);
    }
    return p;
}

bool load_vpk() {
    if (g_vpk.loaded)
        return !g_vpk.files.empty();
    g_vpk.loaded = true;
    if (g_dir.empty())
        g_dir = find_game_dir();
    if (g_dir.empty())
        return false;
    std::ifstream f(g_dir + L"\\pak01_dir.vpk", std::ios::binary);
    if (!f)
        return false;
    uint32_t header[7]{};
    f.read(reinterpret_cast<char*>(header), sizeof(header));
    if (!f || header[0] != 0x55AA1234u || header[1] != 2)
        return false;
    const uint32_t tree_size = header[2];
    if (tree_size == 0 || tree_size > (256u << 20))
        return false;
    std::string tree(tree_size, '\0');
    f.read(tree.data(), tree_size);
    if (!f)
        return false;
    g_vpk.data_start = 28 + tree_size;

    size_t pos = 0;
    const auto cstr = [&](std::string_view& out) -> bool {
        if (pos >= tree.size())
            return false;
        const size_t end = tree.find('\0', pos);
        if (end == std::string::npos)
            return false;
        out = std::string_view(tree).substr(pos, end - pos);
        pos = end + 1;
        return true;
    };
    constexpr std::string_view kPrefix = "panorama/images/";
    std::string_view ext, dir, name;
    while (cstr(ext) && !ext.empty()) {
        while (cstr(dir) && !dir.empty()) {
            const bool wanted = ext == "vtex_c" && dir.substr(0, kPrefix.size() + 4) == "panorama/images/econ";
            while (cstr(name) && !name.empty()) {
                if (pos + 18 > tree.size())
                    return !g_vpk.files.empty();
                VpkFile e;
                uint16_t preload = 0;
                std::memcpy(&preload, tree.data() + pos + 4, 2);
                std::memcpy(&e.archive, tree.data() + pos + 6, 2);
                std::memcpy(&e.offset, tree.data() + pos + 8, 4);
                std::memcpy(&e.length, tree.data() + pos + 12, 4);
                pos += 18;
                if (pos + preload > tree.size())
                    return !g_vpk.files.empty();
                if (wanted) {
                    if (preload)
                        e.preload.assign(tree.data() + pos, preload);
                    std::string key(dir.substr(kPrefix.size()));
                    key += '/';
                    key += name;
                    g_vpk.files.emplace(std::move(key), std::move(e));
                }
                pos += preload;
            }
        }
    }
    return !g_vpk.files.empty();
}

bool read_vpk(const std::string& key, std::vector<uint8_t>& out) {
    const auto it = g_vpk.files.find(key);
    if (it == g_vpk.files.end())
        return false;
    const VpkFile& e = it->second;
    if (e.length > (64u << 20))
        return false;
    out.assign(e.preload.begin(), e.preload.end());
    if (e.length == 0)
        return !out.empty();
    std::ifstream* s = nullptr;
    std::ifstream dir_file;
    uint64_t at = e.offset;
    if (e.archive == 0x7FFF) { // stored in the directory file after the tree
        dir_file.open(g_dir + L"\\pak01_dir.vpk", std::ios::binary);
        s = &dir_file;
        at += g_vpk.data_start;
    } else {
        std::ifstream& a = g_vpk.archives[e.archive];
        if (!a.is_open()) {
            wchar_t name[32];
            swprintf_s(name, L"\\pak01_%03u.vpk", static_cast<unsigned>(e.archive));
            a.open(g_dir + name, std::ios::binary);
        }
        s = &a;
    }
    if (!*s)
        return false;
    s->clear();
    s->seekg(static_cast<std::streamoff>(at));
    const size_t base = out.size();
    out.resize(base + e.length);
    s->read(reinterpret_cast<char*>(out.data() + base), e.length);
    return static_cast<bool>(*s);
}

// ---- LZ4 (block format), what the game compresses texture mips with -------------------------------------------------------------
bool lz4_block(const uint8_t* src, size_t src_n, uint8_t* dst, size_t dst_n) {
    size_t s = 0, d = 0;
    while (s < src_n) {
        const uint8_t token = src[s++];
        size_t lit = token >> 4;
        if (lit == 15) {
            uint8_t b = 0;
            do {
                if (s >= src_n)
                    return false;
                b = src[s++];
                lit += b;
            } while (b == 255);
        }
        if (s + lit > src_n || d + lit > dst_n)
            return false;
        std::memcpy(dst + d, src + s, lit);
        s += lit;
        d += lit;
        if (s >= src_n)
            break; // the last sequence has only literals
        if (s + 2 > src_n)
            return false;
        const size_t offset = static_cast<size_t>(src[s]) | (static_cast<size_t>(src[s + 1]) << 8);
        s += 2;
        if (offset == 0 || offset > d)
            return false;
        size_t match = token & 15;
        if (match == 15) {
            uint8_t b = 0;
            do {
                if (s >= src_n)
                    return false;
                b = src[s++];
                match += b;
            } while (b == 255);
        }
        match += 4;
        if (d + match > dst_n)
            return false;
        for (size_t i = 0; i < match; ++i, ++d) // may overlap: byte by byte
            dst[d] = dst[d - offset];
    }
    return d == dst_n;
}

// ---- block-compressed pixels ---------------------------------------------------------------------------------------------------
void rgb565(uint16_t c, int& r, int& g, int& b) {
    r = ((c >> 11) & 31) * 255 / 31;
    g = ((c >> 5) & 63) * 255 / 63;
    b = (c & 31) * 255 / 31;
}

// One 4x4 colour block (BC1 layout). `four` = always the four-colour mode (BC3's colour part).
void bc1_block(const uint8_t* blk, uint8_t out[16][4], bool four) {
    uint16_t c0, c1;
    std::memcpy(&c0, blk, 2);
    std::memcpy(&c1, blk + 2, 2);
    int p[4][4];
    rgb565(c0, p[0][0], p[0][1], p[0][2]);
    rgb565(c1, p[1][0], p[1][1], p[1][2]);
    p[0][3] = p[1][3] = 255;
    if (four || c0 > c1) {
        for (int k = 0; k < 3; ++k) {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3;
        }
        p[2][3] = p[3][3] = 255;
    } else {
        for (int k = 0; k < 3; ++k) {
            p[2][k] = (p[0][k] + p[1][k]) / 2;
            p[3][k] = 0;
        }
        p[2][3] = 255;
        p[3][3] = 0;
    }
    uint32_t idx;
    std::memcpy(&idx, blk + 4, 4);
    for (int i = 0; i < 16; ++i) {
        const int c = (idx >> (2 * i)) & 3;
        for (int k = 0; k < 4; ++k)
            out[i][k] = static_cast<uint8_t>(p[c][k]);
    }
}

// BC3's alpha part (also BC4's single channel).
void bc4_block(const uint8_t* blk, uint8_t out[16]) {
    const int a0 = blk[0], a1 = blk[1];
    int a[8] = {a0, a1};
    if (a0 > a1) {
        for (int i = 1; i < 7; ++i)
            a[i + 1] = ((7 - i) * a0 + i * a1) / 7;
    } else {
        for (int i = 1; i < 5; ++i)
            a[i + 1] = ((5 - i) * a0 + i * a1) / 5;
        a[6] = 0;
        a[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= static_cast<uint64_t>(blk[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        out[i] = static_cast<uint8_t>(a[(bits >> (3 * i)) & 7]);
}

enum class Format { BC1, BC3, RGBA8, BGRA8, PNG, Unknown };

Format format_of(uint8_t vtex) {
    switch (vtex) {
    case 1: return Format::BC1;
    case 2: return Format::BC3;
    case 4: return Format::RGBA8;
    case 16: return Format::PNG; // a PNG file in the texture (most stickers, the music kits)
    case 28: return Format::BGRA8;
    default: return Format::Unknown; // BC7 (20), HDR... not used by the econ pictures this reads
    }
}

// A PNG (or any picture WIC reads: JPEG, BMP...) through Windows' own image decoder, to RGBA8. The helper thread has COM initialised.
bool decode_png(const uint8_t* data, size_t n, std::vector<uint8_t>& rgba, int& w, int& h) {
    static IWICImagingFactory* factory = nullptr; // helper thread only
    if (!factory && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
        return false;
    if (n < 8 || n > (32u << 20))
        return false;
    bool ok = false;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    UINT cw = 0, ch = 0;
    if (SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(n))) &&
        SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) &&
        SUCCEEDED(factory->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(conv->GetSize(&cw, &ch)) && cw > 0 && ch > 0 && cw <= 4096 && ch <= 4096) {
        rgba.resize(static_cast<size_t>(cw) * ch * 4);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, cw * 4, static_cast<UINT>(rgba.size()), rgba.data()));
        w = static_cast<int>(cw);
        h = static_cast<int>(ch);
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    return ok;
}

size_t mip_bytes(Format f, uint32_t w, uint32_t h) {
    if (f == Format::BC1 || f == Format::BC3) {
        const size_t bw = (std::max(w, 1u) + 3) / 4, bh = (std::max(h, 1u) + 3) / 4;
        return bw * bh * (f == Format::BC1 ? 8 : 16);
    }
    return static_cast<size_t>(w) * h * 4;
}

// The raw pixels of one mip to RGBA8.
void to_rgba(Format f, const uint8_t* src, uint32_t w, uint32_t h, std::vector<uint8_t>& out) {
    out.assign(static_cast<size_t>(w) * h * 4, 0);
    if (f == Format::RGBA8 || f == Format::BGRA8) {
        std::memcpy(out.data(), src, out.size());
        if (f == Format::BGRA8)
            for (size_t i = 0; i < out.size(); i += 4)
                std::swap(out[i], out[i + 2]);
        return;
    }
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t step = f == Format::BC1 ? 8 : 16;
    for (uint32_t by = 0; by < bh; ++by) {
        for (uint32_t bx = 0; bx < bw; ++bx) {
            const uint8_t* blk = src + (static_cast<size_t>(by) * bw + bx) * step;
            uint8_t px[16][4];
            if (f == Format::BC1) {
                bc1_block(blk, px, false);
            } else {
                uint8_t alpha[16];
                bc4_block(blk, alpha);
                bc1_block(blk + 8, px, true);
                for (int i = 0; i < 16; ++i)
                    px[i][3] = alpha[i];
            }
            for (int i = 0; i < 16; ++i) {
                const uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                if (x < w && y < h)
                    std::memcpy(&out[(static_cast<size_t>(y) * w + x) * 4], px[i], 4);
            }
        }
    }
}

// Shrinks by an integer factor, weighting colour by alpha (no dark fringe where the picture fades to transparent).
std::vector<uint8_t> shrink(const std::vector<uint8_t>& src, int w, int h, int factor, int& ow, int& oh) {
    ow = std::max(w / factor, 1);
    oh = std::max(h / factor, 1);
    std::vector<uint8_t> out(static_cast<size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; ++y) {
        for (int x = 0; x < ow; ++x) {
            uint32_t r = 0, g = 0, b = 0, a = 0, n = 0;
            for (int dy = 0; dy < factor; ++dy) {
                const int sy = std::min(y * factor + dy, h - 1);
                for (int dx = 0; dx < factor; ++dx) {
                    const int sx = std::min(x * factor + dx, w - 1);
                    const uint8_t* p = &src[(static_cast<size_t>(sy) * w + sx) * 4];
                    r += p[0] * p[3];
                    g += p[1] * p[3];
                    b += p[2] * p[3];
                    a += p[3];
                    ++n;
                }
            }
            uint8_t* q = &out[(static_cast<size_t>(y) * ow + x) * 4];
            q[0] = static_cast<uint8_t>(a ? r / a : 0);
            q[1] = static_cast<uint8_t>(a ? g / a : 0);
            q[2] = static_cast<uint8_t>(a ? b / a : 0);
            q[3] = static_cast<uint8_t>(a / n);
        }
    }
    return out;
}

bool finish(std::vector<uint8_t> rgba, int w, int h, int canvas_w, int canvas_h, bool large, Picture& out);

// ---- .vtex_c (header version 12): the DATA block's size / format / mips, then the mips from the smallest to the largest --------------
bool decode(const std::vector<uint8_t>& file, bool large, Picture& out) {
    const uint8_t* raw = file.data();
    const size_t size = file.size();
    const auto u16 = [&](size_t at) { uint16_t v = 0; std::memcpy(&v, raw + at, 2); return v; };
    const auto u32 = [&](size_t at) { uint32_t v = 0; std::memcpy(&v, raw + at, 4); return v; };
    if (size < 28)
        return false;
    const uint32_t file_size = u32(0); // the header part; the pixels follow it
    const uint16_t version = u16(4);
    const uint32_t blocks = u32(12);
    if (version != 12 || blocks == 0 || blocks > 64)
        return false;

    size_t data = 0;
    for (uint32_t i = 0; i < blocks; ++i) {
        const size_t at = 16 + static_cast<size_t>(i) * 12;
        if (at + 12 > size)
            return false;
        if (std::memcmp(raw + at, "DATA", 4) != 0)
            continue;
        data = at + 4 + u32(at + 4);
        break;
    }
    if (!data || data + 0x28 > size)
        return false;
    const uint32_t width = u16(data + 0x14), height = u16(data + 0x16);
    const Format fmt = format_of(raw[data + 0x1A]);
    const uint32_t mips = raw[data + 0x1B];
    const uint32_t extra_offset = u32(data + 0x20), extra_count = u32(data + 0x24);
    if (!width || !height || !mips || mips > 16 || fmt == Format::Unknown || static_cast<size_t>(width) * height > 4096u * 4096u)
        return false;


    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (fmt == Format::PNG) { // the whole picture is one PNG after the header
        const uint8_t* png = raw + file_size;
        if (file_size + 8 >= size || png[0] != 0x89 || std::memcmp(png + 1, "PNG", 3) != 0 || !decode_png(png, size - file_size, rgba, w, h))
            return false;
        return finish(std::move(rgba), w, h, static_cast<int>(width), static_cast<int>(height), large, out);
    }

    // the per-mip compressed sizes (extra data type 4), when the mips are LZ4-compressed
    bool compressed = false;
    std::vector<uint32_t> packed;
    for (uint32_t i = 0; i < extra_count && i < 32; ++i) {
        const size_t at = data + 0x20 + extra_offset + static_cast<size_t>(i) * 12;
        if (at + 12 > size)
            return false;
        if (u32(at) != 4)
            continue;
        const size_t body = at + 4 + u32(at + 4);
        if (body + 12 > size)
            return false;
        const uint32_t flag = u32(body), list = u32(body + 4), count = u32(body + 8);
        const size_t list_at = body + 4 + list;
        if (flag > 1 || count != mips || list_at + count * 4 > size)
            return false;
        compressed = flag == 1;
        for (uint32_t k = 0; k < count; ++k)
            packed.push_back(u32(list_at + k * 4));
        break;
    }

    const auto dim = [](uint32_t v, uint32_t level) { return std::max(v >> level, 1u); };
    const auto on_disk = [&](uint32_t level) -> size_t {
        const size_t plain = mip_bytes(fmt, dim(width, level), dim(height, level));
        if (!compressed || level >= packed.size())
            return plain;
        return std::min<size_t>(packed[level], plain);
    };

    // the mip to read: Large the biggest; Small the smallest that is still at least 128 px wide
    uint32_t pick = 0;
    if (!large)
        for (uint32_t l = 0; l < mips; ++l)
            if (dim(width, l) >= 128)
                pick = l;
    size_t cursor = file_size;
    for (uint32_t l = mips; l-- > pick + 1;)
        cursor += on_disk(l);
    const size_t stored = on_disk(pick);
    const uint32_t mw = dim(width, pick), mh = dim(height, pick);
    const size_t plain = mip_bytes(fmt, mw, mh);
    if (cursor + stored > size)
        return false;
    std::vector<uint8_t> pixels(plain);
    if (stored < plain) {
        if (!lz4_block(raw + cursor, stored, pixels.data(), plain))
            return false;
    } else {
        std::memcpy(pixels.data(), raw + cursor, plain);
    }

    to_rgba(fmt, pixels.data(), mw, mh, rgba);
    // Some DXT5 pictures (the default agents) were compiled with the "YCoCg conversion": luma in alpha, the two chroma channels in red /
    // green scaled by blue. The compiler says so in the texture's header (its resource edit info).
    static constexpr char kYCoCg[] = "YCoCg";
    if (fmt == Format::BC3 && std::search(raw, raw + std::min<size_t>(file_size, size), kYCoCg, kYCoCg + 5) != raw + std::min<size_t>(file_size, size)) {
        for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
            const int scale = (rgba[i + 2] >> 3) + 1;
            const int co = (static_cast<int>(rgba[i]) - 128) / scale, cg = (static_cast<int>(rgba[i + 1]) - 128) / scale, y = rgba[i + 3];
            rgba[i] = static_cast<uint8_t>(std::clamp(y + co - cg, 0, 255));
            rgba[i + 1] = static_cast<uint8_t>(std::clamp(y + cg, 0, 255));
            rgba[i + 2] = static_cast<uint8_t>(std::clamp(y - co - cg, 0, 255));
            rgba[i + 3] = 255;
        }
    }
    return finish(std::move(rgba), static_cast<int>(mw), static_cast<int>(mh), static_cast<int>(width), static_cast<int>(height), large, out);
}

// The picture read: shrunk to its size class, then its mip chain.
bool finish(std::vector<uint8_t> rgba, int w, int h, int canvas_w, int canvas_h, bool large, Picture& out) {
    if (!large && w >= 192) { // list rows: about 128 px wide is plenty
        int nw = 0, nh = 0;
        rgba = shrink(rgba, w, h, w / 128, nw, nh);
        w = nw;
        h = nh;
    } else if (large && w > 1024) {
        int nw = 0, nh = 0;
        rgba = shrink(rgba, w, h, (w + 511) / 512, nw, nh);
        w = nw;
        h = nh;
    }

    out.canvas_w = canvas_w;
    out.canvas_h = canvas_h;
    out.w = w;
    out.h = h;
    out.levels.clear();
    out.levels.push_back(std::move(rgba));
    // the mip chain, down to about 8 px: drawn smaller than it is, the picture stays smooth
    int lw = w, lh = h;
    while (lw >= 16 && lh >= 16 && out.levels.size() < 8) {
        int nw = 0, nh = 0;
        std::vector<uint8_t> next = shrink(out.levels.back(), lw, lh, 2, nw, nh);
        out.levels.push_back(std::move(next));
        lw = nw;
        lh = nh;
    }
    out.ok = true;
    return true;
}

void worker() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); // for the PNG decoder
    struct ComDone {
        bool on;
        ~ComDone() {
            if (on)
                CoUninitialize();
        }
    } com_done{com};
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> l(g_mutex);
            g_wake.wait(l, [] { return g_stop || !g_jobs.empty(); });
            if (g_stop)
                return;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
            g_busy = true;
        }
        Picture pic;
        pic.key = job.key;
        std::vector<uint8_t> file;
        bool own = false;
        {
            std::lock_guard<std::mutex> l(g_mutex);
            if (const auto it = g_images.find(job.path); it != g_images.end()) {
                file = it->second;
                own = true;
            }
        }
        if (own) {
            std::vector<uint8_t> rgba;
            int w = 0, h = 0;
            if (decode_png(file.data(), file.size(), rgba, w, h) && w > 0 && h > 0)
                finish(std::move(rgba), w, h, w, h, job.large, pic);
        } else if (load_vpk() && read_vpk(job.path + "_png", file)) {
            decode(file, job.large, pic);
        }
        {
            std::lock_guard<std::mutex> l(g_mutex);
            g_done.push_back(std::move(pic));
            g_busy = false;
        }
    }
}

void ensure_thread() {
    if (!g_thread.joinable()) {
        g_stop = false;
        g_thread = std::thread(worker);
    }
}

ID3D11ShaderResourceView* make_texture(const Picture& p) {
    if (!g_device || p.levels.empty())
        return nullptr;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(p.w);
    td.Height = static_cast<UINT>(p.h);
    td.MipLevels = static_cast<UINT>(p.levels.size());
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sub[8]{};
    int lw = p.w;
    for (size_t i = 0; i < p.levels.size(); ++i) {
        sub[i].pSysMem = p.levels[i].data();
        sub[i].SysMemPitch = static_cast<UINT>(lw * 4);
        lw = std::max(lw / 2, 1);
    }
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g_device->CreateTexture2D(&td, sub, &tex)) || !tex)
        return nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    const HRESULT hr = g_device->CreateShaderResourceView(tex, nullptr, &srv);
    tex->Release(); // the view keeps it
    return SUCCEEDED(hr) ? srv : nullptr;
}

void release(Entry& e) {
    if (e.srv)
        e.srv->Release();
    e.srv = nullptr;
    e.icon = {};
}

// Lets go of the pictures nobody asked for for the longest time, past the caps.
void evict() {
    for (const bool large : {false, true}) {
        const size_t cap = large ? kMaxLarge : kMaxSmall;
        size_t ready = 0;
        for (const auto& [k, e] : g_cache)
            ready += (e.state == State::Ready && e.large == large) ? 1 : 0;
        while (ready > cap) {
            auto oldest = g_cache.end();
            for (auto it = g_cache.begin(); it != g_cache.end(); ++it)
                if (it->second.state == State::Ready && it->second.large == large && it->second.used < g_frame &&
                    (oldest == g_cache.end() || it->second.used < oldest->second.used))
                    oldest = it;
            if (oldest == g_cache.end())
                break;
            release(oldest->second);
            g_cache.erase(oldest);
            --ready;
        }
    }
}

} // namespace

void set_game_dir(const wchar_t* csgo_dir) { g_dir = csgo_dir ? csgo_dir : L""; }

void set_device(ID3D11Device* device) { g_device = device; }

void pump() {
    ++g_frame;
    std::deque<Picture> done;
    {
        std::lock_guard<std::mutex> l(g_mutex);
        for (int i = 0; i < kUploadsPerFrame && !g_done.empty(); ++i) {
            done.push_back(std::move(g_done.front()));
            g_done.pop_front();
        }
    }
    for (Picture& p : done) {
        const auto it = g_cache.find(p.key);
        if (it == g_cache.end())
            continue;
        Entry& e = it->second;
        ID3D11ShaderResourceView* srv = p.ok ? make_texture(p) : nullptr;
        if (!srv) {
            e.state = State::Failed;
            continue;
        }
        e.srv = srv;
        e.icon.id = reinterpret_cast<ImTextureID>(srv);
        e.icon.w = p.canvas_w;
        e.icon.h = p.canvas_h;
        e.state = State::Ready;
    }
    if (g_cache.size() > kMaxSmall + kMaxLarge)
        evict();
}

const Icon* get(const std::string& path, Size size) {
    if (path.empty() || !g_device)
        return nullptr;
    const bool large = size == Size::Large;
    std::string key = (large ? "L:" : "S:") + path;
    auto it = g_cache.find(key);
    if (it == g_cache.end()) {
        Entry e;
        e.large = large;
        e.used = g_frame;
        it = g_cache.emplace(key, e).first;
        ensure_thread();
        {
            std::lock_guard<std::mutex> l(g_mutex);
            g_jobs.push_back({std::move(key), path, large});
        }
        g_wake.notify_one();
    }
    it->second.used = g_frame;
    if (it->second.state == State::Ready)
        return &it->second.icon;
    if (large) // until the big one is there, the small one if it is
        if (const auto s = g_cache.find("S:" + path); s != g_cache.end() && s->second.state == State::Ready) {
            s->second.used = g_frame;
            return &s->second.icon;
        }
    return nullptr;
}

bool missing(const std::string& path, Size size) {
    const auto it = g_cache.find((size == Size::Large ? "L:" : "S:") + path);
    return it != g_cache.end() && it->second.state == State::Failed;
}

void set_image(const std::string& path, std::vector<uint8_t> bytes) {
    std::lock_guard<std::mutex> l(g_mutex);
    g_images[path] = std::move(bytes);
}

void drop_image(const std::string& path) {
    std::lock_guard<std::mutex> l(g_mutex);
    g_images.erase(path);
}

void wait_idle(unsigned milliseconds) {
    const ULONGLONG until = GetTickCount64() + milliseconds;
    while (GetTickCount64() < until) {
        {
            std::lock_guard<std::mutex> l(g_mutex);
            if (g_jobs.empty() && !g_busy)
                return;
        }
        Sleep(5);
    }
}

int ready_count() {
    int n = 0;
    for (const auto& [k, e] : g_cache)
        n += e.state == State::Ready ? 1 : 0;
    return n;
}

int failed_count() {
    int n = 0;
    for (const auto& [k, e] : g_cache)
        n += e.state == State::Failed ? 1 : 0;
    return n;
}

void shutdown() {
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_stop = true;
        g_jobs.clear();
    }
    g_wake.notify_all();
    if (g_thread.joinable())
        g_thread.join();
    {
        std::lock_guard<std::mutex> l(g_mutex);
        g_done.clear();
        g_images.clear();
    }
    for (auto& [k, e] : g_cache)
        release(e);
    g_cache.clear();
    g_vpk.archives.clear();
    g_vpk.files.clear();
    g_vpk.loaded = false;
}

} // namespace ui::icons
