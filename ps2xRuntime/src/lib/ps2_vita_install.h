// First start on the console: takes the game's files out of the player's own disc image (an .iso in ux0:data/p3fes). The disc may be
// a translated one, as long as it was made from the USA version.
//
// Runs before the runtime, its settings and the renderer, so it draws its few lines of text into a frame buffer of its own.
// A finished file has its final name; one that was interrupted is still called .part and goes on at the next start.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <psp2/appmgr.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/io/devctl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include "game_overrides/p3fes_disc_films.h"
#include "game_overrides/ps2_disc_code.h"
#include "ps2_vita_install_font.h"

namespace ps2x_vita_install
{
    constexpr const char *kFolder = "ux0:data/p3fes/";
    constexpr uint32_t kSector = 2048u;
    constexpr const char *kSettings =
        "PS2X_LOG_FILE=ux0:data/p3fes/runtime.log\nP3FES_NATIVE_RW=1\nP3FES_NATIVE_MOVIES=1\nP3FES_NATIVE_CAMERA=1\nP3FES_NATIVE_BGM=1\n"
        "P3FES_NATIVE_MATH=1\nP3FES_RW_HOOK_DIAG=0\nP3FES_NATIVE_RW_MATH=1\nPS2X_AUDIO=1\nPS2X_IOP_THREAD=1\nPS2X_VITA_IOP_CORE=3\n";

    struct File
    {
        std::string name;
        uint64_t at = 0u, size = 0u;
    };

    inline std::string upper(std::string text)
    {
        for (char &c : text)
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
        return text;
    }

    inline bool exists(const std::string &path, uint64_t *size = nullptr)
    {
        SceIoStat stat{};
        if (sceIoGetstat(path.c_str(), &stat) < 0)
            return false;
        if (size)
            *size = static_cast<uint64_t>(stat.st_size);
        return true;
    }

    // ---- the screen ----
    class Screen
    {
    public:
        static constexpr int kWidth = 960, kHeight = 544;

        ~Screen() { finish(); }
        Screen() = default;
        Screen(const Screen &) = delete;
        Screen &operator=(const Screen &) = delete;

        bool open()
        {
            for (Buffer &buffer : m_buffers)
            {
                buffer.block = sceKernelAllocMemBlock("install screen", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 2u * 1024u * 1024u, nullptr);
                void *base = nullptr;
                if (buffer.block < 0 || sceKernelGetMemBlockBase(buffer.block, &base) < 0)
                    return false;
                buffer.pixels = static_cast<uint32_t *>(base);
            }
            m_mutex = sceKernelCreateMutex("install page", 0, 0, nullptr);
            if (m_mutex < 0)
                return false;
            m_thread = sceKernelCreateThread("install display", &Screen::threadEntry, 0x80, 64u * 1024u, 0, 0, nullptr);
            if (m_thread < 0)
                return false;
            Screen *self = this;
            if (sceKernelStartThread(m_thread, sizeof self, &self) >= 0)
                return true;
            sceKernelDeleteThread(m_thread);
            m_thread = -1;
            return false;
        }

        void finish()
        {
            if (m_thread >= 0)
            {
                sceKernelLockMutex(m_mutex, 1, nullptr);
                m_stopping = true;
                sceKernelUnlockMutex(m_mutex, 1);
                sceKernelWaitThreadEnd(m_thread, nullptr, nullptr);
                sceKernelDeleteThread(m_thread);
                m_thread = -1;
            }
            if (m_mutex >= 0)
            {
                sceKernelDeleteMutex(m_mutex);
                m_mutex = -1;
            }
            // LoadExec reclaims the displayed block. If it returns, the game
            // replaces the frame on its first flip. A failed flip wait can
            // leave a second buffer queued, so keep that block too.
            for (int i = 0; i < 2; ++i)
                if (i != m_shown && i != m_queued && m_buffers[i].block >= 0)
                {
                    sceKernelFreeMemBlock(m_buffers[i].block);
                    m_buffers[i].block = -1;
                }
        }

        void page(const char *title, const std::vector<std::string> &lines)
        {
            Layout layout;
            constexpr int width = 816;
            std::vector<std::string> body;
            for (const auto &line : lines)
                wrap(body, line, width, 20);
            // The longest disc names wrap at word boundaries or between
            // glyphs. Fit the whole block before it starts moving.
            const int lineStep = std::min(30, (kHeight - 2 * kMargin - 75) / std::max(1, static_cast<int>(body.size())));
            const int bodySize = std::clamp(lineStep * 4 / 5, 1, 20);
            layout.add(0, 30, "Persona 3 FES", kTitleFont, 32, width, false, kWhite);
            layout.add(0, 61, title, kTextFont, 23, width, true);
            int baseline = 74 + lineStep;
            for (auto &line : body)
            {
                layout.add(0, baseline, std::move(line), kTextFont, bodySize, width, false, kWhite);
                baseline += lineStep;
            }
            publish(std::move(layout));
        }

        void progress(int percent, const char *what, std::string left)
        {
            Layout layout;
            layout.width = 560;
            layout.height = 176;
            layout.percent = percent;
            constexpr int textX = 172, textWidth = 560 - textX;
            layout.add(textX, 26, "Installing the game from your disc image", kTextFont, 21, textWidth, true);
            layout.add(textX, 76, std::to_string(percent) + "%", kTextFont, 44, 106, false, kWhite);
            layout.add(textX + 112, 76, what, kTextFont, 20, textWidth - 112, false, kWhite);
            layout.add(textX, 106, std::move(left), kTextFont, 19, textWidth, false, kSoft);
            layout.add(textX, 138, "This happens once. You can leave the Vita alone.", kTextFont, 16, textWidth, false, kSoft);
            layout.add(textX, 162, "Please don't close the game or switch the Vita off.", kTextFont, 16, textWidth, false, kSoft);
            publish(std::move(layout));
        }

    private:
        static constexpr int kMargin = 8;
        static constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xEBF0F5u, kSoft = 0x96AFC8u;
        static constexpr uint32_t kPalette[] = {0x4AA8F0u, 0x37C6B4u, 0x7FD35Au, 0xE8D27Au, 0xB59CF0u};

        static int glyph(char c) { return c >= 32 && c < 127 ? c - 32 : '?' - 32; }

        struct Line
        {
            std::vector<uint8_t> coverage;
            int x, y, width, height;
            bool accent;
            uint32_t color;
        };

        struct Layout
        {
            std::vector<Line> lines;
            int width = 0, height = 0, percent = -1;

            void add(int x, int baseline, std::string text, const Font &font, int size, int maxWidth, bool accent, uint32_t color = 0u)
            {
                if (text.empty())
                    return;
                const int nominal = font.height == kTextFont.height ? 24 : 44;
                const int ascent = font.height == kTextFont.height ? 23 : 41;
                int advance = 0;
                for (const char c : text)
                    advance += font.widths[glyph(c)];
                const int w = std::min(maxWidth, std::max(1, (advance * size + nominal / 2) / nominal));
                const int h = std::max(1, (font.height * size + nominal / 2) / nominal);
                const int y = baseline - (ascent * h + font.height / 2) / font.height;
                width = std::max(width, x + w);
                height = std::max(height, y + h);
                Line line{std::vector<uint8_t>(w * h), x, y, w, h, accent, color};
                int at = 0, left = 0;
                for (const char c : text)
                {
                    const int index = glyph(c), gw = font.widths[index];
                    at += gw;
                    const int right = (at * w + advance / 2) / advance;
                    if (c != ' ' && right > left)
                        scaleGlyph(line, font, index, left, right - left);
                    left = right;
                }
                lines.push_back(std::move(line));
            }
        };

        static void scaleGlyph(Line &line, const Font &font, int index, int left, int width)
        {
            const int gw = font.widths[index];
            const auto coverage = [&](int x, int y) {
                const uint32_t bit = font.offsets[index] + y * gw + x;
                return static_cast<float>(font.pixels[bit / 2u] >> (bit % 2u * 4u) & 15u);
            };
            for (int y = 0; y < line.height; ++y)
            {
                const float sy = std::clamp((y + 0.5f) * font.height / line.height - 0.5f, 0.0f, font.height - 1.0f);
                const int y0 = static_cast<int>(sy), y1 = std::min(y0 + 1, font.height - 1);
                for (int x = 0; x < width; ++x)
                {
                    const float sx = std::clamp((x + 0.5f) * gw / width - 0.5f, 0.0f, gw - 1.0f);
                    const int x0 = static_cast<int>(sx), x1 = std::min(x0 + 1, gw - 1);
                    const float top = std::lerp(coverage(x0, y0), coverage(x1, y0), sx - x0);
                    const float bottom = std::lerp(coverage(x0, y1), coverage(x1, y1), sx - x0);
                    line.coverage[y * line.width + left + x] = static_cast<uint8_t>(std::lerp(top, bottom, sy - y0) + 0.5f);
                }
            }
        }

        struct Buffer
        {
            SceUID block = -1;
            uint32_t *pixels = nullptr;
            int x = 0, y = 0, width = 0, height = 0;
        };

        static void wrap(std::vector<std::string> &out, std::string_view line, int width, int size)
        {
            const int limit = width * 24 / size;
            while (!line.empty())
            {
                size_t end = 0, space = std::string_view::npos;
                int advance = 0;
                while (end < line.size() && (advance += kTextFont.widths[glyph(line[end])]) <= limit)
                {
                    if (line[end] == ' ' && end != 0)
                        space = end;
                    ++end;
                }
                if (end < line.size() && space != std::string_view::npos)
                    end = space;
                out.emplace_back(line.substr(0, end));
                if (end == line.size())
                    return;
                line.remove_prefix(end + (line[end] == ' ' ? 1u : 0u));
            }
            out.emplace_back();
        }

        static uint32_t pixel(uint32_t rgb, uint32_t coverage = 15u)
        {
            const uint32_t r = (rgb >> 16u) * coverage / 15u;
            const uint32_t g = (rgb >> 8u & 255u) * coverage / 15u;
            const uint32_t b = (rgb & 255u) * coverage / 15u;
            return kBlack | b << 16u | g << 8u | r;
        }

        static void drawLine(Buffer &buffer, const Line &line, uint32_t accent)
        {
            std::array<uint32_t, 16> colors{};
            for (uint32_t i = 1; i < colors.size(); ++i)
                colors[i] = pixel(line.accent ? accent : line.color, i);
            for (int y = 0; y < line.height; ++y)
            {
                const uint8_t *src = line.coverage.data() + y * line.width;
                uint32_t *dst = buffer.pixels + (buffer.y + line.y + y) * kWidth + buffer.x + line.x;
                for (int x = 0; x < line.width; ++x)
                    if (src[x])
                        dst[x] = colors[src[x]];
            }
        }

        static int radiusAt(int radius, int y)
        {
            return static_cast<int>(std::sqrt(static_cast<float>(radius * radius - y * y)));
        }

        static void drawMoon(Buffer &buffer, int percent, uint32_t accent)
        {
            const uint32_t light = pixel(accent), dark = pixel(0x10202Cu);
            for (int dy = -74; dy <= 74; ++dy)
            {
                uint32_t *center = buffer.pixels + (buffer.y + 84 + dy) * kWidth + buffer.x + 80;
                const int outer = radiusAt(74, dy);
                if (std::abs(dy) >= 72)
                    std::fill(center - outer, center + outer + 1, light);
                else
                {
                    const int inner = radiusAt(72, dy);
                    std::fill(center - outer, center - inner, light);
                    std::fill(center + inner + 1, center + outer + 1, light);
                }
                if (std::abs(dy) > 66)
                    continue;
                const int span = radiusAt(66, dy);
                std::fill(center - span, center + span + 1, dark);
                if (percent > 0)
                    std::fill(center + span * (100 - 2 * percent) / 100, center + span + 1, light);
            }
        }

        void publish(Layout layout)
        {
            sceKernelLockMutex(m_mutex, 1, nullptr);
            m_next = std::move(layout);
            m_updated = true;
            sceKernelUnlockMutex(m_mutex, 1);
        }

        static int threadEntry(SceSize, void *arg) { return (*static_cast<Screen **>(arg))->animate(); }

        int animate()
        {
            for (Buffer &buffer : m_buffers)
                std::fill_n(buffer.pixels, kWidth * kHeight, kBlack);
            Layout layout;
            double x = 90, y = 70, vx = 62, vy = 44;
            unsigned color = 0;
            uint64_t previous = sceKernelGetProcessTimeWide();
            const auto advance = [&](double &position, double &velocity, double dt, double edge) {
                position = std::clamp(position, static_cast<double>(kMargin), edge) + velocity * dt;
                if (position <= kMargin || position >= edge)
                {
                    position = 2.0 * (position <= kMargin ? kMargin : edge) - position;
                    velocity = -velocity;
                    color = (color + 1) % std::size(kPalette);
                }
            };
            for (;;)
            {
                sceKernelLockMutex(m_mutex, 1, nullptr);
                const bool stopping = m_stopping, updated = m_updated;
                if (updated)
                {
                    std::swap(layout, m_next);
                    m_updated = false;
                }
                sceKernelUnlockMutex(m_mutex, 1);
                if (stopping && !updated)
                    break;

                const uint64_t now = sceKernelGetProcessTimeWide();
                const double dt = std::min(0.25, static_cast<double>(now - previous) * 1e-6);
                previous = now;
                advance(x, vx, dt, kWidth - kMargin - layout.width);
                advance(y, vy, dt, kHeight - kMargin - layout.height);
                const int next = m_shown == 0 ? 1 : 0;
                Buffer &buffer = m_buffers[next];
                for (int row = buffer.y; row < buffer.y + buffer.height; ++row)
                    std::fill_n(buffer.pixels + row * kWidth + buffer.x, buffer.width, kBlack);
                buffer.x = static_cast<int>(x + 0.5);
                buffer.y = static_cast<int>(y + 0.5);
                buffer.width = layout.width;
                buffer.height = layout.height;
                const uint32_t accent = kPalette[color];
                if (layout.percent >= 0)
                    drawMoon(buffer, layout.percent, accent);
                for (const Line &line : layout.lines)
                    drawLine(buffer, line, accent);

                SceDisplayFrameBuf frame{sizeof frame, buffer.pixels, kWidth, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, kWidth, kHeight};
                if (sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0)
                    return -1;
                m_queued = next;
                if (sceDisplayWaitVblankStart() < 0)
                    return -1;
                m_shown = next;
                m_queued = -1;
                if (stopping)
                    break;
            }
            return 0;
        }

        std::array<Buffer, 2> m_buffers{};
        SceUID m_thread = -1, m_mutex = -1;
        int m_shown = -1, m_queued = -1;
        Layout m_next;
        bool m_stopping = false, m_updated = false;
    };

    inline void page(Screen &screen, const char *title, const std::vector<std::string> &lines)
    {
        screen.page(title, lines);
    }

    // The buttons that were pressed anew, one of `mask`.
    inline uint32_t waitButton(uint32_t mask)
    {
        SceCtrlData pad{};
        sceCtrlPeekBufferPositive(0, &pad, 1);
        for (uint32_t before = pad.buttons;; before = pad.buttons)
        {
            sceKernelDelayThread(16 * 1000);
            sceCtrlPeekBufferPositive(0, &pad, 1);
            if (const uint32_t fresh = pad.buttons & ~before & mask)
                return fresh;
        }
    }

    [[noreturn]] inline void stop(Screen &screen, const char *title, std::vector<std::string> lines)
    {
        lines.push_back("");
        lines.push_back("Press X to close the game.");
        page(screen, title, lines);
        waitButton(SCE_CTRL_CROSS | SCE_CTRL_CIRCLE);
        screen.finish();
        sceKernelExitProcess(0);
        for (;;)
            sceKernelDelayThread(1000 * 1000);
    }

    // ---- the disc image ----
    class Disc
    {
    public:
        explicit Disc(std::string path) : m_path(std::move(path)) { m_file = sceIoOpen(m_path.c_str(), SCE_O_RDONLY, 0); }
        ~Disc()
        {
            if (m_file >= 0)
                sceIoClose(m_file);
        }
        Disc(const Disc &) = delete;
        Disc &operator=(const Disc &) = delete;

        bool read(uint64_t at, void *to, uint32_t size)
        {
            for (int attempt = 0; attempt < 4; ++attempt)
            {
                if (attempt) // the console slept, or the card did not answer
                {
                    if (m_file >= 0)
                        sceIoClose(m_file);
                    sceKernelDelayThread(500 * 1000);
                    m_file = sceIoOpen(m_path.c_str(), SCE_O_RDONLY, 0);
                }
                if (m_file < 0 || sceIoLseek(m_file, static_cast<SceOff>(at), SCE_SEEK_SET) != static_cast<SceOff>(at))
                    continue;
                uint32_t done = 0u;
                while (done < size)
                {
                    const int got = sceIoRead(m_file, static_cast<char *>(to) + done, size - done);
                    if (got <= 0)
                        break;
                    done += static_cast<uint32_t>(got);
                }
                if (done == size)
                    return true;
            }
            return false;
        }

        // All files of a volume: the disc itself, or (`base`) one inside of a .CVM on it. Empty when there is none.
        std::vector<File> files(uint64_t base = 0u)
        {
            std::vector<File> found;
            std::array<uint8_t, kSector> volume{};
            for (uint64_t head = base; head <= base + (base ? 64u * kSector : 0u); head += kSector) // a .CVM has a few sectors of its own first
                if (read(head + 16u * kSector, volume.data(), kSector) && std::memcmp(volume.data(), "\1CD001", 6u) == 0)
                {
                    m_base = head;
                    walk(word(volume.data() + 156 + 2), word(volume.data() + 156 + 10), "", 0, found);
                    break;
                }
            return found;
        }

    private:
        static uint32_t word(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

        void walk(uint32_t sector, uint32_t size, const std::string &folder, int depth, std::vector<File> &found)
        {
            if (depth > 4 || size > 4u * 1024u * 1024u)
                return;
            std::vector<uint8_t> data((size + kSector - 1u) / kSector * kSector);
            if (data.empty() || !read(m_base + static_cast<uint64_t>(sector) * kSector, data.data(), static_cast<uint32_t>(data.size())))
                return;
            for (size_t at = 0u; at + 34u <= data.size();)
            {
                const uint8_t length = data[at];
                if (length < 34u) // the rest of this sector is empty
                {
                    at = (at / kSector + 1u) * kSector;
                    continue;
                }
                const uint8_t *entry = data.data() + at;
                if (at + length > data.size())
                    break;
                at += length;
                const uint8_t nameSize = entry[32];
                if (33u + nameSize > length || (nameSize == 1u && entry[33] <= 1u)) // itself and the folder above
                    continue;
                std::string name(reinterpret_cast<const char *>(entry + 33), nameSize);
                name = name.substr(0u, name.find(';'));
                if (name.size() > 1u && name.back() == '.')
                    name.pop_back();
                if (name.empty() || name.find_first_of("/\\:") != std::string::npos)
                    continue;
                if (depth == 0)
                    name = upper(name);
                if (entry[25] & 2u)
                    walk(word(entry + 2), word(entry + 10), folder + name + "/", depth + 1, found);
                else
                    found.push_back({folder + name, m_base + static_cast<uint64_t>(word(entry + 2)) * kSector, word(entry + 10)});
            }
        }

        std::string m_path;
        SceUID m_file = -1;
        uint64_t m_base = 0u;
    };

    // A file that grows on the card under another name until it is complete.
    class Output
    {
    public:
        explicit Output(std::string path) : m_path(std::move(path)), m_part(m_path + ".part") { m_file = sceIoOpen(m_part.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777); }
        ~Output()
        {
            if (m_file >= 0)
                sceIoClose(m_file);
        }
        Output(const Output &) = delete;
        Output &operator=(const Output &) = delete;
        void write(const uint8_t *data, size_t size)
        {
            m_waiting.insert(m_waiting.end(), data, data + size);
            if (m_waiting.size() >= 1024u * 1024u)
                flush();
        }
        bool finish()
        {
            flush();
            if (m_file < 0 || sceIoClose(m_file) < 0)
                m_good = false;
            m_file = -1;
            sceIoRemove(m_path.c_str());
            return m_good && sceIoRename(m_part.c_str(), m_path.c_str()) >= 0;
        }
        bool good() const { return m_good && m_file >= 0; }

    private:
        void flush()
        {
            for (size_t put = 0u; m_good && put < m_waiting.size();)
            {
                const int wrote = sceIoWrite(m_file, m_waiting.data() + put, m_waiting.size() - put);
                if (!(m_good = wrote > 0))
                    break;
                put += static_cast<size_t>(wrote);
            }
            m_waiting.clear();
        }
        std::string m_path, m_part;
        SceUID m_file = -1;
        bool m_good = true;
        std::vector<uint8_t> m_waiting;
    };

    // Takes a film (.SFD, an MPEG program stream) apart into its sound (ADX) and its picture (MPEG-1).
    class FilmParts
    {
    public:
        std::vector<uint8_t> sound, picture; // what came out since the last clear()

        void feed(const uint8_t *data, size_t size)
        {
            m_rest.insert(m_rest.end(), data, data + size);
            size_t at = 0u;
            for (;;)
            {
                const uint8_t *p = m_rest.data() + at;
                const size_t left = m_rest.size() - at;
                if (left < 16u)
                    break;
                if (p[0] != 0u || p[1] != 0u || p[2] != 1u || p[3] < 0xB9u)
                {
                    ++at;
                    continue;
                }
                if (p[3] == 0xB9u || p[3] == 0xBAu)
                {
                    at += p[3] == 0xB9u ? 4u : p[4] >> 4 == 2u ? 12u : 14u + (p[13] & 7u);
                    continue;
                }
                const size_t length = p[4] << 8 | p[5];
                if (left < length + 6u)
                    break;
                if (p[3] == 0xC0u || p[3] == 0xE0u)
                    packet(p + 6, length, p[3] == 0xC0u ? sound : picture);
                at += length + 6u;
            }
            m_rest.erase(m_rest.begin(), m_rest.begin() + static_cast<std::ptrdiff_t>(at));
        }

    private:
        static void packet(const uint8_t *b, size_t size, std::vector<uint8_t> &out)
        {
            size_t at = 0u;
            while (at < size && b[at] == 0xFFu)
                ++at;
            if (at < size && b[at] >> 6 == 1u)
                at += 2u;
            if (at < size)
                at += b[at] >> 4 == 2u ? 5u : b[at] >> 4 == 3u ? 10u : b[at] == 0x0Fu ? 1u : 0u;
            if (at < size)
                out.insert(out.end(), b + at, b + size);
        }
        std::vector<uint8_t> m_rest;
    };

    inline std::vector<std::string> images()
    {
        std::vector<std::string> found;
        const SceUID folder = sceIoDopen("ux0:data/p3fes");
        if (folder < 0)
            return found;
        for (SceIoDirent entry{}; sceIoDread(folder, &entry) > 0; entry = {})
        {
            const std::string name = entry.d_name;
            if (name.size() > 4u && name[0] != '.' && upper(name.substr(name.size() - 4u)) == ".ISO")
                found.push_back(kFolder + name);
        }
        sceIoDclose(folder);
        std::sort(found.begin(), found.end());
        return found;
    }

    inline uint64_t freeSpace()
    {
        struct
        {
            uint64_t whole, free;
            uint32_t cluster;
            void *unknown;
        } card{};
        return sceIoDevctl("ux0:", 0x3001, nullptr, 0, &card, sizeof card) < 0 ? ~0ull : card.free;
    }

    inline std::string gigabytes(uint64_t bytes)
    {
        char text[24];
        std::snprintf(text, sizeof text, "%.1f GB", static_cast<double>(bytes) / 1e9);
        return text;
    }

    inline bool complete()
    {
        for (const char *name : {"SLUS_216.21", "SYSTEM.CNF", "DATA.CVM", "BTL.CVM", "BGM.CVM", "LIB31"})
            if (!exists(std::string(kFolder) + name))
                return false;
        return true;
    }

    // What was installed: which disc, written when everything is done.
    constexpr const char *kInstalled = "ux0:data/p3fes/films/installed.txt";
    inline std::string installed()
    {
        char text[96] = "";
        if (FILE *file = std::fopen(kInstalled, "r"))
        {
            if (!std::fgets(text, sizeof text, file))
                text[0] = '\0';
            std::fclose(file);
        }
        text[std::strcspn(text, "\r\n")] = '\0';
        return text;
    }

    struct Needed
    {
        std::vector<File> game;                  // at the top of the disc, and LIB31
        std::vector<File> films, subtitles;      // in DATA.CVM
        std::string mark;                        // tells discs apart
    };
    // What is on a disc image. False: not a disc of the game.
    inline bool look(Disc &disc, Needed &needed)
    {
        needed = {};
        uint64_t dataAt = 0u;
        for (const File &file : disc.files())
        {
            const bool top = file.name == "SLUS_216.21" || file.name == "SYSTEM.CNF" || file.name == "DATA.CVM" || file.name == "BTL.CVM" || file.name == "BGM.CVM";
            if (top || file.name.compare(0u, 6u, "LIB31/") == 0)
                needed.game.push_back(file);
            if (file.name == "DATA.CVM")
                dataAt = file.at;
            if (top)
                needed.mark += std::to_string(file.at / kSector) + "+" + std::to_string(file.size) + " ";
        }
        return dataAt != 0u && needed.game.size() > 5u;
    }
    // The films are the last 2 GB of DATA.CVM. They are kept in another form, so the file ends where they begin. The game knows by heart
    // where each file is, so nothing in it may move; when other files come behind the films, it stays whole.
    inline void lookForFilms(Disc &disc, Needed &needed)
    {
        const auto data = std::find_if(needed.game.begin(), needed.game.end(), [](const File &f) { return f.name == "DATA.CVM"; });
        uint64_t begin = ~0ull, last = 0u;
        for (const File &file : disc.files(data->at))
        {
            const std::string name = upper(file.name);
            if (name.compare(0u, 4u, "SFD/") == 0)
            {
                begin = std::min(begin, file.at);
                const std::string end = name.size() > 8u ? name.substr(name.size() - 4u) : "";
                if (end == ".SFD")
                    needed.films.push_back({name.substr(4u, name.size() - 8u), file.at, file.size});
                else if (end == ".STR")
                    needed.subtitles.push_back({name.substr(4u), file.at, file.size});
            }
            else
                last = std::max(last, file.at + file.size);
        }
        if (begin != ~0ull && last <= begin && begin > data->at)
            data->size = begin - data->at;
    }

    // Copying costs reading and writing, the films are mostly only read: `done` and `total` are in units of about the same time.
    constexpr uint64_t kCopy = 3u, kRead = 1u;
    struct Progress
    {
        Screen &screen;
        uint64_t total = 0u, done = 0u, begun = 0u, since = 0u, drawn = 0u;
        const char *what = "";

        void add(uint64_t units)
        {
            done += units;
            if (const uint64_t now = sceKernelGetProcessTimeWide(); now - drawn > 500u * 1000u)
                draw();
        }
        void draw()
        {
            drawn = sceKernelGetProcessTimeWide();
            const uint64_t all = std::max<uint64_t>(total, 1u), now = std::min(done, all);
            std::string left = "Working out how long this takes";
            const uint64_t spent = drawn - since;
            if (spent > 10u * 1000u * 1000u && now > begun)
            {
                const double seconds = static_cast<double>(spent) / 1e6 * static_cast<double>(all - now) / static_cast<double>(now - begun);
                const int minutes = static_cast<int>(seconds / 60.0 + 0.999);
                left = seconds < 60.0 ? "Less than a minute left" : "About " + std::to_string(minutes) + " minutes left";
            }
            screen.progress(static_cast<int>(now * 100u / all), what, std::move(left));
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT); // neither the screen nor the console goes to sleep
        }
    };

    inline void writeSettings()
    {
        const std::string path = std::string(kFolder) + "runtime.cfg";
        if (exists(path))
            return;
        if (FILE *file = std::fopen(path.c_str(), "w"))
        {
            std::fputs(kSettings, file);
            std::fclose(file);
        }
    }

    // How much of an interrupted file can stay. Its last megabytes are written again, in case the console lost its power.
    inline uint64_t begunPart(const std::string &path, uint64_t whole)
    {
        constexpr uint64_t kStep = 4u * 1024u * 1024u;
        uint64_t size = 0u;
        if (!exists(path, &size) || size > whole || size < 5u * kStep)
            return 0u;
        return (size / kStep - 4u) * kStep;
    }

    [[noreturn]] inline void unreadable(Screen &screen)
    {
        stop(screen, "The disc image could not be read", {"It ends too early, or the memory card did not answer.", "", "Start the game again to go on. If this comes back,",
                                                          "copy the ISO to the Vita once more."});
    }
    [[noreturn]] inline void unwritable(Screen &screen)
    {
        stop(screen, "The memory card could not be written", {"Start the game again to go on.", "If this comes back, look at the free space of the memory card."});
    }

    // Version 1.0.0 left no note of its disc: whether the installed game came from this one. The whole program, and samples of the rest.
    inline bool sameGame(Disc &disc, const Needed &needed, std::vector<uint8_t> &buffer)
    {
        constexpr uint32_t kStep = 32u * 1024u;
        std::vector<uint8_t> here(kStep);
        for (const File &file : needed.game)
        {
            uint64_t size = 0u;
            const std::string path = kFolder + file.name;
            // Its DATA.CVM may be longer than ours: with the films.
            if (!exists(path, &size) || (file.name == "DATA.CVM" ? size < file.size : size != file.size))
                return false;
            const SceUID installed = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
            if (installed < 0)
                return false;
            const bool all = file.size <= 64ull * kStep || file.name == "SLUS_216.21";
            const uint64_t pieces = all ? (file.size + kStep - 1u) / kStep : 64u;
            bool same = true;
            for (uint64_t i = 0u; same && i < pieces; ++i)
            {
                const uint64_t at = all ? i * kStep : file.size / pieces * i / kSector * kSector;
                const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(kStep, file.size - at));
                same = disc.read(file.at + at, buffer.data(), count) && sceIoLseek(installed, static_cast<SceOff>(at), SCE_SEEK_SET) == static_cast<SceOff>(at) &&
                       sceIoRead(installed, here.data(), count) == static_cast<int>(count) && std::equal(here.begin(), here.begin() + count, buffer.begin());
            }
            sceIoClose(installed);
            if (!same)
                return false;
        }
        return true;
    }

    // The cutscenes of version 1.0.0: complete films with their sound.
    inline bool oldFilms(const Needed &needed)
    {
        return !needed.films.empty() && std::all_of(needed.films.begin(), needed.films.end(), [](const File &film) {
            uint64_t size = 0u;
            return exists(std::string(kFolder) + "native_movies/" + film.name + ".mp4", &size) && size > 0u;
        });
    }

    inline void emptyFilms()
    {
        const SceUID folder = sceIoDopen("ux0:data/p3fes/films");
        if (folder < 0)
            return;
        std::vector<std::string> names;
        for (SceIoDirent entry{}; sceIoDread(folder, &entry) > 0; entry = {})
            names.push_back(entry.d_name);
        sceIoDclose(folder);
        for (const std::string &name : names)
            if (name != "installed.txt")
                sceIoRemove((std::string(kFolder) + "films/" + name).c_str());
    }

    // Returns when the game's files are there. Otherwise it says what is missing and closes the program.
    inline void run()
    {
        const std::vector<std::string> isos = images();
        std::string before = installed();
        const bool there = complete();
        // Installed, and no other disc in the folder: the usual start. Installations of earlier versions have no films/installed.txt;
        // without a disc image they go on as they are.
        if (there && isos.empty())
            return;
        if (there && !before.empty())
        {
            bool other = !isos.empty();
            for (const std::string &path : isos)
            {
                Disc disc(path);
                Needed needed;
                if (!look(disc, needed) || needed.mark == before)
                    other = false;
            }
            if (!other)
                return;
        }
        sceIoMkdir("ux0:data", 0777);
        sceIoMkdir("ux0:data/p3fes", 0777);
        Screen screen;
        if (!screen.open())
            return;
        if (isos.empty())
            stop(screen, "Your disc image is missing", {"Copy the ISO of your own Persona 3 FES disc (USA version, translated", "ones too) into this folder on the Vita:", "", "    ux0:data/p3fes", "",
                                                       "Then start the game again."});
        page(screen, "Looking at your disc image", {isos.front().substr(isos.front().find_last_of('/') + 1u)});

        Needed needed;
        std::string image;
        std::vector<uint8_t> buffer(4u * 1024u * 1024u);
        int changed = -1;
        bool game = false;
        for (const std::string &path : isos)
        {
            Disc disc(path);
            if (!look(disc, needed) || (there && needed.mark == before))
                continue;
            game = true;
            const auto program = std::find_if(needed.game.begin(), needed.game.end(), [](const File &f) { return f.name == "SLUS_216.21"; });
            if (program == needed.game.end() || program->size > 32u * 1024u * 1024u)
                continue;
            std::vector<uint8_t> elf(program->size);
            if (!disc.read(program->at, elf.data(), static_cast<uint32_t>(elf.size())) || (changed = ps2_disc_code::differences(elf.data(), elf.size())) < 0)
                continue;
            lookForFilms(disc, needed);
            image = path;
            break;
        }
        if (image.empty())
            stop(screen, "This disc image does not work here", {"The game needs the ISO of the USA version of Persona 3 FES", "(SLUS-21621), not packed. Translations made from it work too,", game ? "but this one is changed too much, or not complete." : "other versions do not.", "",
                                                             "Put it into ux0:data/p3fes and start the game again."});
        if (there && before.empty())
        {
            Disc disc(image);
            if (!sameGame(disc, needed, buffer))
                before = "the game of an earlier version";
            else if (oldFilms(needed) && p3fes_disc_films::pack().entries.empty())
            {
                // Nothing to do: the game is this disc's, and its films are there in HD with their sound. What an interrupted install
                // took from the disc goes away, or the game would play that.
                emptyFilms();
                sceIoMkdir("ux0:data/p3fes/films", 0777);
                const std::string marker = needed.mark + "\n" + std::to_string(changed) + " changed functions\nfilms of version 1.0.0\n";
                Output record(kInstalled);
                record.write(reinterpret_cast<const uint8_t *>(marker.data()), marker.size());
                if (!record.finish())
                    unwritable(screen);
                page(screen, "Starting", {});
                screen.finish();
                sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
                return;
            }
        }
        if (there && !before.empty())
        {
            page(screen, "There is another disc in the folder", {image.substr(image.find_last_of('/') + 1u), "", "Press X to install it. It takes the place of the installed game.", "Press O to play the installed game.", "", "Your saves stay in both cases."});
            if (waitButton(SCE_CTRL_CROSS | SCE_CTRL_CIRCLE) == SCE_CTRL_CIRCLE)
            {
                page(screen, "Starting", {});
                screen.finish();
                sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
                return;
            }
        }
        const std::string films = std::string(kFolder) + "films/";
        if (!before.empty() && (there || before != needed.mark))
        {
            // Keep the old marker until cleanup finishes, so an interrupted switch repeats it.
            for (const File &file : needed.game)
            {
                const std::string path = kFolder + file.name;
                sceIoRemove(path.c_str());
                sceIoRemove((path + ".part").c_str());
            }
            emptyFilms();
            sceIoRemove(kInstalled);
        }
        sceIoMkdir("ux0:data/p3fes/films", 0777);

        const p3fes_disc_films::Pack &hd = p3fes_disc_films::pack();
        const auto filmThere = [&](const File &film) {
            uint64_t sound = 0u, picture = 0u;
            return exists(films + film.name + ".adx", &sound) && sound > 0u &&
                   (hd.find(film.name) || (exists(films + film.name + ".m1v", &picture) && picture > 0u));
        };
        Progress progress{screen};
        uint64_t room = 0u;
        for (const File &file : needed.game)
        {
            uint64_t size = 0u;
            progress.total += file.size * kCopy;
            // An installation of an earlier version has the longer DATA.CVM; that one is as good.
            const uint64_t got = exists(kFolder + file.name, &size) && (size == file.size || (there && before.empty())) ? file.size : begunPart(kFolder + file.name + ".part", file.size);
            progress.done += got * kCopy;
            room += file.size - got;
        }
        for (const File &film : needed.films)
        {
            const bool picture = hd.find(film.name) == nullptr;
            const uint64_t units = film.size * (picture ? kCopy : kRead);
            progress.total += units;
            if (filmThere(film))
                progress.done += units;
            else
                room += picture ? film.size : film.size / 8u;
        }
        if (const uint64_t free = freeSpace(); free < room + 64u * 1024u * 1024u)
            stop(screen, "There is not enough space on the memory card", {"The game's files need " + gigabytes(room) + ". " + gigabytes(free) + " is free.", "",
                                                                          "Make some space and start the game again."});

        progress.begun = progress.done;
        progress.since = sceKernelGetProcessTimeWide();
        progress.what = "The game";
        progress.draw();
        {
            Disc disc(image);
            const auto copyGameFile = [&](const File &file) {
                const std::string path = kFolder + file.name, part = path + ".part";
                uint64_t size = 0u;
                if (exists(path, &size) && (size == file.size || (there && before.empty())))
                    return;
                for (size_t slash = file.name.find('/'); slash != std::string::npos; slash = file.name.find('/', slash + 1u))
                    sceIoMkdir((kFolder + file.name.substr(0u, slash)).c_str(), 0777);
                const uint64_t from = begunPart(part, file.size);
                const SceUID out = sceIoOpen(part.c_str(), SCE_O_WRONLY | SCE_O_CREAT | (from ? 0 : SCE_O_TRUNC), 0777);
                bool readable = true, written = out >= 0 && sceIoLseek(out, static_cast<SceOff>(from), SCE_SEEK_SET) == static_cast<SceOff>(from);
                for (uint64_t at = from; readable && written && at < file.size;)
                {
                    const uint32_t step = static_cast<uint32_t>(std::min<uint64_t>(buffer.size(), file.size - at));
                    readable = disc.read(file.at + at, buffer.data(), step);
                    for (uint32_t put = 0u; readable && written && put < step;)
                    {
                        const int wrote = sceIoWrite(out, buffer.data() + put, step - put);
                        written = wrote > 0;
                        put += written ? static_cast<uint32_t>(wrote) : 0u;
                    }
                    at += step;
                    progress.add(step * kCopy);
                }
                if (out >= 0 && sceIoClose(out) < 0)
                    written = false;
                if (!readable)
                    unreadable(screen);
                if (written)
                {
                    sceIoRemove(path.c_str());
                    written = sceIoRename(part.c_str(), path.c_str()) >= 0 && exists(path, &size) && size == file.size;
                }
                if (!written)
                    unwritable(screen);
            };
            const auto program = std::find_if(needed.game.begin(), needed.game.end(), [](const File &f) { return f.name == "SLUS_216.21"; });
            for (auto file = needed.game.begin(); file != needed.game.end(); ++file)
                if (file != program)
                    copyGameFile(*file);

            progress.what = "The cutscenes";
            progress.draw();
            for (const File &file : needed.subtitles)
            {
                uint64_t size = 0u;
                if ((exists(films + file.name, &size) && size == file.size) || file.size > buffer.size())
                    continue;
                if (!disc.read(file.at, buffer.data(), static_cast<uint32_t>(file.size)))
                    unreadable(screen);
                Output out(films + file.name);
                out.write(buffer.data(), file.size);
                if (!out.finish())
                    unwritable(screen);
            }
            for (const File &film : needed.films)
            {
                if (filmThere(film))
                    continue;
                const p3fes_disc_films::PackEntry *entry = hd.find(film.name);
                const bool counted = entry == nullptr;
                Output sound(films + film.name + ".adx");
                std::unique_ptr<Output> picture;
                FilmParts parts;
                bool decided = false;
                for (uint64_t at = 0u; at < film.size;)
                {
                    const uint32_t step = static_cast<uint32_t>(std::min<uint64_t>(buffer.size(), film.size - at));
                    if (!disc.read(film.at + at, buffer.data(), step))
                        unreadable(screen);
                    parts.feed(buffer.data(), step);
                    at += step;
                    if (!decided)
                    {
                        // The HD picture is for the film of the USA disc. One of another length is another film: it keeps its own picture.
                        const std::vector<uint8_t> &head = parts.sound;
                        const uint32_t samples = head.size() >= 16u ? head[12] << 24 | head[13] << 16 | head[14] << 8 | head[15] : 0u;
                        if (entry && samples && std::max(samples, entry->samples) - std::min(samples, entry->samples) > 48000u / 4u)
                        {
                            std::fprintf(stderr, "[install] %s has another length: %u samples, not %u\n", film.name.c_str(), static_cast<unsigned>(samples), static_cast<unsigned>(entry->samples));
                            entry = nullptr;
                        }
                        if (!entry)
                            picture = std::make_unique<Output>(films + film.name + ".m1v");
                        decided = true;
                    }
                    sound.write(parts.sound.data(), parts.sound.size());
                    if (picture)
                        picture->write(parts.picture.data(), parts.picture.size());
                    parts.sound.clear();
                    parts.picture.clear();
                    if (!sound.good() || (picture && !picture->good()))
                        unwritable(screen);
                    progress.add(step * (counted ? kCopy : kRead));
                }
                if ((picture && !picture->finish()) || !sound.finish()) // the sound last: with it the film counts as done
                    unwritable(screen);
            }
            // complete() uses the program as the last sign that the install is ready.
            progress.what = "The game";
            copyGameFile(*program);
        }
        writeSettings();
        const std::string marker = needed.mark + "\n" + std::to_string(changed) + " changed functions\n";
        Output record(kInstalled);
        record.write(reinterpret_cast<const uint8_t *>(marker.data()), marker.size());
        if (!record.finish())
            unwritable(screen);
        uint64_t size = 0u;
        exists(image, &size);
        page(screen, "The game is installed", {"The disc image is no longer needed.", "", "Press X to start the game.", "Press TRIANGLE to delete the disc image first. That frees " + gigabytes(size) + "."});
        if (waitButton(SCE_CTRL_CROSS | SCE_CTRL_TRIANGLE) == SCE_CTRL_TRIANGLE)
            sceIoRemove(image.c_str());
        page(screen, "Starting", {});
        // The game begins afresh, with all of the graphics memory. Should that be refused, it goes on from here, and this picture stays until
        // the game shows its first one: taking its memory away while it is on the screen is not safe.
        screen.finish();
        sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
        sceKernelDelayThread(200 * 1000);
    }
}
