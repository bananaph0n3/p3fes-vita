// What 1.0.0 had inside its app comes out whole, or the app stays (ps2_takeover.h).
#include "../src/lib/ps2_takeover.h"

#include <cstdio>
#include <map>

using namespace ps2x_takeover;
static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); ++g_failed; } } while (0)

struct Disk
{
    std::map<std::string, uint64_t> files;
    int movesLeft = -1;
    bool lies = false; // says yes and leaves a short file
    Files calls()
    {
        Files f;
        f.list = [this](const std::string &folder) {
            std::vector<std::string> names;
            for (const auto &[path, size] : files)
                if (path.rfind(folder + "/", 0u) == 0u)
                    names.push_back(path.substr(folder.size() + 1u));
            return names;
        };
        f.size = [this](const std::string &path, uint64_t &size) {
            const auto at = files.find(path);
            if (at == files.end())
                return false;
            size = at->second;
            return true;
        };
        f.move = [this](const std::string &from, const std::string &to) {
            if (movesLeft == 0 || !files.count(from))
                return false;
            if (movesLeft > 0)
                --movesLeft;
            files[to] = lies ? files[from] / 2u : files[from];
            files.erase(from);
            return true;
        };
        f.makeFolder = [](const std::string &) {};
        return f;
    }
};

static Disk old()
{
    Disk d;
    d.files = {{"app/eboot.bin", 28u}, {"app/hd/hd.idx", 174640u}, {"app/hd/hd.pak", 120120112u}, {"data/DATA.CVM", 1u}, {"data/memcards/Mcd001.ps2", 8650752u}};
    for (int i = 0; i < 41; ++i)
        d.files["app/native_movies/P3CT" + std::to_string(i) + ".mp4"] = 1000u + static_cast<uint64_t>(i);
    return d;
}

int main()
{
    {
        Disk d = old(); unsigned moved = 0u;
        CHECK(run(d.calls(), "app/", "data/", false, false, &moved) && moved == 43u);
        CHECK(d.files.count("data/hd.idx") && d.files["data/hd.pak"] == 120120112u && d.files["data/native_movies/P3CT40.mp4"] == 1040u);
        CHECK(d.files.count("data/memcards/Mcd001.ps2") && d.files.size() == 46u);
        moved = 0u;
        CHECK(run(d.calls(), "app/", "data/", false, false, &moved) && moved == 0u); // the next start
    }
    { // the new files are there: the old ones are not worth the space
        Disk d = old(); unsigned moved = 0u;
        CHECK(run(d.calls(), "app/", "data/", true, true, &moved) && moved == 0u && !d.files.count("data/hd.pak"));
    }
    for (int left = 0; left < 43; ++left) // it stops anywhere: the app stays, and the next start finishes
    {
        Disk d = old(); d.movesLeft = left;
        CHECK(!run(d.calls(), "app/", "data/", false, false));
        d.movesLeft = -1;
        CHECK(run(d.calls(), "app/", "data/", false, false) && d.files.size() == 46u);
    }
    { // a move that loses something: never say that the app can go
        Disk d = old(); d.lies = true;
        CHECK(!run(d.calls(), "app/", "data/", false, false));
    }
    { // 1.0.0 without anything inside
        Disk d; d.files = {{"app/eboot.bin", 28u}};
        CHECK(run(d.calls(), "app/", "data/", false, false));
    }
    std::printf(g_failed ? "takeover_test: %d FAILED\n" : "takeover_test: OK\n", g_failed);
    return g_failed != 0;
}
