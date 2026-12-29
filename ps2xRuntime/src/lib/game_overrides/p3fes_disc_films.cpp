#include "p3fes_disc_films.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#if defined(PLATFORM_VITA)
#include <dirent.h>
#else
#include <filesystem>
#endif

namespace p3fes_disc_films
{
namespace
{
#if defined(PLATFORM_VITA)
constexpr const char *kFolder = "ux0:data/p3fes/";
#else
constexpr const char *kFolder = "./";
#endif
constexpr uint32_t kRam = 0x01FFFFFFu;

uint32_t word(const uint8_t *rdram, uint32_t at)
{
    uint32_t v;
    std::memcpy(&v, rdram + (at & kRam & ~3u), 4u);
    return v;
}
uint32_t half(const uint8_t *rdram, uint32_t at) { return rdram[at & kRam] | rdram[(at + 1u) & kRam] << 8; }
bool isCall(uint32_t code) { return code >> 26 == 3u; }
uint32_t callTarget(uint32_t code) { return (code & 0x3FFFFFFu) << 2; }

bool exists(const std::string &path)
{
    if (std::FILE *file = std::fopen(path.c_str(), "rb"))
    {
        std::fclose(file);
        return true;
    }
    return false;
}
}

std::string packPath(const char *folder, const char *mark)
{
    std::vector<std::string> names;
#if defined(PLATFORM_VITA)
    if (DIR *dir = opendir(folder))
    {
        while (const dirent *entry = readdir(dir))
            names.emplace_back(entry->d_name);
        closedir(dir);
    }
#else
    std::error_code error;
    for (auto dir = std::filesystem::directory_iterator(folder, error);
         !error && dir != std::filesystem::directory_iterator(); dir.increment(error))
        names.push_back(dir->path().filename().string());
#endif
    std::sort(names.begin(), names.end());
    for (const std::string &name : names)
    {
        if (name.size() <= 4u)
            continue;
        std::string extension = name.substr(name.size() - 4u);
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension != ".pak")
            continue;
        const std::string path = std::string(folder) + name;
        char head[4] = {};
        if (std::FILE *file = std::fopen(path.c_str(), "rb"))
        {
            const bool good = std::fread(head, 1u, 4u, file) == 4u && std::memcmp(head, mark, 4u) == 0;
            std::fclose(file);
            if (good)
                return path;
        }
    }
    return "";
}

const PackEntry *Pack::find(const std::string &name) const
{
    for (const PackEntry &entry : entries)
        if (name == entry.name)
            return &entry;
    return nullptr;
}

const Pack &pack()
{
    static const Pack found = []
    {
        Pack p;
        p.path = packPath(kFolder, "P3FC");
        if (p.path.empty())
            return p;
        std::FILE *file = std::fopen(p.path.c_str(), "rb");
        uint32_t head[4] = {};
        bool good = file && std::fread(head, 4u, 4u, file) == 4u && head[1] == 1u && head[2] <= 256u;
        if (good)
        {
            p.entries.resize(head[2]);
            good = std::fread(p.entries.data(), sizeof(PackEntry), p.entries.size(), file) == p.entries.size();
        }
        if (file)
            std::fclose(file);
        if (!good)
            p.entries.clear();
        for (PackEntry &entry : p.entries)
            entry.name[sizeof entry.name - 1u] = '\0';
        std::fprintf(stderr, "[p3fes-films] %s: %u HD cutscenes\n", p.path.c_str(), static_cast<unsigned>(p.entries.size()));
        return p;
    }();
    return found;
}

const PackEntry *matchingPicture(const std::string &name, const std::string &sound)
{
    const PackEntry *entry = pack().find(name);
    if (!entry || sound.empty())
        return nullptr;
    uint8_t head[16] = {};
    std::FILE *file = std::fopen(sound.c_str(), "rb");
    if (!file)
        return nullptr;
    const bool read = std::fread(head, 1u, sizeof head, file) == sizeof head;
    std::fclose(file);
    if (!read)
        return nullptr;
    const uint32_t samples = uint32_t(head[12]) << 24 | uint32_t(head[13]) << 16 | uint32_t(head[14]) << 8 | head[15];
    const uint32_t difference = std::max(samples, entry->samples) - std::min(samples, entry->samples);
    return samples && entry->samples && difference <= 48000u / 4u ? entry : nullptr;
}

Subtitles subtitlesOf(const uint8_t *rdram, uint32_t movie, const std::string &name)
{
    // H_SfdPlay_UpdateTask calls the added function when a film begins (0x10ACC4). That one first looks the film up in the table:
    // pairs of (film, number), 0 at the end, 8 bytes behind the table's address, which its first two instructions load.
    Subtitles found;
    const uint32_t begin = word(rdram, 0x10ACC4u);
    if (!isCall(begin))
        return found;
    const uint32_t look = word(rdram, callTarget(begin) + 8u);
    if (!isCall(look))
        return found;
    const uint32_t high = word(rdram, callTarget(look)), low = word(rdram, callTarget(look) + 4u);
    if (high >> 16 != 0x3C0Fu || low >> 16 != 0x25EFu)
        return found;
    const uint32_t table = (high << 16) + static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(low)));
    uint32_t film = 0u;
    for (uint32_t at = table + 8u, n = 0u; n < 256u && word(rdram, at) != 0u; at += 8u, ++n)
        if (word(rdram, at + 4u) == movie)
            film = word(rdram, at);
    if (film == 0u)
        return found;
    if (std::FILE *file = std::fopen((std::string(kFolder) + "films/" + name + ".STR").c_str(), "rb"))
    {
        std::fseek(file, 0, SEEK_END);
        const long size = std::ftell(file);
        std::fseek(file, 0, SEEK_SET);
        if (size > 64 && size < 4 * 1024 * 1024)
        {
            found.data.resize(static_cast<size_t>(size));
            if (std::fread(found.data.data(), 1u, found.data.size(), file) != found.data.size())
                found.data.clear();
        }
        std::fclose(file);
    }
    if (found.data.empty())
        return found;
    // The film: +4 its lines, +8 how many, +0xA bytes in a strip. The PS2 builds a film's picture from strips 16 pixels wide and as high as
    // the picture, one behind the other, and the subtitles are cut the same way. A line: +0 where its pixels begin, +4 how many
    // bytes, +8 the bytes it covers in each strip of the picture, +0xC its place there, +0x10 the first and +0x12 the last picture
    // (counted from 1).
    constexpr uint32_t kRow = 16u * 4u;
    const uint32_t lines = word(rdram, film + 4u), count = half(rdram, film + 8u), strip = half(rdram, film + 0xAu);
    if (strip < kRow || strip % kRow != 0u || count > 512u)
        return found;
    for (uint32_t i = 0u; i < count; ++i)
    {
        const uint32_t line = lines + i * 0x18u, covered = word(rdram, line + 8u), size = word(rdram, line + 4u), place = word(rdram, line + 0xCu);
        if (covered < kRow || covered % kRow != 0u || covered > strip)
            continue;
        const uint32_t strips = size / (covered / 8u);
        const Subtitle s{half(rdram, line + 0x10u), half(rdram, line + 0x12u), place / strip * 16u, place % strip / kRow, strips * 16u, covered / kRow, word(rdram, line)};
        if (strips == 0u || strips > 64u || static_cast<uint64_t>(s.at) + size > found.data.size())
            continue;
        found.lines.push_back(s);
    }
    return found;
}

std::vector<uint8_t> pixels(const Subtitles &subtitles, const Subtitle &line)
{
    std::vector<uint8_t> out(static_cast<size_t>(line.width) * line.height * 4u);
    uint32_t i = 0u;
    for (uint32_t strip = 0u; strip < line.width; strip += 16u)
        for (uint32_t y = 0u; y < line.height; ++y)
            for (uint32_t x = 0u; x < 16u; ++x, ++i)
            {
                const uint32_t both = subtitles.data[line.at + i / 2u], colour = (i & 1u ? both >> 4 : both) & 15u;
                const uint8_t *const from = subtitles.data.data() + colour * 4u;
                uint8_t *const to = out.data() + (static_cast<size_t>(y) * line.width + strip + x) * 4u;
                to[0] = from[0], to[1] = from[1], to[2] = from[2];
                to[3] = static_cast<uint8_t>(std::min(255u, from[3] * 255u / 128u));
            }
    return out;
}

std::string soundPath(const std::string &name)
{
    const std::string path = std::string(kFolder) + "films/" + name + ".adx";
    return exists(path) ? path : "";
}

std::string picturePath(const std::string &name)
{
    const std::string path = std::string(kFolder) + "films/" + name + ".m1v";
    return exists(path) ? path : "";
}
}
