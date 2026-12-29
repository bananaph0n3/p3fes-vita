#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// The films as this port plays them: the picture from the file with the HD cutscenes if the player has it, otherwise from his disc,
// and the sound (and the subtitles, if a translation has them) always from his disc. The installer (ps2_vita_install.h) puts
// them into ux0:data/p3fes/films: NAME.adx the sound, NAME.m1v the picture, NAME.STR the subtitles.
namespace p3fes_disc_films
{
    // The file with the HD cutscenes: "P3FC", version 1, count, 0, then the entries, then the films (.mp4 without sound).
    struct PackEntry
    {
        char name[24];
        uint64_t offset, size;
        uint32_t frames, width, height; // of the disc's film
        uint32_t samples;               // of its sound, 48000 a second
        uint32_t spare[2];
    };
    static_assert(sizeof(PackEntry) == 64u);

    struct Pack
    {
        std::string path;
        std::vector<PackEntry> entries;
        const PackEntry *find(const std::string &name) const;
    };
    // Any *.pak in ux0:data/p3fes that begins with "P3FC" (browsers and players rename files).
    const Pack &pack();
    const PackEntry *matchingPicture(const std::string &name, const std::string &sound);
    // The same for other kinds of files: the first *.pak whose four first letters are `mark`, or "".
    std::string packPath(const char *folder, const char *mark);

    struct Subtitle
    {
        uint32_t from, to; // pictures of the film
        uint32_t x, y, width, height;
        uint32_t at; // in `data`: strips of 16 pixels, two pixels a byte, the left one in the low half
    };
    struct Subtitles
    {
        std::vector<uint8_t> data; // begins with 16 colours, R G B and coverage up to 0x80
        std::vector<Subtitle> lines;
    };
    // Subtitles are no part of the original game. The Spanish undub draws them into the film with functions and a table of its own;
    // the table is read here. Empty for discs without.
    Subtitles subtitlesOf(const uint8_t *rdram, uint32_t movie, const std::string &name);
    // Straight (not premultiplied) R, G, B, A.
    std::vector<uint8_t> pixels(const Subtitles &subtitles, const Subtitle &line);

    std::string soundPath(const std::string &name);   // "" when there is none
    std::string picturePath(const std::string &name); // the disc's own film, the same
}
