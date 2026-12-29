// The memory card and its copy in the save data (ps2_card_sync.h), on files in memory, with the power going out at every single write.
#include "../src/lib/ps2_card_sync.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>

using namespace ps2x_card_sync;

struct World
{
    struct File { std::vector<uint8_t> data; int time = 0; };
    std::optional<File> file[2], kept[2];
    std::string note;
    int clock = 100, writesLeft = -1; // -1: the power stays on
    struct Dead {};

    void step()
    {
        if (writesLeft == 0)
            throw Dead{};
        if (writesLeft > 0)
            --writesLeft;
        ++clock;
    }
    Files files()
    {
        Files f;
        f.stat = [this](Side s, uint32_t &size, std::string &time) {
            const auto &at = file[static_cast<int>(s)];
            if (!at)
                return false;
            size = static_cast<uint32_t>(at->data.size());
            char text[20];
            std::snprintf(text, sizeof(text), "%012d", at->time);
            time = text;
            return true;
        };
        f.read = [this](Side s, uint32_t offset, uint8_t *data, uint32_t size) {
            const auto &at = file[static_cast<int>(s)];
            if (!at || offset + size > at->data.size())
                return false;
            std::memcpy(data, at->data.data() + offset, size);
            return true;
        };
        f.write = [this](Side s, uint32_t offset, const uint8_t *data, uint32_t size) {
            step();
            auto &at = file[static_cast<int>(s)];
            if (!at)
                at.emplace();
            if (at->data.size() < offset + size)
                at->data.resize(offset + size);
            std::memcpy(at->data.data() + offset, data, size);
            at->time = clock;
            return true;
        };
        f.keep = [this](Side s) { step(); kept[static_cast<int>(s)] = file[static_cast<int>(s)]; return true; };
        f.readNote = [this] { return note; };
        f.writeNote = [this](const std::string &text) { step(); note = text; return true; };
        return f;
    }
    void card(int side, uint8_t seed)
    {
        file[side].emplace();
        file[side]->data.resize(kCardBytes);
        for (size_t i = 0u; i < kCardBytes; i += 97u)
            file[side]->data[i] = static_cast<uint8_t>(seed * 31u + i / 97u);
        file[side]->time = ++clock;
    }
    bool equal() const { return file[0] && file[1] && file[0]->data == file[1]->data; }
};

static Result begin(World &w)
{
    Sync s(w.files());
    const Result result = s.start();
    return result == Result::Pending ? s.follow() : result;
}

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++g_failed; } } while (0)

int main()
{
    { // no save at all
        World w; Sync s(w.files());
        CHECK(s.start() == Result::Nothing && !w.file[0] && !w.file[1]);
    }
    World synced;
    { // the update: progress from before goes into the save data, the card stays as it was
        World w; w.card(0, 1); const auto before = w.file[0]->data;
        CHECK(begin(w) == Result::CardToCopy && w.equal() && w.file[0]->data == before);
        CHECK(begin(w) == Result::Equal);
        synced = w;
    }
    { // the game saves
        World w = synced; Sync s(w.files()); s.start();
        w.file[0]->data[5000000] ^= 9u; w.file[0]->time = ++w.clock;
        const int clock = w.clock;
        CHECK(s.changed() && s.follow() == Result::CardToCopy && w.equal() && w.clock - clock <= 4);
        CHECK(begin(w) == Result::Equal);
    }
    { // a save manager puts an older save back
        World w = synced; const auto now = w.file[0]->data; w.card(1, 2); const auto old = w.file[1]->data;
        CHECK(begin(w) == Result::CopyToCard && w.equal() && w.file[0]->data == old && w.kept[0]->data == now);
        CHECK(begin(w) == Result::Equal);
    }
    { // the same with a file time from long ago
        World w = synced; w.card(1, 2); w.file[1]->time = 3; const auto old = w.file[1]->data;
        CHECK(begin(w) == Result::CopyToCard && w.file[0]->data == old);
    }
    { // an older version of the port was played in between, or a card was put there by hand
        World w = synced; const auto old = w.file[1]->data; w.card(0, 3); const auto now = w.file[0]->data;
        CHECK(begin(w) == Result::CardToCopy && w.equal() && w.file[1]->data == now && w.kept[1]->data == old);
    }
    { // the app was deleted and with it the save data; and the other way round
        World w = synced; w.file[1].reset();
        CHECK(begin(w) == Result::CardToCopy && w.equal());
        w.file[0].reset(); w.note.clear();
        CHECK(begin(w) == Result::CopyToCard && w.equal());
    }
    { // other times, same content (summer time, a copied folder)
        World w = synced; w.file[0]->time += 3600; w.file[1]->time += 3600;
        CHECK(begin(w) == Result::Equal && w.equal() && !w.kept[0] && !w.kept[1]);
    }
    { // a short file is no card
        World w = synced; const auto good = w.file[0]->data; w.file[1]->data.resize(1000u); w.file[1]->time = ++w.clock;
        CHECK(begin(w) == Result::CardToCopy && w.file[0]->data == good && w.equal());
    }
    { // a note that was cut off
        World w = synced; w.note.resize(w.note.size() / 2u);
        CHECK(begin(w) == Result::Equal);
        w.note = "nonsense"; w.card(0, 4); const auto now = w.file[0]->data;
        CHECK(begin(w) == Result::CardToCopy && w.file[1]->data == now);
    }
    { // the game saves again while the copy is being written, and the program ends before the next copy
        World w = synced; w.file[0]->data[100] ^= 1u; w.file[0]->time = ++w.clock;
        Files f = w.files();
        const auto read = f.read;
        bool done = false;
        f.read = [&, read](Side side, uint32_t offset, uint8_t *data, uint32_t size) {
            if (side == Side::Card && offset > 4000000u && !done)
                done = true, w.file[0]->data[200] ^= 1u, w.file[0]->time = ++w.clock;
            return read(side, offset, data, size);
        };
        Sync(f).follow();
        const auto now = w.file[0]->data;
        CHECK(!w.equal());
        CHECK(begin(w) == Result::CardToCopy && w.equal() && w.file[1]->data == now);
    }
    // The power goes out at every write: the next start ends with the right progress on both sides.
    int cuts = 0;
    for (int kind = 0; kind < 4; ++kind)
        for (int left = 0;; ++left)
        {
            World w = synced;
            if (kind == 0) { w.file[1].reset(); w.note.clear(); }                  // the update
            if (kind == 1) { w.file[0]->data[400000] ^= 7u; w.file[0]->data[7000000] ^= 7u; w.file[0]->time = ++w.clock; } // a save
            if (kind == 2) w.card(1, 2);                                           // a restore
            if (kind == 3) w.file[0].reset();                                      // the data folder is gone
            const auto right = w.file[kind >= 2]->data;
            w.writesLeft = left;
            bool died = false;
            try
            {
                Sync s(w.files());
                if (kind == 1) s.follow(); else if (s.start() == Result::Pending) s.follow();
            }
            catch (World::Dead) { died = true; }
            w.writesLeft = -1;
            const Result after = begin(w);
            if (after == Result::Failed || !w.equal() || w.file[0]->data != right)
            {
                std::printf("kind %d, power out after %d writes: result %d, equal %d\n", kind, left, static_cast<int>(after), w.equal());
                ++g_failed;
            }
            if (!died)
                break;
            ++cuts;
        }
    std::printf(g_failed ? "card_sync_test: %d FAILED\n" : "card_sync_test: OK (%d)\n", g_failed ? g_failed : cuts);
    return g_failed != 0;
}
