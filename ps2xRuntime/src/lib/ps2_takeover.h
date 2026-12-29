#pragma once
// Version 1.0.0 was another app (P3FES0099) and had the HD art and the cutscenes inside its own folder. This takes them out of there into
// ux0:data/p3fes, where this version finds them, and says whether the old app can go. No system calls: tests/takeover_test.cpp.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps2x_takeover
{
struct Files
{
    std::function<std::vector<std::string>(const std::string &folder)> list; // the files in it, no folders; empty if there is none
    std::function<bool(const std::string &path, uint64_t &size)> size;       // false: no such file
    std::function<bool(const std::string &from, const std::string &to)> move;
    std::function<void(const std::string &folder)> makeFolder;
};

// Moves what is worth keeping. `art`, `films`: a newer file with the same is there already, the old one goes with the app.
// True when nothing of value is left in the old app. False: something could not be moved, the app has to stay. Can be repeated.
inline bool run(const Files &files, const std::string &app, const std::string &data, bool art, bool films, unsigned *moved = nullptr)
{
    const auto take = [&](const std::string &from, const std::string &to) {
        uint64_t before = 0u, there = 0u, after = 0u;
        if (!files.size(from, before))
            return true; // moved at an earlier start
        if (files.size(to, there) && there == before)
            return true;
        if (!files.move(from, to) || !files.size(to, after) || after != before)
            return false;
        if (moved)
            ++*moved;
        return true;
    };
    bool good = true;
    if (!art) // the pictures before their index: with the index alone the game would look for them
        good = take(app + "hd/hd.pak", data + "hd.pak") && take(app + "hd/hd.idx", data + "hd.idx");
    if (!films)
        if (const std::vector<std::string> names = files.list(app + "native_movies"); !names.empty())
        {
            files.makeFolder(data + "native_movies");
            for (const std::string &name : names)
                good = take(app + "native_movies/" + name, data + "native_movies/" + name) && good;
        }
    return good;
}
}
