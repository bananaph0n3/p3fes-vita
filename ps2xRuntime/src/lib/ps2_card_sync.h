#pragma once

// Keeps the memory card of the game (one file in ux0:data) and its copy in the save data of the app equal, so that save managers and
// the Vita's own backups see the progress. The game only ever uses the card file, as before; the copy follows every save.
// Which one is right after both existed on their own is told by a small note beside the card (sums and times of the last moment when
// both were equal): the one that changed since then. No system calls here: tests/card_sync_test.cpp runs it on files in memory.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace ps2x_card_sync
{
constexpr uint32_t kCardBytes = 528u * 0x4000u; // 8 MB with the spare bytes of each page
constexpr uint32_t kPiece = 128u * 1024u;
constexpr uint32_t kPieces = (kCardBytes + kPiece - 1u) / kPiece;

enum class Side { Card, Copy };
enum class Result { Nothing, Pending, Equal, CardToCopy, CopyToCard, Failed };

struct Files
{
    std::function<bool(Side, uint32_t &size, std::string &time)> stat;                    // false: no such file
    std::function<bool(Side, uint32_t offset, uint8_t *data, uint32_t size)> read;
    std::function<bool(Side, uint32_t offset, const uint8_t *data, uint32_t size)> write; // makes the file when it is not there
    std::function<bool(Side)> keep;                                                       // puts what is there aside, before it is replaced
    std::function<std::string()> readNote;
    std::function<bool(const std::string &)> writeNote;
};

inline uint32_t sumOf(const uint8_t *data, size_t size)
{
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0u; i < 256u; ++i)
        {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1u ? 0xEDB88320u ^ (c >> 1u) : c >> 1u;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = ~0u;
    for (size_t i = 0u; i < size; ++i)
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8u);
    return ~c;
}

class Sync
{
public:
    explicit Sync(Files files) : m_files(std::move(files)) {}

    // At the start of the program, before the game reads the card. Pending: the card is right and the game can start; follow() then
    // brings the copy up to date, on another thread if it takes long.
    Result start()
    {
        std::string cardTime, copyTime;
        const bool card = whole(Side::Card, cardTime), copy = whole(Side::Copy, copyTime);
        if (!card && !copy)
            return Result::Nothing;
        const Note note = parse(m_files.readNote());
        if (!copy)
            return Result::Pending;
        if (!card)
            return bring(false);
        if (note.good && note.restoring) // the program ended while the card was being replaced
            return bring(false);
        if (note.good && !note.busy && note.cardTime == cardTime && note.copyTime == copyTime)
            return Result::Equal;
        Sums cardSums, copySums;
        if (!sums(Side::Card, cardSums) || !sums(Side::Copy, copySums))
            return Result::Failed;
        if (cardSums == copySums)
            return remember(cardSums, cardTime, copyTime) ? Result::Equal : Result::Failed;
        if (note.good && note.busy) // the program ended while the copy was being written
            return Result::Pending;
        const bool cardChanged = !note.good || cardSums != note.sums, copyChanged = !note.good || copySums != note.sums;
        // Both changed, or nobody knows: the newer one. Only the card: an older version of the port, or a card put there by hand.
        const bool takeCopy = cardChanged && copyChanged ? copyTime >= cardTime : copyChanged;
        if (takeCopy)
            return bring(true);
        m_keepCopy = true;
        return Result::Pending;
    }

    // The game has written to its card: marks the copy as out of date, before anything of it is changed.
    bool changed() { return m_files.writeNote("busy\n"); }

    // Brings the copy up to date with the card.
    Result follow()
    {
        if (m_keepCopy && !m_files.keep(Side::Copy))
            return Result::Failed;
        m_keepCopy = false;
        return transfer(Side::Card, Side::Copy);
    }

private:
    using Sums = std::array<uint32_t, kPieces>;
    struct Note
    {
        bool good = false, busy = false, restoring = false;
        std::string cardTime, copyTime;
        Sums sums{};
    };

    static uint32_t sizeOf(uint32_t piece) { return std::min(kPiece, kCardBytes - piece * kPiece); }

    bool whole(Side side, std::string &time) const
    {
        uint32_t size = 0u;
        return m_files.stat(side, size, time) && size >= kCardBytes;
    }

    bool sums(Side side, Sums &out)
    {
        for (uint32_t i = 0u; i < kPieces; ++i)
        {
            if (!m_files.read(side, i * kPiece, m_buffer.data(), sizeOf(i)))
                return false;
            out[i] = sumOf(m_buffer.data(), sizeOf(i));
        }
        return true;
    }

    Result bring(bool keep)
    {
        if (keep && !m_files.keep(Side::Card))
            return Result::Failed;
        return transfer(Side::Copy, Side::Card);
    }

    // Writes what differs, reads it back, and notes that both are equal.
    Result transfer(Side from, Side to)
    {
        std::string before, time;
        const bool there = whole(to, time);
        if (!whole(from, before))
            return Result::Failed;
        if (!(to == Side::Copy ? changed() : m_files.writeNote("restoring\n"))) // which one is right if the program ends in between
            return Result::Failed;
        Sums now{};
        for (uint32_t i = 0u; i < kPieces; ++i)
        {
            const uint32_t size = sizeOf(i);
            if (!m_files.read(from, i * kPiece, m_buffer.data(), size))
                return Result::Failed;
            now[i] = sumOf(m_buffer.data(), size);
            if (there)
            {
                if (!m_files.read(to, i * kPiece, m_second.data(), size))
                    return Result::Failed;
                if (std::equal(m_buffer.begin(), m_buffer.begin() + size, m_second.begin()))
                    continue;
            }
            if (!m_files.write(to, i * kPiece, m_buffer.data(), size) || !m_files.read(to, i * kPiece, m_second.data(), size) ||
                !std::equal(m_buffer.begin(), m_buffer.begin() + size, m_second.begin()))
                return Result::Failed;
        }
        // The time from before the reading: when the game has saved again meanwhile the note does not fit, and it is not taken for equal.
        if (!whole(to, time) || !(to == Side::Copy ? remember(now, before, time) : remember(now, time, before)))
            return Result::Failed;
        return to == Side::Copy ? Result::CardToCopy : Result::CopyToCard;
    }

    bool remember(const Sums &now, const std::string &cardTime, const std::string &copyTime)
    {
        std::string text = "equal 1\n" + cardTime + "\n" + copyTime + "\n";
        char word[12];
        for (const uint32_t sum : now)
        {
            std::snprintf(word, sizeof(word), "%08X\n", static_cast<unsigned>(sum));
            text += word;
        }
        return m_files.writeNote(text + "end\n");
    }

    static Note parse(const std::string &text)
    {
        Note note;
        std::vector<std::string> lines;
        for (size_t at = 0u; at < text.size();)
        {
            const size_t end = std::min(text.find('\n', at), text.size());
            lines.push_back(text.substr(at, end - at));
            at = end + 1u;
        }
        if (lines.size() == 1u && lines[0] == "busy")
            note.good = note.busy = true;
        if (lines.size() == 1u && lines[0] == "restoring")
            note.good = note.restoring = true;
        if (lines.size() != kPieces + 4u || lines[0] != "equal 1" || lines.back() != "end")
            return note;
        note.cardTime = lines[1];
        note.copyTime = lines[2];
        for (uint32_t i = 0u; i < kPieces; ++i)
            note.sums[i] = static_cast<uint32_t>(std::stoul("0" + lines[3u + i], nullptr, 16));
        note.good = true;
        return note;
    }

    Files m_files;
    bool m_keepCopy = false;
    std::vector<uint8_t> m_buffer = std::vector<uint8_t>(kPiece), m_second = std::vector<uint8_t>(kPiece);
};
}
