#if defined(PLATFORM_VITA)
#include "ps2_vita_saves.h"

#include "ps2_card_sync.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include <psp2/apputil.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

extern void (*g_ps2CardWritten)(const char *path); // ps2xIOP, sio2.cpp

namespace ps2x_vita_saves
{
namespace
{
using ps2x_card_sync::Result;
using ps2x_card_sync::Side;

constexpr const char *kFolder = "ux0:data/p3fes/memcards";
constexpr const char *kCard = "ux0:data/p3fes/memcards/Mcd001.ps2";
constexpr const char *kReplaced = "ux0:data/p3fes/memcards/Mcd001-replaced.ps2";
constexpr const char *kNote = "ux0:data/p3fes/memcards/Mcd001.sync";
constexpr const char *kCopyName = "Mcd001.ps2";
constexpr const char *kCopy = "savedata0:Mcd001.ps2";

std::unique_ptr<ps2x_card_sync::Sync> g_sync;
std::mutex g_mutex;
std::condition_variable g_wake;
unsigned g_writes = 0u;
int g_error = 0; // of the last system call that failed, for the log

const char *pathOf(Side side) { return side == Side::Card ? kCard : kCopy; }

bool stat(Side side, uint32_t &size, std::string &time)
{
    SceIoStat info{};
    if (sceIoGetstat(pathOf(side), &info) < 0)
        return false;
    size = static_cast<uint32_t>(info.st_size);
    const SceDateTime &t = info.st_mtime;
    char text[40];
    std::snprintf(text, sizeof(text), "%04u%02u%02u%02u%02u%02u%06u", static_cast<unsigned>(t.year), static_cast<unsigned>(t.month), static_cast<unsigned>(t.day),
                  static_cast<unsigned>(t.hour), static_cast<unsigned>(t.minute), static_cast<unsigned>(t.second), static_cast<unsigned>(t.microsecond));
    time = text;
    return true;
}

bool transferAt(const char *path, int flags, uint32_t offset, void *data, uint32_t size, bool write)
{
    const SceUID file = sceIoOpen(path, flags, 0666);
    if (file < 0)
    {
        g_error = file;
        return false;
    }
    int done = 0;
    bool good = sceIoLseek(file, offset, SCE_SEEK_SET) == static_cast<SceOff>(offset);
    for (uint32_t at = 0u; good && at < size; at += static_cast<uint32_t>(done))
    {
        done = write ? sceIoWrite(file, static_cast<uint8_t *>(data) + at, size - at) : sceIoRead(file, static_cast<uint8_t *>(data) + at, size - at);
        good = done > 0;
    }
    if (!good)
        g_error = done;
    const int closed = sceIoClose(file);
    return good && (!write || closed >= 0);
}

bool write(Side side, uint32_t offset, const uint8_t *data, uint32_t size)
{
    if (side == Side::Card)
        return transferAt(kCard, SCE_O_WRONLY | SCE_O_CREAT, offset, const_cast<uint8_t *>(data), size, true);
    // Save data is written through the system, which only knows whole transactions.
    SceAppUtilSaveDataFile file{};
    file.filePath = kCopyName;
    file.buf = const_cast<uint8_t *>(data);
    file.bufSize = size;
    file.offset = offset;
    file.mode = SCE_APPUTIL_SAVEDATA_DATA_SAVE_MODE_FILE;
    SceSize missing = 0u;
    const int result = sceAppUtilSaveDataDataSave(nullptr, &file, 1u, nullptr, &missing);
    if (result < 0)
    {
        g_error = result;
        if (missing)
            std::fprintf(stderr, "[saves] %u KB too little room\n", static_cast<unsigned>(missing));
    }
    return result >= 0;
}

bool keep(Side side)
{
    if (side == Side::Card)
    {
        sceIoRemove(kReplaced);
        const int result = sceIoRename(kCard, kReplaced);
        g_error = result < 0 ? result : g_error;
        return result >= 0;
    }
    std::vector<uint8_t> buffer(ps2x_card_sync::kPiece);
    sceIoRemove(kReplaced);
    for (uint32_t at = 0u; at < ps2x_card_sync::kCardBytes; at += static_cast<uint32_t>(buffer.size()))
    {
        const uint32_t size = std::min<uint32_t>(ps2x_card_sync::kCardBytes - at, static_cast<uint32_t>(buffer.size()));
        if (!transferAt(kCopy, SCE_O_RDONLY, at, buffer.data(), size, false) || !transferAt(kReplaced, SCE_O_WRONLY | SCE_O_CREAT, at, buffer.data(), size, true))
            return false;
    }
    return true;
}

std::string readNote()
{
    std::string text(4096u, '\0');
    const SceUID file = sceIoOpen(kNote, SCE_O_RDONLY, 0);
    if (file < 0)
        return {};
    const int size = sceIoRead(file, text.data(), text.size());
    sceIoClose(file);
    text.resize(size > 0 ? static_cast<size_t>(size) : 0u);
    return text;
}

bool writeNote(const std::string &text)
{
    const SceUID file = sceIoOpen(kNote, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file < 0)
    {
        g_error = file;
        return false;
    }
    const bool good = sceIoWrite(file, text.data(), text.size()) == static_cast<int>(text.size());
    return sceIoClose(file) >= 0 && good;
}

void report(const char *when, Result result, SceUInt64 since)
{
    const char *what = result == Result::Nothing ? "no save yet" : result == Result::Equal ? "card and save data are equal" : result == Result::Pending ? "the save data follows in a moment" :
        result == Result::CardToCopy ? "save data brought up to date" : result == Result::CopyToCard ? "the save data was newer: taken over" : "FAILED, the card file goes on alone";
    std::fprintf(stderr, "[saves] %s: %s (%u ms", when, what, static_cast<unsigned>((sceKernelGetProcessTimeWide() - since) / 1000u));
    std::fprintf(stderr, result == Result::Failed ? ", error %08X)\n" : ")\n", static_cast<unsigned>(g_error));
}

void run()
{
    sceKernelChangeThreadPriority(sceKernelGetThreadId(), 175);
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x10000); // core 0: not the game's
    std::unique_lock<std::mutex> lock(g_mutex);
    for (unsigned done = 0u;;)
    {
        g_wake.wait(lock, [&] { return g_writes != done; });
        for (unsigned seen = done; seen != g_writes;) // a save comes in several goes
        {
            seen = g_writes;
            g_wake.wait_for(lock, std::chrono::milliseconds(1200), [&] { return g_writes != seen; });
        }
        done = g_writes;
        lock.unlock();
        const SceUInt64 since = sceKernelGetProcessTimeWide();
        report("after saving", g_sync->follow(), since);
        lock.lock();
    }
}

// On the thread that writes the card file, after every go.
void cardWritten(const char *path)
{
    if (std::strcmp(path, kCard) != 0)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_writes;
    g_wake.notify_all();
}
}

void start()
{
    const SceUInt64 since = sceKernelGetProcessTimeWide();
    SceAppUtilInitParam init{};
    SceAppUtilBootParam boot{};
    const int ready = sceAppUtilInit(&init, &boot);
    if (ready < 0) // somebody was first: that is fine too
        std::fprintf(stderr, "[saves] sceAppUtilInit %08X\n", static_cast<unsigned>(ready));
    sceIoMkdir("ux0:data/p3fes", 0777);
    sceIoMkdir(kFolder, 0777);
    ps2x_card_sync::Files files;
    files.stat = stat;
    files.read = [](Side side, uint32_t offset, uint8_t *data, uint32_t size) { return transferAt(pathOf(side), SCE_O_RDONLY, offset, data, size, false); };
    files.write = write;
    files.keep = keep;
    files.readNote = readNote;
    files.writeNote = writeNote;
    g_sync = std::make_unique<ps2x_card_sync::Sync>(std::move(files));
    const Result result = g_sync->start();
    report("start", result, since);
    g_writes = result == Result::Pending ? 1u : 0u; // the thread's first piece of work
    g_ps2CardWritten = cardWritten;
    std::thread(run).detach();
}
}
#endif
