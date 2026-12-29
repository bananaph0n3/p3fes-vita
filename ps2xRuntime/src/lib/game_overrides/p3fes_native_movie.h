#pragma once

#include "p3fes_disc_films.h"

#include <string>

namespace p3fes_native_movie
{
enum class Status { Idle, Pending, Playing, Finished, Failed };
struct Film
{
    std::string name; // P3CT001_01
    std::string old;  // an .mp4 with its own sound, for installations of earlier versions
    p3fes_disc_films::Subtitles subtitles;
    uint32_t height = 0u; // of the disc's picture
};
bool request(Film film);
Status status();
void cancel();
void reset();
bool renderHostFrame();
void shutdownHost();
}
