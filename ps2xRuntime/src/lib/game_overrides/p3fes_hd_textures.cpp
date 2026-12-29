#include "p3fes_hd_textures.h"
#include "p3fes_disc_films.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <mutex>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif
#include <thread>
#include <unordered_map>
#include <unordered_set>
#if defined(PLATFORM_VITA)
#include <psp2/kernel/threadmgr.h>
#endif

namespace p3fes_hd_textures
{
namespace
{
std::uint64_t mix(std::uint64_t v)
{
    v = (v ^ (v >> 30u)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27u)) * 0x94D049BB133111EBull;
    return v ^ (v >> 31u);
}
#if defined(PLATFORM_VITA)
constexpr const char *kDumpFolder = "ux0:data/p3fes/hd-dump", *kIndex = "ux0:data/p3fes/hd.idx", *kPack = "ux0:data/p3fes/hd.pak";
#else
constexpr const char *kDumpFolder = "hd-dump", *kIndex = "hd.idx", *kPack = "hd.pak";
#endif

std::uint64_t nowUs()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct Colour { std::uint8_t c[4]; };

// What the 5 or 6 bits of an end colour stand for.
int level(int bits, int v) { return bits == 5 ? v << 3 | v >> 2 : v << 2 | v >> 4; }

// For every value the two ends whose colour two thirds of the way comes closest: rounding a colour to 5:6:5 tints it.
struct Middle { std::uint8_t ends[2][256][2]; }; // 5 bits, 6 bits
const Middle &middle()
{
    static const Middle table = [] {
        Middle t{};
        for (int bits = 5; bits <= 6; ++bits)
            for (int v = 0; v < 256; ++v)
            {
                int least = 1 << 20;
                for (int a = 0; a < 1 << bits; ++a)
                    for (int b = 0; b < 1 << bits; ++b)
                    {
                        const int x = level(bits, a), y = level(bits, b), off = std::abs(2 * x + y - 3 * v) * 32 + std::abs(x - y);
                        if (off < least)
                            least = off, t.ends[bits - 5][v][0] = static_cast<std::uint8_t>(a), t.ends[bits - 5][v][1] = static_cast<std::uint8_t>(b);
                    }
            }
        return t;
    }();
    return table;
}

// One DXT5 block from 16 texels, for letters: their colours lie on a line, from the darkest to the lightest that shows.
void encodeBlock(const Colour *t, std::uint8_t *out)
{
    int a0 = 0, a1 = 255;
    int low = -1, high = -1, lowSum = 0, highSum = 0;
    for (int i = 0; i < 16; ++i)
    {
        a0 = std::max<int>(a0, t[i].c[3]);
        a1 = std::min<int>(a1, t[i].c[3]);
        const int sum = t[i].c[0] + t[i].c[1] + t[i].c[2];
        if (t[i].c[3] == 0u && low >= 0)
            continue;
        if (low < 0 || sum < lowSum || t[low].c[3] == 0u) low = i, lowSum = sum;
        if (high < 0 || sum > highSum || t[high].c[3] == 0u) high = i, highSum = sum;
    }
    out[0] = static_cast<std::uint8_t>(a0);
    out[1] = static_cast<std::uint8_t>(a1);
    std::uint64_t bits = 0u;
    if (a0 != a1)
        for (int i = 0; i < 16; ++i)
        {
            const int step = ((a0 - t[i].c[3]) * 14 + (a0 - a1)) / (2 * (a0 - a1)); // 0: a0 ... 7: a1
            bits |= static_cast<std::uint64_t>(step == 0 ? 0 : step == 7 ? 1 : step + 1) << (3 * i);
        }
    for (int i = 0; i < 6; ++i)
        out[2 + i] = static_cast<std::uint8_t>(bits >> (8 * i));
    constexpr int kBits[3] = {5, 6, 5};
    int ends[2][3] = {};
    std::uint32_t steps = 0u;
    int d[3], length = 0;
    for (int k = 0; k < 3; ++k)
        d[k] = t[low].c[k] - t[high].c[k], length += d[k] * d[k];
    if (length == 0)
    {
        steps = 0xAAAAAAAAu;
        for (int k = 0; k < 3; ++k)
            for (int e = 0; e < 2; ++e)
                ends[e][k] = middle().ends[kBits[k] - 5][t[high].c[k]][e];
    }
    else
    {
        // Sums for the error of every pair of ends; w: thirds of the high end
        int aa = 0, bb = 0, ab = 0, ac[3] = {}, bc[3] = {};
        for (int i = 0; i < 16; ++i)
        {
            int along = 0;
            for (int k = 0; k < 3; ++k)
                along += (t[i].c[k] - t[high].c[k]) * d[k];
            const int step = std::clamp((along * 6 + length) / (2 * length), 0, 3), w = 3 - step; // 0: high ... 3: low
            steps |= static_cast<std::uint32_t>(step == 0 ? 0 : step == 3 ? 1 : step + 1) << (2 * i);
            if (t[i].c[3] == 0u)
                continue;
            aa += w * w, bb += step * step, ab += w * step;
            for (int k = 0; k < 3; ++k)
                ac[k] += 3 * w * t[i].c[k], bc[k] += 3 * step * t[i].c[k];
        }
        for (int k = 0; k < 3; ++k)
        {
            const int most = (1 << kBits[k]) - 1, near0 = (t[high].c[k] * most + 127) / 255, near1 = (t[low].c[k] * most + 127) / 255;
            int least = 0;
            for (int a = std::max(0, near0 - 1); a <= std::min(most, near0 + 1); ++a)
                for (int b = std::max(0, near1 - 1); b <= std::min(most, near1 + 1); ++b)
                {
                    const int x = level(kBits[k], a), y = level(kBits[k], b), off = aa * x * x + bb * y * y + 2 * (ab * x * y - ac[k] * x - bc[k] * y);
                    if (off < least)
                        least = off, ends[0][k] = a, ends[1][k] = b;
                }
        }
    }
    std::uint16_t packed[2];
    for (int e = 0; e < 2; ++e)
        packed[e] = static_cast<std::uint16_t>(ends[e][0] << 11 | ends[e][1] << 5 | ends[e][2]);
    // The Vita reads step 3 as black when the first end is not the larger number, as in DXT1 (the emulator does not).
    if (packed[0] < packed[1])
    {
        std::swap(packed[0], packed[1]);
        steps ^= 0x55555555u;
    }
    else if (packed[0] == packed[1])
        steps = 0u;
    std::memcpy(out + 8, packed, 4u);
    std::memcpy(out + 12, &steps, 4u);
}

// The colours of a letter in the order they appear, and the number of each texel's colour. More than 16: false.
bool label(const TextureData &texture, std::vector<std::uint32_t> &labels, std::vector<std::uint32_t> &colours)
{
    const std::size_t texels = static_cast<std::size_t>(texture.width) * texture.height;
    if (texels == 0u || texture.rgba.size() != texels * 4u)
        return false;
    labels.resize(texels);
    colours.clear();
    for (std::size_t i = 0u; i < texels; ++i)
    {
        std::uint32_t c;
        std::memcpy(&c, texture.rgba.data() + 4u * i, 4u);
        std::size_t n = 0u;
        while (n < colours.size() && colours[n] != c)
            ++n;
        if (n == colours.size())
        {
            if (n == 16u)
                return false;
            colours.push_back(c);
        }
        labels[i] = static_cast<std::uint32_t>(n);
    }
    return true;
}
}

std::uint64_t hash(std::uint32_t width, std::uint32_t height, const std::uint8_t *rgba)
{
    const std::size_t texels = static_cast<std::size_t>(width) * height;
    std::uint64_t a = 0u, b = 0u;
    std::uint32_t k1 = 0u, k2 = 0u;
    for (std::size_t i = 0u; i < texels; i += 2u)
    {
        if ((i & 7u) == 0u)
            __builtin_prefetch(rgba + i * 4u + 256u);
        std::uint32_t two[2] = {0u, 0u};
        std::memcpy(two, rgba + i * 4u, i + 1u < texels ? 8u : 4u);
        k1 += 0x9E3779B1u;
        k2 += 0x85EBCA77u;
        a += static_cast<std::uint64_t>(two[0] ^ k1) * (two[1] ^ k2);
        b += static_cast<std::uint64_t>(two[0] + k2) * static_cast<std::uint32_t>(two[1] + k1);
    }
    return mix(a + mix(b + ((static_cast<std::uint64_t>(width) << 32u) | height)));
}

bool unpackLz4(const std::uint8_t *from, std::size_t size, std::uint8_t *to, std::size_t wanted)
{
    const std::uint8_t *const end = from + size;
    std::uint8_t *const start = to, *const stop = to + wanted;
    const auto length = [&](std::size_t n) -> std::size_t {
        if (n == 15u)
            for (std::uint8_t more = 255u; more == 255u;)
            {
                if (from == end)
                    return ~std::size_t{0} / 2u;
                more = *from++;
                n += more;
            }
        return n;
    };
    while (from != end)
    {
        const std::uint8_t token = *from++;
        const std::size_t plain = length(token >> 4u);
        if (plain > static_cast<std::size_t>(end - from) || plain > static_cast<std::size_t>(stop - to))
            return false;
        std::memcpy(to, from, plain);
        from += plain;
        to += plain;
        if (from == end)
            return to == stop;
        if (end - from < 2)
            return false;
        const std::size_t back = from[0] | static_cast<std::size_t>(from[1]) << 8u;
        from += 2;
        std::size_t copy = length(token & 15u) + 4u;
        if (back == 0u || back > static_cast<std::size_t>(to - start) || copy > static_cast<std::size_t>(stop - to))
            return false;
        if (back >= copy)
            std::memcpy(to, to - back, copy), to += copy;
        else
            for (; copy != 0u; --copy, ++to)
                *to = *(to - back);
    }
    return to == stop;
}

bool letterHash(const TextureData &texture, std::uint64_t &key)
{
    static thread_local std::vector<std::uint32_t> labels, colours;
    if (!label(texture, labels, colours) || colours.size() < 2u)
        return false;
    key = hash(texture.width, texture.height, reinterpret_cast<const std::uint8_t *>(labels.data()));
    return true;
}

std::vector<std::uint8_t> colourLetter(const TextureData &texture, const std::uint8_t *shape)
{
    static thread_local std::vector<std::uint32_t> labels, colours;
    const std::uint32_t w = texture.width, h = texture.height, wide = 2u * w + 2u * kEdge, high = 2u * h + 2u * kEdge;
    if (!label(texture, labels, colours))
        return {};
    // Which step of the shape each colour stands for: the one that is most often in the middle of its texels.
    std::array<std::array<std::uint16_t, 16>, 16> votes{};
    for (std::uint32_t y = 0u; y < h; ++y)
        for (std::uint32_t x = 0u; x < w; ++x)
        {
            const std::uint8_t *at = shape + (kEdge + 2u * y) * wide + kEdge + 2u * x;
            const unsigned middle = (at[0] + at[1] + at[wide] + at[wide + 1u] + 2u) / 4u;
            ++votes[labels[y * w + x]][(middle + 8u) / 17u];
        }
    // The palette runs from the background to the full letter, so the colours stay in the order of their steps.
    struct Step { float at; Colour colour; };
    std::vector<Step> steps;
    for (std::size_t n = 0u; n < colours.size(); ++n)
    {
        float sum = 0.0f, count = 0.0f;
        for (int i = 0; i < 16; ++i)
            sum += static_cast<float>(votes[n][i]) * static_cast<float>(i) * 17.0f, count += static_cast<float>(votes[n][i]);
        Step step{count > 0.0f ? sum / count : 0.0f, {}};
        std::memcpy(step.colour.c, &colours[n], 4u);
        steps.push_back(step);
    }
    // The background is the colour most often found where the shape is empty; a faint edge may lie as low on average.
    std::size_t background = 0u;
    for (std::size_t n = 1u; n < colours.size(); ++n)
        if (votes[n][0] > votes[background][0])
            background = n;
    steps[background].at = -1.0f;
    std::sort(steps.begin(), steps.end(), [](const Step &a, const Step &b) { return a.at < b.at; });
    steps.front().at = 0.0f;
    for (std::size_t n = 1u; n < steps.size(); ++n)
        steps[n].at = std::max(steps[n].at, steps[n - 1u].at + 1.0f);
    if (steps.size() > 1u && steps[0].colour.c[3] == 0u) // the background shows nothing: no edge in its colour
        std::memcpy(steps[0].colour.c, steps[1].colour.c, 3u);
    std::array<Colour, 256> ramp;
    std::size_t k = 0u;
    for (int v = 0; v < 256; ++v)
    {
        while (k + 1u < steps.size() && steps[k + 1u].at <= static_cast<float>(v))
            ++k;
        const Step &a = steps[k], &b = steps[std::min(k + 1u, steps.size() - 1u)];
        const float part = b.at > a.at ? std::clamp((static_cast<float>(v) - a.at) / (b.at - a.at), 0.0f, 1.0f) : 0.0f;
        for (int c = 0; c < 4; ++c)
            ramp[v].c[c] = static_cast<std::uint8_t>(static_cast<float>(a.colour.c[c]) + part * static_cast<float>(b.colour.c[c] - a.colour.c[c]) + 0.5f);
    }
    std::vector<std::uint8_t> blocks(static_cast<std::size_t>(wide / 4u) * (high / 4u) * 16u);
    std::uint8_t *out = blocks.data();
    for (std::uint32_t y = 0u; y < high; y += 4u)
        for (std::uint32_t x = 0u; x < wide; x += 4u, out += 16u)
        {
            Colour t[16];
            for (std::uint32_t i = 0u; i < 16u; ++i)
                t[i] = ramp[shape[(y + i / 4u) * wide + x + i % 4u]];
            encodeBlock(t, out);
        }
    return blocks;
}

namespace
{
using p3fes::native_renderer::HdMemory;
using p3fes::native_renderer::Renderer;

struct Job
{
    std::string name;
    std::shared_ptr<const TextureData> texture; // null when `entry` is known
    const Entry *entry = nullptr;
    std::shared_ptr<HdMemory> memory;
    std::uint64_t askedUs = 0u; // as in Ready
    unsigned askedFrame = 0u;
};
struct Made { const std::uint8_t *ram; std::uint32_t raster; std::string name; std::uint64_t atUs; };
struct Live { std::string name; bool found; };     // a raster of the game; found: the renderer was told
struct Found { std::string name; const Entry *entry; };

std::vector<Entry> g_index;
std::FILE *g_pack = nullptr;
std::mutex g_mutex;
std::condition_variable g_wake;       // for the loader
// Under g_mutex, like all to g_ready. In the order the loader takes them: small ones and letters, large ones on the screen, those
// that are made ahead, and rasters to look at.
std::deque<Job> g_smallJobs, g_jobs, g_aheadJobs;
std::deque<Made> g_made;
std::unordered_map<std::uint32_t, Live> g_live;
std::vector<Found> g_found;
std::vector<std::string> g_gone;
std::deque<Ready> g_ready;
std::atomic<bool> g_on{true}, g_running{false};
std::atomic<bool (*)(const std::uint8_t *, std::uint32_t, TextureData &)> g_decoder{nullptr};
std::atomic<unsigned> g_waiting{0u}, g_missing{0u}, g_failed{0u}, g_ahead{0u};
// Render thread
unsigned g_shown[3], g_refused = 0u, g_frame = 0u, g_atOnce = 0u;
struct Later { unsigned pictures = 0u, much = 0u; std::uint64_t longestUs = 0u, totalUs = 0u, frames = 0u; } g_later[2]; // large, small
std::uint64_t g_workUs = 0u, g_mostWorkUs = 0u;
unsigned g_workFrames = 0u;
std::vector<Found> g_pending;                                                   // found, no memory yet
std::unordered_map<std::string, std::pair<std::uint64_t, unsigned>> g_awaited;  // shown while on its way: time and frame
bool g_diag = false; // set in open(): the settings are read after the constructors have run

const Entry *find(std::uint64_t key)
{
    const auto found = std::lower_bound(g_index.begin(), g_index.end(), key, [](const Entry &e, std::uint64_t k) { return e.hash < k; });
    return found != g_index.end() && found->hash == key ? &*found : nullptr;
}

bool readAt(std::uint32_t offset, std::uint8_t *to, std::size_t size)
{
    return std::fseek(g_pack, static_cast<long>(offset) * 16L, SEEK_SET) == 0 && std::fread(to, 1u, size, g_pack) == size;
}

// Loader only: the shapes of all letters, packed, about 350 KB in one piece. A new text must not wait for the card.
std::vector<std::uint8_t> g_letters;
std::uint32_t g_firstLetter = 0u;
void readLetters()
{
    std::uint64_t first = ~0ull, last = 0u;
    for (const Entry &e : g_index)
        if (e.kind == Letter)
        {
            first = std::min<std::uint64_t>(first, e.offset);
            last = std::max<std::uint64_t>(last, e.offset * 16ull + e.packed);
        }
    if (last == 0u || last - first * 16u > (4u << 20u))
        return;
    g_firstLetter = static_cast<std::uint32_t>(first);
    g_letters.resize(static_cast<std::size_t>(last - first * 16u));
    if (!readAt(g_firstLetter, g_letters.data(), g_letters.size()))
        g_letters.clear();
}

// What was read lately, still packed: expressions of a speaker and pieces of the menus come again and again.
const std::uint8_t *readPacked(const Entry &entry)
{
    struct Kept { std::uint32_t offset; std::vector<std::uint8_t> bytes; };
    static std::list<Kept> kept; // the latest in front
    static std::size_t bytes = 0u;
    constexpr std::size_t kMost = 12u << 20u;
    if (entry.offset >= g_firstLetter && (entry.offset - g_firstLetter) * 16ull + entry.packed <= g_letters.size())
        return g_letters.data() + (entry.offset - g_firstLetter) * 16u;
    for (auto it = kept.begin(); it != kept.end(); ++it)
        if (it->offset == entry.offset)
        {
            kept.splice(kept.begin(), kept, it);
            return kept.front().bytes.data();
        }
    if (entry.packed > kMost)
        return nullptr;
    Kept next{entry.offset, std::vector<std::uint8_t>(entry.packed)};
    if (!readAt(entry.offset, next.bytes.data(), entry.packed))
        return nullptr;
    bytes += entry.packed;
    kept.push_front(std::move(next));
    while (bytes > kMost)
    {
        bytes -= kept.back().bytes.size();
        kept.pop_back();
    }
    return kept.front().bytes.data();
}

// The picture unpacked; null: cannot be read. The last one stays, so that one fetched ahead is only copied when it is needed.
const std::uint8_t *unpacked(const Entry &entry)
{
    static std::vector<std::uint8_t> plain;
    static const Entry *held = nullptr;
    if (held == &entry)
        return plain.data();
    const std::uint8_t *packed = readPacked(entry);
    if (!packed || entry.packed == entry.size)
        return packed;
    held = nullptr;
    plain.resize(entry.size);
    if (!unpackLz4(packed, entry.packed, plain.data(), plain.size()))
        return nullptr;
    held = &entry;
    return plain.data();
}

void load(const Job &job)
{
    if (job.texture && job.texture->compact())
    {
        Job plain = job;
        plain.texture = std::make_shared<const TextureData>(job.texture->expanded());
        return load(plain);
    }
    const std::uint64_t t0 = nowUs();
    static std::unordered_set<std::string> missing; // a name stands for the same texels for ever
    const Entry *entry = job.entry;
    if (!entry && missing.count(job.name) == 0u)
        entry = find(hash(job.texture->width, job.texture->height, job.texture->rgba.data()));
    const TextureData none, &texture = job.texture ? *job.texture : none;
    const std::uint32_t width = job.texture ? texture.width : entry->width, height = job.texture ? texture.height : entry->height;
    std::uint64_t key;
    if (!entry && missing.count(job.name) == 0u && texture.width <= kSmallSide && texture.height <= kSmallSide && letterHash(texture, key))
        entry = find(key);
    // The renderer may take the memory back only after this, also when nothing comes.
    struct Answer
    {
        HdMemory *memory;
        bool good = false;
        ~Answer() { if (memory) memory->state.store(good ? HdMemory::Written : HdMemory::Failed, std::memory_order_release); }
    } answer{job.memory.get()};
    if (!entry || entry->width != width || entry->height != height)
    {
        if (missing.size() >= 4096u)
            missing.clear();
        const bool known = !missing.insert(job.name).second;
        g_missing += !known;
        if (g_diag && !known)
            std::fprintf(stderr, "[p3fes-hd] missing %s %ux%u\n", job.name.c_str(), width, height);
        return;
    }
    Ready ready;
    ready.name = job.name;
    ready.kind = static_cast<Kind>(entry->kind);
    ready.width = width;
    ready.height = height;
    ready.askedUs = job.askedUs;
    ready.askedFrame = job.askedFrame;
    if (ready.kind == Large && !job.memory)
        return; // counted when it was refused
    const std::uint64_t t1 = nowUs();
    const std::uint8_t *const bytes = unpacked(*entry);
    const std::uint64_t t2 = nowUs();
    const std::size_t blocks = static_cast<std::size_t>(width / 2u) * (height / 2u) * 16u;
    const std::size_t steps = (2u * width + 2u * kEdge) * static_cast<std::size_t>(2u * height + 2u * kEdge);
    bool good = bytes && entry->size == (ready.kind == Large ? blocks : steps); // DXT5 has one byte for a texel, as a shape has
    if (good && ready.kind == Large)
        std::memcpy(job.memory->pixels, bytes, entry->size);
    else if (good && ready.kind == Letter)
        good = job.texture && !(ready.blocks = colourLetter(texture, bytes)).empty();
    else if (good)
        ready.blocks.assign(bytes, bytes + entry->size);
    if (!good)
    {
        ++g_failed;
        return;
    }
    answer.good = ready.kind == Large;
    if (g_diag)
        std::fprintf(stderr, "[p3fes-hd] %s %ux%u kind %d%s: waited %.1f, found %.1f, read %.1f, written %.1f ms\n", job.name.c_str(), width, height, static_cast<int>(ready.kind),
                     job.askedUs ? "" : " ahead", job.askedUs ? (t0 - job.askedUs) / 1000.0 : 0.0, (t1 - t0) / 1000.0, (t2 - t1) / 1000.0, (nowUs() - t2) / 1000.0);
    const std::lock_guard<std::mutex> lock(g_mutex);
    g_ready.push_back(std::move(ready));
}

// If there is an HD picture for this raster, reads it and has the renderer told. Reads the memory of the game while that runs: when the
// texels are not complete yet, their hash is simply not found.
void fetchAhead(const Made &made)
{
    static TextureData texture;
    const auto decode = g_decoder.load(std::memory_order_acquire);
    const std::uint64_t t0 = nowUs();
    if (!decode || !decode(made.ram, made.raster, texture))
        return;
    const Entry *entry = find(hash(texture.width, texture.height, texture.rgba.data()));
    const bool got = entry && entry->kind == Large && entry->width == texture.width && entry->height == texture.height && readPacked(*entry);
    if (g_diag)
        std::fprintf(stderr, "[p3fes-hd] ahead %s %ux%u: %s, %.1f ms\n", made.name.c_str(), texture.width, texture.height, got ? "read" : "not in the pack", (nowUs() - t0) / 1000.0);
    if (!got)
        return;
    const std::lock_guard<std::mutex> lock(g_mutex);
    const auto live = g_live.find(made.raster);
    if (live == g_live.end() || live->second.name != made.name) // filled again or gone meanwhile
        return;
    live->second.found = true;
    g_found.push_back({made.name, entry});
    ++g_ahead;
}

void loader()
{
#if defined(PLATFORM_VITA)
    // Behind everything else on core 2: a picture that comes a moment later is better than a frame that does.
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 170);
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x40000);
#endif
    readLetters();
    constexpr std::uint64_t kSettleUs = 12000u; // from the last call to the texels
    for (;;)
    {
        Job job;
        Made made{};
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            for (;;)
            {
                std::deque<Job> &jobs = !g_smallJobs.empty() ? g_smallJobs : !g_jobs.empty() ? g_jobs : g_aheadJobs;
                if (!jobs.empty())
                {
                    job = std::move(jobs.front());
                    jobs.pop_front();
                    break;
                }
                if (g_made.empty())
                {
                    g_wake.wait(lock);
                    continue;
                }
                const std::uint64_t now = nowUs(), due = g_made.front().atUs + kSettleUs;
                if (now >= due)
                {
                    made = g_made.front();
                    g_made.pop_front();
                    break;
                }
                g_wake.wait_for(lock, std::chrono::microseconds(due - now));
            }
        }
        if (!job.texture && !job.entry)
        {
            fetchAhead(made);
            continue;
        }
        if (!job.texture || job.texture.use_count() > 1) // else the game has given it back meanwhile
            load(job);
        else if (job.memory)
            job.memory->state.store(HdMemory::Failed, std::memory_order_release);
        --g_waiting;
    }
}

bool open()
{
    const char *option = std::getenv("P3FES_HD_TEXTURES");
    if (option && *option == '0')
        g_on = false;
    const char *diag = std::getenv("P3FES_HD_DIAG");
    g_diag = diag && *diag == '1';
    // One file with the index and the pictures: any *.pak that begins with "P3FA". Or hd.idx and hd.pak, as earlier versions had them.
#if defined(PLATFORM_VITA)
    static const std::string single = p3fes_disc_films::packPath("ux0:data/p3fes/", "P3FA");
#else
    static const std::string single;
#endif
    const char *const index = single.empty() ? kIndex : single.c_str(), *const pack = single.empty() ? kPack : index;
    std::FILE *file = std::fopen(index, "rb");
    if (!file)
        return false;
    std::uint32_t head[4] = {};
    bool good = std::fread(head, 4u, 4u, file) == 4u && std::memcmp(head, single.empty() ? "P3HD" : "P3FA", 4u) == 0 && head[1] == 1u && head[2] != 0u && head[2] <= 65536u;
    if (good)
    {
        g_index.resize(head[2]);
        good = std::fread(g_index.data(), sizeof(Entry), g_index.size(), file) == g_index.size() &&
               std::is_sorted(g_index.begin(), g_index.end(), [](const Entry &a, const Entry &b) { return a.hash < b.hash; });
    }
    std::fclose(file);
    g_pack = good ? std::fopen(pack, "rb") : nullptr;
    std::fprintf(stderr, "[p3fes-hd] %s: %u pictures, %s\n", index, static_cast<unsigned>(head[2]), g_pack ? (g_on ? "on" : "off") : "cannot be used");
    if (!g_pack)
        return false;
    std::setvbuf(g_pack, nullptr, _IONBF, 0u);
    std::thread(loader).detach();
    g_running.store(true, std::memory_order_release);
    return true;
}
}

bool available()
{
    static const bool there = open();
    return there;
}
bool on() { return g_on.load(std::memory_order_relaxed) && available(); }
void setOn(bool value) { g_on = value; }

void setDecoder(bool (*decode)(const std::uint8_t *, std::uint32_t, TextureData &)) { g_decoder.store(decode, std::memory_order_release); }

void rasterMade(const std::uint8_t *ram, std::uint32_t raster, std::uint64_t generation, std::uint64_t revision)
{
    if (!g_running.load(std::memory_order_acquire) || !g_on.load(std::memory_order_relaxed))
        return;
    std::int32_t size[2] = {};
    std::memcpy(size, ram + raster + 12u, 8u);
    const std::int32_t small = static_cast<std::int32_t>(kSmallSide);
    if (size[0] < 8 || size[1] < 8 || size[0] > 1024 || size[1] > 512 || (size[0] <= small && size[1] <= small))
        return;
    char name[40]; // as prepareNativeRasterTexture calls it
    std::snprintf(name, sizeof name, "%X.%llX.%llX", raster, static_cast<unsigned long long>(generation), static_cast<unsigned long long>(revision));
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        Live &live = g_live[raster];
        if (live.found)
            g_gone.push_back(std::move(live.name));
        live = {name, false};
        const auto same = std::find_if(g_made.begin(), g_made.end(), [&](const Made &made) { return made.raster == raster; });
        if (same != g_made.end())
            g_made.erase(same);
        if (g_made.size() == 256u) // a place is loading; what is shown first is asked for anyway
            g_made.pop_front();
        g_made.push_back({ram, raster, name, nowUs()});
    }
    g_wake.notify_one();
}

void rasterGone(std::uint32_t raster)
{
    if (!g_running.load(std::memory_order_acquire))
        return;
    const std::lock_guard<std::mutex> lock(g_mutex);
    const auto live = g_live.find(raster);
    if (live == g_live.end())
        return;
    if (live->second.found)
        g_gone.push_back(std::move(live->second.name));
    g_live.erase(live);
    const auto made = std::find_if(g_made.begin(), g_made.end(), [&](const Made &m) { return m.raster == raster; });
    if (made != g_made.end())
        g_made.erase(made);
}

namespace
{
// Render thread: what the HD pictures cost in a frame
struct Work
{
    std::uint64_t start = nowUs();
    ~Work() { g_frameWorkUs += nowUs() - start; }
    static inline std::uint64_t g_frameWorkUs = 0u;
};

void countLater(bool small, std::uint64_t askedUs, unsigned askedFrame)
{
    Later &later = g_later[small];
    const std::uint64_t took = nowUs() - askedUs;
    ++later.pictures;
    later.much += g_frame - askedFrame > 3u;
    later.totalUs += took;
    later.frames += g_frame - askedFrame;
    later.longestUs = std::max(later.longestUs, took);
}
}

void ask(Renderer &renderer, std::shared_ptr<const TextureData> texture)
{
    if (texture->width > 1024u || texture->height > 512u || texture->width < 8u || texture->height < 8u || (texture->width & 3u) != 0u || (texture->height & 3u) != 0u)
        return;
    const Work work;
    const bool small = texture->width <= kSmallSide && texture->height <= kSmallSide;
    Job job;
    job.name = texture->name;
    job.askedUs = nowUs();
    job.askedFrame = g_frame;
    const auto pending = std::find_if(g_pending.begin(), g_pending.end(), [&](const Found &f) { return f.name == job.name; });
    if (pending != g_pending.end())
    {
        job.entry = pending->entry;
        g_pending.erase(pending);
    }
    if (!small && !(job.memory = renderer.beginHdTexture(job.name, texture->width * 2u, texture->height * 2u)))
    {
        ++g_refused;
        return;
    }
    if (g_diag && !small)
        std::fprintf(stderr, "[p3fes-hd] memory for %s %ux%u on the screen: %.2f ms\n", job.name.c_str(), texture->width, texture->height, (nowUs() - job.askedUs) / 1000.0);
    job.texture = std::move(texture);
    ++g_waiting;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        if (!small)
        {
            const auto made = std::find_if(g_made.begin(), g_made.end(), [&](const Made &m) { return m.name == job.name; });
            if (made != g_made.end())
                g_made.erase(made);
        }
        (small ? g_smallJobs : g_jobs).push_back(std::move(job));
    }
    g_wake.notify_one();
}

void shown(const std::string &name, bool there)
{
    if (there)
    {
        ++g_atOnce;
        return;
    }
    const std::lock_guard<std::mutex> lock(g_mutex);
    const auto job = std::find_if(g_aheadJobs.begin(), g_aheadJobs.end(), [&](const Job &j) { return j.name == name; });
    if (job == g_aheadJobs.end()) // the loader has it in hand, or it has just come
    {
        g_awaited[name] = {nowUs(), g_frame};
        return;
    }
    job->askedUs = nowUs();
    job->askedFrame = g_frame;
    g_jobs.push_back(std::move(*job));
    g_aheadJobs.erase(job);
}

void update(Renderer &renderer)
{
    static std::deque<Ready> ready;
    static std::vector<std::string> gone;
    g_workUs += Work::g_frameWorkUs;
    g_mostWorkUs = std::max(g_mostWorkUs, Work::g_frameWorkUs);
    ++g_workFrames;
    Work::g_frameWorkUs = 0u;
    const Work work;
    ++g_frame;
    {
        const std::lock_guard<std::mutex> lock(g_mutex);
        ready.insert(ready.end(), std::make_move_iterator(g_ready.begin()), std::make_move_iterator(g_ready.end()));
        g_ready.clear();
        g_pending.insert(g_pending.end(), std::make_move_iterator(g_found.begin()), std::make_move_iterator(g_found.end()));
        g_found.clear();
        gone.swap(g_gone);
    }
    for (const std::string &name : gone)
    {
        g_pending.erase(std::remove_if(g_pending.begin(), g_pending.end(), [&](const Found &f) { return f.name == name; }), g_pending.end());
        renderer.forgetHdAhead(name);
    }
    gone.clear();
    // Memory for two of those made ahead in a frame. When it is refused, the picture comes when it is asked for.
    for (int i = 0; i < 2 && !g_pending.empty(); ++i)
    {
        Job job;
        job.name = std::move(g_pending.front().name);
        job.entry = g_pending.front().entry;
        g_pending.erase(g_pending.begin());
        const std::uint64_t t0 = nowUs();
        job.memory = renderer.beginHdTexture(job.name, job.entry->width * 2u, job.entry->height * 2u, true);
        if (g_diag)
            std::fprintf(stderr, "[p3fes-hd] memory for %s %ux%u: %s, %.2f ms\n", job.name.c_str(), job.entry->width, job.entry->height, job.memory ? "yes" : "no", (nowUs() - t0) / 1000.0);
        if (!job.memory)
            continue;
        ++g_waiting;
        {
            const std::lock_guard<std::mutex> lock(g_mutex);
            g_aheadJobs.push_back(std::move(job));
        }
        g_wake.notify_one();
    }
    // Small ones are written into their page here: half a millisecond of it in a frame.
    for (const std::uint64_t start = nowUs(); !ready.empty() && nowUs() - start < 500u;)
    {
        Ready &one = ready.front();
        if (one.kind == Large || renderer.placeHdSmall(one.name, one.width, one.height, one.blocks.data()))
        {
            ++g_shown[one.kind];
            const auto awaited = one.askedUs ? g_awaited.end() : g_awaited.find(one.name);
            if (one.askedUs)
                countLater(one.kind != Large, one.askedUs, one.askedFrame);
            else if (awaited != g_awaited.end())
            {
                countLater(false, awaited->second.first, awaited->second.second);
                g_awaited.erase(awaited);
            }
        }
        else
            ++g_refused;
        ready.pop_front();
    }
}

std::string report(Renderer &renderer)
{
    const unsigned shown = g_shown[0] + g_shown[1] + g_shown[2];
    if (shown + g_missing == 0u)
        return {};
    const auto use = renderer.hdUse();
    char line[560];
    const auto mean = [](std::uint64_t sum, unsigned n) { return n ? static_cast<double>(sum) / n : 0.0; };
    std::snprintf(line, sizeof line, "[p3fes-hd] ready %u (large %u, small %u, letters %u), missing %u, waiting %u, no memory %u, broken %u, found ahead %u | now %u large, %.1f MB, %u pages, %u evicted | "
                                     "large: %u there when first shown, %u later by %.1f frames, %.0f ms (longest %.0f), %u by more than 3 frames | small: later by %.1f frames, %.0f ms (longest %.0f) | "
                                     "render thread %.0f us a frame, most %.0f\n",
                  shown, g_shown[0], g_shown[1], g_shown[2], g_missing.load(), g_waiting.load(), g_refused, g_failed.load(), g_ahead.load(), use.large, static_cast<double>(use.bytes) / 1048576.0,
                  use.pages, use.evictions, g_atOnce, g_later[0].pictures, mean(g_later[0].frames, g_later[0].pictures), mean(g_later[0].totalUs, g_later[0].pictures) / 1000.0,
                  static_cast<double>(g_later[0].longestUs) / 1000.0, g_later[0].much, mean(g_later[1].frames, g_later[1].pictures), mean(g_later[1].totalUs, g_later[1].pictures) / 1000.0,
                  static_cast<double>(g_later[1].longestUs) / 1000.0, mean(g_workUs, g_workFrames), static_cast<double>(g_mostWorkUs));
    g_later[0].longestUs = g_later[1].longestUs = 0u;
    g_workUs = g_mostWorkUs = 0u;
    g_workFrames = 0u;
    return line;
}

bool dumping()
{
    static const bool on = [] {
        const char *v = std::getenv("P3FES_TEXTURE_DUMP");
        return v && std::strcmp(v, "2d") == 0;
    }();
    return on;
}

void noteUse(const TextureData &texture, Use use, const std::string &owner)
{
    if (texture.compact())
        return noteUse(texture.expanded(), use, owner);
    // Only pictures of the game: address, generation and revision of its raster ("C36450.2.1"), no movie and no render target.
    const std::size_t dot = texture.name.find('.');
    if (dot == std::string::npos || texture.name.find('.', dot + 1u) == std::string::npos || texture.name.compare(0u, 3u, "rt.") == 0 ||
        texture.width == 0u || texture.height == 0u || texture.rgba.size() != static_cast<std::size_t>(texture.width) * texture.height * 4u)
        return;
    struct Known { std::uint64_t hash; };
    static std::unordered_map<std::string, Known> names;
    static std::unordered_map<std::uint64_t, unsigned> done; // which uses are in the list, bit 3: the picture is on the card
    const auto [name, fresh] = names.try_emplace(texture.name);
    if (fresh)
        name->second.hash = hash(texture.width, texture.height, texture.rgba.data());
    const std::uint64_t key = name->second.hash;
    unsigned &bits = done[key];
    const unsigned bit = 1u << static_cast<unsigned>(use);
    if ((bits & bit) != 0u)
        return;
    bits |= bit;
#if defined(_WIN32)
    static const bool folder = _mkdir(kDumpFolder) == 0 || errno == EEXIST;
#else
    static const bool folder = mkdir(kDumpFolder, 0777) == 0 || errno == EEXIST;
#endif
    char path[128];
    if (use == Use::Screen && (bits & 8u) == 0u)
    {
        bits |= 8u;
        std::snprintf(path, sizeof path, "%s/%016llX_%ux%u.rgba", kDumpFolder, static_cast<unsigned long long>(key), texture.width, texture.height);
        std::FILE *file = std::fopen(path, "rb");
        if (!file && (file = std::fopen(path, "wb")))
            std::fwrite(texture.rgba.data(), 1u, texture.rgba.size(), file);
        if (file)
            std::fclose(file);
        else
            std::fprintf(stderr, "[p3fes-hd] cannot write %s (folder %d)\n", path, folder ? 1 : 0);
    }
    std::snprintf(path, sizeof path, "%s/uses.txt", kDumpFolder);
    if (std::FILE *file = std::fopen(path, "ab"))
    {
        static const char *const kNames[] = {"2d", "world", "3d"};
        std::fprintf(file, "%s %016llX %ux%u %s %s\n", kNames[static_cast<unsigned>(use)], static_cast<unsigned long long>(key), texture.width, texture.height,
                     owner.empty() ? "-" : owner.c_str(), texture.name.c_str());
        std::fclose(file);
    }
}
}
