#include "p3fes_test_menu.h"

#include "../../../../p3fes/native_renderer/overlay.h"
#include "ps2_host_backend.h"
#include "runtime/ps2_pad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <mutex>
#include <vector>

namespace p3fes_test_menu
{
    namespace
    {
        constexpr uint16_t kLeft = 0x0080u, kDown = 0x0040u, kRight = 0x0020u, kUp = 0x0010u, kSelect = 0x0001u;
        constexpr uint16_t kCross = 0x4000u, kCircle = 0x2000u, kR1 = 0x0800u, kL1 = 0x0400u;
        constexpr uint16_t kOpen = kL1 | kR1 | kSelect;

        // Numbers the user sets with LEFT and RIGHT (L1 and R1: ten at a time). `$A` in a request is the first one.
        enum Value { Fight, Floor, Major, Minor, Member1, Member2, Member3, Persona, Time, ValueCount };
        int g_values[ValueCount] = {416, 2, 1, 1, 2, 5, 7, 62, 6};

        const char *const kMembers[] = {"nobody", nullptr, "Yukari", "Aigis", "Mitsuru", "Junpei", nullptr, "Akihiko", "Ken", "Shinjiro", "Koromaru"};

        enum class Kind : uint8_t
        {
            Page,   // opens page `number`
            Send,   // sends `text`, the menu stays open
            Move,   // changes the place, the menu closes. Leaves a fight at once
            Battle, // starts a fight, the menu closes. Goes through the lounge when a fight is on
            Set,    // value `number`, `low` to `high`, with names if there are any
            Pick,   // an entry of list `number`. LEFT and RIGHT one entry, L1 and R1 the next group (first number, tens)
            Switch, // sends `text` followed by 1 or 0 (or by `high`), shows the state
        };

        struct Item
        {
            Kind kind;
            const char *label;
            const char *text = "";
            int number = 0;
            int low = 0, high = 1;
            const char *const *names = nullptr;
            bool GameState::*state = nullptr;
        };

        struct Page
        {
            const char *title;
            std::vector<Item> items;
        };

        enum PageId { Main, Fights, Tartarus, Party, Places, Scenes, Tools };

        // `|` splits a request: what follows waits for the next place if a fight is on.
        const Page kPages[] = {
            {"Test menu",
             {{Kind::Send, "Test setup: HP, SP, personas, party, endless enemies", "hp 999\nsp 999\nfoehp 1|persona 62,104,111\nwear 111\nparty 2,5,7"},
              {Kind::Page, "Fights and bosses", "", Fights},
              {Kind::Page, "Tartarus", "", Tartarus},
              {Kind::Page, "Party and personas", "", Party},
              {Kind::Page, "Places and time", "", Places},
              {Kind::Page, "Story scenes", "", Scenes},
              {Kind::Switch, "Keep HP full", "hp ", 0, 0, 999, nullptr, &GameState::hp},
              {Kind::Switch, "Keep SP full", "sp ", 0, 0, 999, nullptr, &GameState::sp},
              {Kind::Switch, "Enemies lose no HP", "foehp ", 0, 0, 1, nullptr, &GameState::foeHp},
              {Kind::Move, "Leave to the lounge (also from a black screen)", "field 7,2"},
              {Kind::Switch, "Measuring (off: real speed)", "measure ", 0, 0, 1, nullptr, &GameState::measure},
              {Kind::Switch, "Show frames per second", "fps ", 0, 0, 1, nullptr, &GameState::fps},
              {Kind::Move, "Compare the speedups by itself (2.5 min, stand still)", "compare"},
              {Kind::Page, "Tools", "", Tools}}},
            {"Fights and bosses",
             {{Kind::Battle, "Priestess", "battle 416"},
              {Kind::Battle, "Empress and Emperor", "battle 417"},
              {Kind::Battle, "Hierophant", "battle 418"},
              {Kind::Battle, "Lovers", "battle 419"},
              {Kind::Battle, "Chariot and Justice", "battle 420"},
              {Kind::Battle, "Hermit", "battle 421"},
              {Kind::Battle, "Fortune and Strength", "battle 422"},
              {Kind::Battle, "Hanged Man", "battle 424"},
              {Kind::Battle, "Nyx Avatar", "battle 428"},
              {Kind::Battle, "Elizabeth", "battle 430"},
              {Kind::Set, "Fight number", "", Fight, 1, 999},
              {Kind::Battle, "Start this fight number", "battle $A"},
              {Kind::Battle, "Start the last fight again", ""},
              {Kind::Move, "Leave to the lounge", "field 7,2"}}},
            {"Tartarus",
             {{Kind::Move, "Entrance", "tartarus 1"},
              {Kind::Move, "Thebel (floor 2)", "tartarus 2"},
              {Kind::Move, "Arqa (floor 18)", "tartarus 18"},
              {Kind::Move, "Yabbashah (floor 65)", "tartarus 65"},
              {Kind::Move, "Tziah (floor 115)", "tartarus 115"},
              {Kind::Move, "Harabah (floor 165)", "tartarus 165"},
              {Kind::Move, "Adamah (floor 215)", "tartarus 215"},
              {Kind::Move, "Monad (floor 290)", "tartarus 290"},
              {Kind::Set, "Floor", "", Floor, 1, 399},
              {Kind::Move, "Go to this floor", "tartarus $B"},
              {Kind::Move, "Leave to the lounge", "field 7,2"}}},
            {"Party and personas",
             {{Kind::Set, "Member 1", "", Member1, 0, 10, kMembers},
              {Kind::Set, "Member 2", "", Member2, 0, 10, kMembers},
              {Kind::Set, "Member 3", "", Member3, 0, 10, kMembers},
              {Kind::Send, "Use this party", "party $E,$F,$G"},
              {Kind::Send, "Nobody", "party 0,0,0"},
              {Kind::Send, "Get three strong personas", "persona 62,104,111"},
              {Kind::Send, "Wear persona 62 (level 84)", "wear 62"},
              {Kind::Send, "Wear persona 104 (level 81)", "wear 104"},
              {Kind::Send, "Wear persona 111 (level 86)", "wear 111"},
              {Kind::Set, "Persona number", "", Persona, 1, 255},
              {Kind::Send, "Get this persona", "persona $H"},
              {Kind::Send, "Wear this persona", "wear $H"}}},
            {"Places and time",
             {{Kind::Move, "Dorm lounge", "field 7,2"},
              {Kind::Pick, "Place", "", PlaceList},
              {Kind::Move, "Go to this place", "field $P"},
              {Kind::Move, "Go to the place after it", "field $>P"},
              {Kind::Set, "Time of day", "", Time, 0, 9},
              {Kind::Move, "Lounge at this time", "time $I\nfield 7,2"},
              {Kind::Set, "Place, first number", "", Major, 1, 255},
              {Kind::Set, "Place, second number", "", Minor, 0, 99},
              {Kind::Move, "Go there (a wrong number can freeze the game)", "field $C,$D"}}},
            {"Story scenes",
             {{Kind::Pick, "Scene", "", SceneList},
              {Kind::Move, "Play this scene", "scene $S"},
              {Kind::Move, "Play the scene after it", "scene $>S"},
              {Kind::Move, "Leave to the lounge", "field 7,2"}}},
            {"Tools",
             {{Kind::Send, "Mark this moment in the log", "mark"},
              {Kind::Switch, "New drawing of characters", "skin ", 0, 0, 1, nullptr, &GameState::skin},
              {Kind::Switch, "Newest speedups (off if something is wrong)", "new ", 0, 0, 1, nullptr, &GameState::speedups},
              {Kind::Switch, "HD pictures (2-D art)", "hd ", 0, 0, 1, nullptr, &GameState::hd},
              {Kind::Switch, "Even pictures (each shown equally long)", "pace ", 0, 0, 1, nullptr, &GameState::pace},
              {Kind::Send, "Smooth edges 2x (from the next start on)", "smooth 2"},
              {Kind::Send, "Smooth edges 4x (from the next start on)", "smooth 4"},
              {Kind::Send, "Smooth edges off (from the next start on)", "smooth 0"},
              {Kind::Send, "Log the next 10 pictures", "frames 10"},
              {Kind::Send, "Story bot: start or go on (save your game first)", "session 1"},
              {Kind::Send, "The Answer bot (back up your memory card first)", "session 3"},
              {Kind::Send, "Bot: full moons and other special places (save first)", "session 2"},
              {Kind::Send, "Story bot: stop, back to your own game", "session 0"}}},
        };

        struct Spot { int page, cursor; };

        std::mutex g_mutex; // everything below: pad reads and updates come from the game thread, drawing from the other
        bool g_enabled = false;
        std::atomic<int> g_allowed{-1}; // -1: not read yet
#ifdef PLATFORM_VITA
        constexpr const char *kAllowedFile = "ux0:data/p3fes/test-menu.txt";
#else
        constexpr const char *kAllowedFile = "test-menu.txt";
#endif
        bool g_open = false;
        bool g_release = false; // buttons stay away from the game until all of them are up
        uint16_t g_before = 0u;
        uint64_t g_repeatAt = 0u;
        std::vector<Spot> g_path{{Main, 0}};
        std::deque<std::string> g_queue;
        std::string g_lastFight = "battle 416";
        std::string g_status;
        GameState g_state;
        int g_steady = 0;
        std::atomic<bool> g_showFps{false};
        std::string g_notice;

        void setVisible(bool on)
        {
            p3fes::native_renderer::g_overlay.store(on || !g_notice.empty() || g_showFps.load(std::memory_order_relaxed) ? &draw : nullptr, std::memory_order_release);
        }

        struct Entry { std::string id, name, time; };
        std::vector<Entry> g_lists[ListCount];
        int g_picked[ListCount] = {};

        int group(const Entry &entry) { return std::atoi(entry.id.c_str()) / 10; }

        void pick(int list, int by, bool groups)
        {
            const std::vector<Entry> &entries = g_lists[list];
            const int count = static_cast<int>(entries.size());
            if (count == 0)
                return;
            int &at = g_picked[list];
            const int from = group(entries[at]);
            do
                at = (at + by + count) % count;
            while (groups && group(entries[at]) == from && at != 0);
            while (groups && at > 0 && group(entries[at - 1]) == group(entries[at]))
                --at; // the first one of its group
        }

        std::string filled(const char *text)
        {
            std::string out;
            for (const char *p = text; *p; ++p)
                if (const bool after = p[0] == '$' && p[1] == '>'; *p == '$' && (p[1 + after] == 'S' || p[1 + after] == 'P'))
                {
                    p += 1 + after;
                    const int list = *p == 'S' ? SceneList : PlaceList;
                    if (after)
                        pick(list, 1, false);
                    out += g_lists[list].empty() ? "0,0" : g_lists[list][g_picked[list]].id;
                }
                else
                if (*p == '$' && p[1] >= 'A' && p[1] < 'A' + ValueCount)
                    out += std::to_string(g_values[*++p - 'A']);
                else
                    out += *p;
            return out;
        }

        void queue(const std::string &text)
        {
            for (size_t from = 0u; from <= text.size();)
            {
                const size_t to = std::min(text.find('|', from), text.size());
                g_queue.push_back(text.substr(from, to - from) + "\n");
                from = to + 1u;
            }
        }

        void close()
        {
            g_open = false;
            g_release = true;
            setVisible(false);
        }

        void change(const Item &item, int by)
        {
            int &value = g_values[item.number];
            do
            {
                value += by;
                if (value > item.high)
                    value = by == 1 ? item.low : item.high;
                if (value < item.low)
                    value = by == -1 ? item.high : item.low;
            } while (item.names && !item.names[value]);
        }

        void choose(const Item &item)
        {
            g_status = item.label;
            switch (item.kind)
            {
            case Kind::Page:
                g_status.clear();
                g_path.push_back({item.number, 0});
                break;
            case Kind::Send:
                queue(filled(item.text));
                break;
            case Kind::Switch:
                queue(item.text + std::to_string(g_state.*item.state ? 0 : item.high));
                break;
            case Kind::Move:
                g_queue.clear();
            {
                std::string text = filled(item.text);
                if (const auto &scenes = g_lists[SceneList]; text.compare(0u, 6u, "scene ") == 0 && !scenes.empty())
                    if (const std::string &time = scenes[g_picked[SceneList]].time; time.size() == 1u && time[0] >= '0' && time[0] <= '9')
                        text = "time " + time + "\n" + text; // when the game's own calendar plays it
                queue((g_state.scene ? "" : "now\n") + text);
                close();
            }
                break;
            case Kind::Battle:
                if (*item.text)
                    g_lastFight = filled(item.text);
                g_queue.clear();
                if (!g_state.scene)
                    queue("now\nfield 7,2");
                queue(g_lastFight);
                close();
                break;
            case Kind::Set:
            case Kind::Pick:
                g_status.clear();
                break;
            }
        }

        bool filter(uint16_t pressed)
        {
            using namespace std::chrono;
            return input(pressed, static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count()));
        }

        std::string line(const Item &item)
        {
            std::string text = item.label;
            if (item.kind == Kind::Page)
                text += "  >";
            else if (item.kind == Kind::Switch)
                text += g_state.*item.state ? ": ON" : ": off";
            else if (item.kind == Kind::Pick)
            {
                const std::vector<Entry> &entries = g_lists[item.number];
                text += entries.empty() ? ": the list is not on the memory card" : ": < " + entries[g_picked[item.number]].id + "  " + entries[g_picked[item.number]].name.substr(0u, 38u) + " >";
            }
            else if (item.kind == Kind::Set)
                text += ":  < " + (item.names ? std::string(item.names[g_values[item.number]]) : std::to_string(g_values[item.number])) + " >";
            return text;
        }
    }

    void setList(List list, const std::string &lines)
    {
        std::vector<Entry> entries;
        for (size_t from = 0u; from < lines.size();)
        {
            const size_t end = std::min(lines.find('\n', from), lines.size());
            const std::string row = lines.substr(from, end - from);
            from = end + 1u;
            const size_t first = row.find('\t'), second = first == std::string::npos ? first : row.find('\t', first + 1u);
            int major = 0, minor = 0, used = 0;
            if (second != std::string::npos && std::sscanf(row.c_str(), "%d,%d%n", &major, &minor, &used) == 2 && static_cast<size_t>(used) == first)
                entries.push_back({row.substr(0u, first), row.substr(second + 1u, row.find('\r') - second - 1u), row.substr(first + 1u, second - first - 1u)});
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        g_lists[list] = std::move(entries);
        g_picked[list] = 0;
    }

    void readLists(const std::string &folder)
    {
        for (const List list : {SceneList, PlaceList})
            if (FILE *file = std::fopen((folder + (list == SceneList ? "scenes.txt" : "places.txt")).c_str(), "rb"))
            {
                std::string text;
                char part[4096];
                for (size_t size; (size = std::fread(part, 1u, sizeof part, file)) != 0u;)
                    text.append(part, size);
                std::fclose(file);
                setList(list, text);
            }
    }

    bool allowed()
    {
        int now = g_allowed.load(std::memory_order_relaxed);
        if (now < 0)
        {
            now = 0;
            if (const char *option = std::getenv("P3FES_TEST_MENU"))
                now = *option == '1';
            else if (FILE *file = std::fopen(kAllowedFile, "r"))
            {
                now = std::fscanf(file, "%d", &now) == 1 && now == 1;
                std::fclose(file);
            }
            g_allowed.store(now, std::memory_order_relaxed);
        }
        return now != 0;
    }

    void allow(bool on)
    {
        g_allowed.store(on ? 1 : 0, std::memory_order_relaxed);
        if (FILE *file = std::fopen(kAllowedFile, "w"))
        {
            std::fprintf(file, "%d\n", on ? 1 : 0);
            std::fclose(file);
        }
        std::fprintf(stderr, "[p3fes-config] test menu %s\n", on ? "allowed" : "not allowed");
    }

    void enable()
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_enabled = true;
        g_ps2PadFilter.store(&filter, std::memory_order_release);
    }

    bool input(uint16_t pressed, uint64_t nowMs)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const uint16_t fresh = pressed & static_cast<uint16_t>(~g_before);
        const bool combo = (pressed & kOpen) == kOpen && (g_before & kOpen) != kOpen;
        g_before = pressed;
        if (!g_open && !allowed())
            return false;
        if (!g_open)
        {
            if (combo && !g_release)
            {
                g_open = true;
                g_status.clear();
                setVisible(true);
                return true;
            }
            g_release = g_release && pressed != 0u;
            return g_release;
        }
        if (combo)
        {
            close();
            return true;
        }
        // While L1, R1 and SELECT are still held from opening the menu, they do nothing.
        if (pressed & kSelect)
            return true;
        constexpr uint16_t kRepeat = kUp | kDown | kLeft | kRight | kL1 | kR1;
        uint16_t act = fresh;
        if (fresh & kRepeat)
            g_repeatAt = nowMs + 350u;
        else if ((pressed & kRepeat) && nowMs >= g_repeatAt)
        {
            act |= pressed & kRepeat;
            g_repeatAt = nowMs + 80u;
        }
        Spot &spot = g_path.back();
        const std::vector<Item> &items = kPages[spot.page].items;
        const int count = static_cast<int>(items.size());
        if (act & kUp)
            spot.cursor = (spot.cursor + count - 1) % count;
        if (act & kDown)
            spot.cursor = (spot.cursor + 1) % count;
        const Item &item = items[spot.cursor];
        if (item.kind == Kind::Set)
        {
            const int step = item.names ? 1 : 10;
            const int by = (act & kRight) ? 1 : (act & kLeft) ? -1 : (act & kR1) ? step : (act & kL1) ? -step : 0;
            if (by != 0)
                change(item, by);
        }
        if (item.kind == Kind::Pick && (act & (kLeft | kRight | kL1 | kR1)))
            pick(item.number, act & (kRight | kR1) ? 1 : -1, (act & (kL1 | kR1)) != 0u);
        if (fresh & kCross)
            choose(item);
        else if (fresh & kCircle)
        {
            if (g_path.size() > 1u)
                g_path.pop_back();
            else
                close();
        }
        return true;
    }

    void showFps(bool on)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_showFps.store(on, std::memory_order_relaxed);
        setVisible(g_open);
    }

    void setNotice(const std::string &text)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_notice = text;
        setVisible(g_open);
    }

    bool update(const GameState &state, std::string &lines)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_state = state;
        g_state.fps = g_showFps.load(std::memory_order_relaxed);
        g_steady = state.scene ? std::min(g_steady + 1, 1000) : 0;
        if (g_queue.empty())
            return false;
        const std::string &next = g_queue.front();
        // A new place needs a moment before the game takes another change. Requests that touch nothing of it go at once.
        const bool free = next.compare(0u, 4u, "now\n") == 0 || (next.find("persona") == std::string::npos && next.find("wear") == std::string::npos &&
                          next.find("party") == std::string::npos && next.find("battle") == std::string::npos &&
                          next.find("field") == std::string::npos && next.find("scene") == std::string::npos && next.find("tartarus") == std::string::npos);
        if (!free && g_steady < 60)
            return false;
        lines = next;
        g_queue.pop_front();
        if (lines.find("field") != std::string::npos || lines.find("scene") != std::string::npos || lines.find("tartarus") != std::string::npos || lines.find("battle") != std::string::npos)
            g_steady = -60; // the old place still counts as loaded for a few frames
        return true;
    }

    namespace
    {
        // Pictures of the last second, with the longest time between two of them.
        void drawFps(int width, float scale)
        {
            using Clock = std::chrono::steady_clock;
            static Clock::time_point from = Clock::now(), last = from;
            static int pictures = 0;
            static double longest = 0.0;
            static char text[40] = "";
            const Clock::time_point now = Clock::now();
            const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
            ++pictures;
            longest = std::max(longest, ms(now - last));
            last = now;
            if (const double window = ms(now - from); window >= 1000.0)
            {
                std::snprintf(text, sizeof text, "%.1f fps  longest %.0f ms", pictures * 1000.0 / window, longest);
                from = now;
                pictures = 0;
                longest = 0.0;
            }
            const int size = static_cast<int>(20.0f * scale), left = width - static_cast<int>(290.0f * scale);
            DrawRectangle(left, 0, width - left, size + size / 2, Color{0, 0, 0, 170});
            DrawText(text, left + size / 2, size / 4, size, Color{120, 255, 140, 255});
        }
    }

    void draw(int width, int height)
    {
        if (g_showFps.load(std::memory_order_relaxed))
            drawFps(width, static_cast<float>(height) / 544.0f);
        std::vector<std::string> rows;
        std::string title, where, status;
        int cursor = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!g_open && !g_notice.empty())
            {
                const int size = height * 20 / 544;
                DrawRectangle(0, 0, size * 13, size + size / 2, Color{0, 0, 0, 170});
                DrawText(g_notice.c_str(), size / 2, size / 4, size, Color{255, 220, 110, 255});
            }
            if (!g_open)
                return;
            const Page &page = kPages[g_path.back().page];
            title = page.title;
            cursor = g_path.back().cursor;
            for (const Item &item : page.items)
                rows.push_back(line(item));
            char text[96];
            std::snprintf(text, sizeof text, "%s   day %d   time %d   personas %u",
                          g_state.scene ? (g_state.tartarus ? "Tartarus" : "Place") : g_state.fight ? "Fight" : "Changing",
                          g_state.day, g_state.time, static_cast<unsigned>(g_state.personas));
            where = text;
            status = g_status;
            if (!g_queue.empty())
                status += g_state.scene ? ": coming" : ": waits until the fight is over";
            else if (!status.empty())
                status += ": done";
        }
        const float scale = static_cast<float>(height) / 544.0f;
        const auto px = [scale](int v) { return static_cast<int>(static_cast<float>(v) * scale); };
        const int left = px(40), top = px(20);
        DrawRectangle(0, 0, std::min(px(680), width), height, Color{8, 14, 40, 225});
        DrawText(title.c_str(), left, top, px(30), Color{120, 200, 255, 255});
        DrawText(where.c_str(), left, top + px(38), px(20), Color{170, 180, 200, 255});
        constexpr int kRows = 13;
        const int count = static_cast<int>(rows.size());
        const int first = std::clamp(cursor - kRows / 2, 0, std::max(count - kRows, 0));
        for (int i = first; i < std::min(first + kRows, count); ++i)
        {
            const int y = top + px(74 + (i - first) * 29);
            if (i == cursor)
                DrawRectangle(left - px(12), y - px(4), px(620), px(27), Color{40, 90, 190, 255});
            DrawText(rows[i].c_str(), left, y, px(20), Color{255, 255, 255, 255});
        }
        DrawText(status.c_str(), left, top + px(456), px(20), Color{255, 220, 110, 255});
        DrawText("X choose   O back   left/right change   L1/R1 by ten   L1+R1+SELECT close", left, top + px(484), px(16), Color{170, 180, 200, 255});
    }
}
