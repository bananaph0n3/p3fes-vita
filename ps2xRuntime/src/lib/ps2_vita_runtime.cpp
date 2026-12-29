#if defined(PLATFORM_VITA)

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include "ps2_vita_install.h"
#include "ps2_vita_saves.h"
#include "ps2_vita_takeover.h"
#include <psp2/kernel/threadmgr.h>

void ps2SetMeasuring(bool on); // ps2_runtime.cpp

// Vita launchers do not supply a shell environment. Read the same runtime
// switches used on desktop before any of their function-local caches initialize.
// This also lets Vita3K boot tests change diagnostics without relinking the game.
namespace
{
// ux0:data/p3fes/bot/log/<name>-<n>.log, the first number that is free
std::string freeBotLog(const char *name)
{
    sceIoMkdir("ux0:data/p3fes/bot", 0777);
    sceIoMkdir("ux0:data/p3fes/bot/log", 0777);
    std::string path;
    SceIoStat stat;
    for (int n = 1; n < 1000; ++n)
    {
        path = "ux0:data/p3fes/bot/log/" + std::string(name) + "-" + std::to_string(n) + ".log";
        if (sceIoGetstat(path.c_str(), &stat) < 0)
            break;
    }
    return path;
}
char g_stdoutBuffer[64 * 1024];
char g_stderrBuffer[256 * 1024];
std::mutex g_logMutex;
std::string g_answerLog;
// The bot's log goes on in another file while every thread writes lines. freopen() closed the stream under a line that was being
// written: a crash at floor 125 of The Answer. So the streams stay as they are, and only where their bytes go changes.
std::mutex g_logFileMutex;
SceUID g_logFile = -1;
_READ_WRITE_RETURN_TYPE writeLog(struct _reent *, void *, const char *data, _READ_WRITE_BUFSIZE_TYPE size)
{
    std::lock_guard<std::mutex> lock(g_logFileMutex);
    if (g_logFile >= 0)
        sceIoWrite(g_logFile, data, static_cast<SceSize>(size));
    return size; // a full card must not stop the game
}
void switchLog(const char *path)
{
    const SceUID file = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (file < 0)
        return; // goes on in the old one
    {
        std::lock_guard<std::mutex> lock(g_logFileMutex);
        if (g_logFile >= 0)
            sceIoClose(g_logFile);
        g_logFile = file;
    }
    stdout->_write = writeLog;
    stderr->_write = writeLog;
}
// Only at the start, before there are other threads
void openLog(const char *path)
{
    std::freopen(path, "a", stdout);
    std::freopen(path, "a", stderr);
    std::setvbuf(stdout, g_stdoutBuffer, _IOFBF, sizeof(g_stdoutBuffer));
    std::setvbuf(stderr, g_stderrBuffer, _IOFBF, sizeof(g_stderrBuffer));
}
}

void ps2xVitaPruneBotFiles(const std::string &folder, const char *suffix, size_t keep)
{
    const SceUID dir = sceIoDopen(folder.c_str());
    if (dir < 0)
        return;
    std::vector<std::string> files;
    for (SceIoDirent entry{}; sceIoDread(dir, &entry) > 0; entry = {})
    {
        const std::string name = entry.d_name;
        if (name.rfind("answer-", 0u) == 0u && name.size() > std::strlen(suffix) &&
            name.compare(name.size() - std::strlen(suffix), std::strlen(suffix), suffix) == 0)
            files.push_back(name);
    }
    sceIoDclose(dir);
    std::sort(files.begin(), files.end());
    for (size_t i = 0u; i + keep < files.size(); ++i)
        sceIoRemove((folder + "/" + files[i]).c_str());
}

std::string ps2xVitaAnswerLog(bool rotate)
{
    if (rotate)
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        const std::string folder = "ux0:data/p3fes/bot/log";
        sceIoMkdir("ux0:data/p3fes/bot", 0777);
        sceIoMkdir(folder.c_str(), 0777);
        char prefix[32];
        std::snprintf(prefix, sizeof(prefix), "answer-%012llu", static_cast<unsigned long long>(std::time(nullptr)));
        const bool alreadyOpen = !g_answerLog.empty();
        g_answerLog = freeBotLog(prefix);
        if (alreadyOpen)
            switchLog(g_answerLog.c_str());
        else if (FILE *file = std::fopen(g_answerLog.c_str(), "a"))
            std::fclose(file);
        ps2xVitaPruneBotFiles(folder, ".log", 40u);
    }
    return g_answerLog.substr(g_answerLog.find_last_of('/') + 1u);
}

// The story bot's log goes on in a file of its own for every day, so that finished days can be fetched while it plays.
void ps2xVitaBotLog(int day)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    char name[16];
    std::snprintf(name, sizeof(name), "day%03d", day);
    switchLog(freeBotLog(name).c_str());
}

static void configure()
{
    ps2x_vita_takeover::run(); // the first start after version 1.0.0
    ps2x_vita_install::run(); // the first start: the game's files from the disc image
    if (FILE *config = std::fopen("ux0:data/p3fes/runtime.cfg", "r"))
    {
        char line[2048];
        while (std::fgets(line, sizeof(line), config))
        {
            // Ignore an overlong entry rather than applying its truncated value.
            if (!std::strchr(line, '\n') && !std::feof(config))
            {
                int ch;
                while ((ch = std::fgetc(config)) != '\n' && ch != EOF) {}
                continue;
            }
            auto trim = [](char *text) {
                text += std::strspn(text, " \t\r\n");
                size_t length = std::strlen(text);
                while (length && std::strchr(" \t\r\n", text[length - 1]))
                    text[--length] = '\0';
                return text;
            };
            char *key = trim(line);
            if (*key == '#' || *key == '\0')
                continue;
            char *equals = std::strchr(key, '=');
            if (!equals)
                continue;
            *equals = '\0';
            key = trim(key);
            char *value = trim(equals + 1);
            if ((std::strncmp(key, "PS2X_", 5) == 0 || std::strncmp(key, "P3FES_", 6) == 0) &&
                std::strspn(key, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::strlen(key))
                setenv(key, value, 1);
        }
        std::fclose(config);
        // Measuring costs time in every frame: it is off, whatever lines are left from an earlier test, unless PS2X_MEASURE=1 asks for it.
        if (const char *measure = std::getenv("PS2X_MEASURE"); measure && *measure == '1')
            ps2SetMeasuring(true);
        else
            for (const char *name : {"PS2X_EE_SAMPLE", "PS2X_EE_SAMPLE_FRAMES", "PS2X_FRAME_HIST", "PS2X_FRAME_LIST", "PS2X_PERF_DIAG", "PS2X_PERF_FRAME_PC",
                                     "PS2X_IOP_THREAD_DIAG", "PS2X_DISPATCH_AB", "PS2X_EE_CYCLE_STATS", "P3FES_RESOURCE_DIAG", "P3FES_PRESENT_STATS",
                                     "P3FES_GPU_TIME", "P3FES_FN_PROF", "P3FES_RW_HOOK_DIAG"})
                unsetenv(name);
    }
    // One start only: the story bot plays (test menu, or whoever put the file there), with its own memory card and logs.
    // Whatever goes wrong, the next start from the home screen is the user's own game again.
    const int session = [] { // "2": the list of saves, "3": The Answer
        FILE *file = std::fopen("ux0:data/p3fes/bot/start.txt", "r");
        const int first = file ? std::fgetc(file) : EOF;
        if (file)
            std::fclose(file);
        return first == '2' ? 2 : first == '3' ? 3 : 1;
    }();
    if (std::remove("ux0:data/p3fes/bot/start.txt") == 0)
    {
        if (session == 2)
            setenv("P3FES_BOT_STOPS", "1", 1);
        setenv("P3FES_BOT_SESSION", "1", 1);
        setenv("P3FES_WARP_LIVE", "1", 1);
        setenv("P3FES_WARP_LOG", "1", 1);
        setenv("PS2X_MEMCARD1", session == 3 ? "ux0:data/p3fes/bot/Answer.ps2" :
                                  session == 2 ? "ux0:data/p3fes/bot/Stop.ps2" : "ux0:data/p3fes/bot/Mcd001.ps2", 1);
        if (session == 3)
        {
            setenv("P3FES_ANSWER_BOT", "1", 1);
            unsetenv("PS2X_PAD_SCRIPT");
            ps2xVitaAnswerLog(true);
            setenv("PS2X_LOG_FILE", g_answerLog.c_str(), 1);
        }
        else
        {
            setenv("PS2X_LOG_FILE", freeBotLog("start").c_str(), 1);
            // From the title to the saved game, in tenths of a second since the first pad poll.
            std::string presses;
            const auto press = [&](int tenths, const char *button) {
                presses += (presses.empty() ? "" : ",") + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + ":" + button + ":0.2";
            };
            for (int at = 40; at < 940; at += 25)
            {
                press(at, "START");
                press(at + 12, "CROSS");
            }
            setenv("PS2X_PAD_SCRIPT", presses.c_str(), 1);
        }
    }
    if (const char *path = std::getenv("PS2X_LOG_FILE"); path && *path)
    {
        FILE *log = std::fopen(path, "w");
        if (!log)
            return;
        std::fclose(log);
        openLog(path);
        // A line-buffered log writes to the memory card on every line, on the thread that prints:
        // 20-60 ms each time on the console. The render thread's 5-second status lines alone held
        // a frame on screen for four or more refreshes every few seconds. Buffer the log in memory
        // and let a low-priority thread write it out once a second instead. PS2X_LOG_SYNC=1 keeps
        // the old behaviour (every line on disk at once, e.g. when chasing a crash).
        const char *sync = std::getenv("PS2X_LOG_SYNC");
        if (sync && *sync == '1')
        {
            std::setvbuf(stdout, nullptr, _IOLBF, 0);
            std::setvbuf(stderr, nullptr, _IOLBF, 0);
        }
        else
        {
            std::thread([] {
                sceKernelChangeThreadPriority(sceKernelGetThreadId(), 180);
                sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), 0x10000); // core 0: not the game's
                for (;;)
                {
                    sceKernelDelayThread(1000 * 1000);
                    std::lock_guard<std::mutex> lock(g_logMutex);
                    std::fflush(stdout);
                    std::fflush(stderr);
                }
            }).detach();
        }
    }
}

void ps2xVitaConfigure()
{
    configure();
    if (!std::getenv("PS2X_MEMCARD1")) // the player's own card, not the bot's or one from runtime.cfg
        ps2x_vita_saves::start();
}

// Heap sizes must live in a native object as well(bc of LTO).
// the newlib malloc/new arena (PS2 guest RAM 32MB + GS + buffers live here).
// Reused from Celosia's Vita memory setup: its recompiled PS2 runtime needed
// substantially more than 96 MB once guest RAM, GS state and renderer buffers
// were live together. Keep enough headroom for the same workload here.
extern "C" unsigned int _newlib_heap_size_user = 176u * 1024u * 1024u;
extern "C" unsigned int sceLibcHeapSize = 8u * 1024u * 1024u;
// Recompiled guest code can nest native C++ calls deeply. Give both the main
// thread and native pthreads substantially more headroom than VitaSDK's small
// defaults; the runtime has several C++/renderer call chains that are unsafe on
// a 32 KiB pthread stack.
extern "C" unsigned int sceUserMainThreadStackSize = 16u * 1024u * 1024u;
extern "C" unsigned int _pthread_stack_default_user = 256u * 1024u;

// Celosia's host shim calls this optional runtime hook once every few seconds.
// Persona 3 does not yet have Celosia's emergency-heap controller, so keep the
// ABI and make the stock path a no-op rather than leaving an unresolved symbol.
extern "C" void ps2x_vita_heap_tick(double, size_t)
{
}

namespace
{
    void ttyPuts(const char *text)
    {
        if (text)
        {
            std::fputs(text, stdout); // Vita TTY (capturable via PrincessLog etc.)
        }
    }
}

// Overrides raylib's debugnet transport with TTY output.
extern "C"
{
    int debugNetInit(const char *, int, int)
    {
        return 0;
    }

    void debugNetFinish(void)
    {
    }

    int debugNetUDPSend(const char *text)
    {
        ttyPuts(text);
        return 0;
    }

    int debugNetUDPPrintf(const char *fmt, ...)
    {
        char line[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(line, sizeof(line), fmt, args);
        va_end(args);
        ttyPuts(line);
        return 0;
    }

    int debugNetPrintf(int level, const char *fmt, ...)
    {
        (void)level;
        char line[512];
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(line, sizeof(line), fmt, args);
        va_end(args);
        ttyPuts(line);
        return 0;
    }
}

#endif // PLATFORM_VITA

// vita-elf-create appends its SCE data after the code segment and needs ~5 KB before the data segment, which the
// linker places at the next 1 MiB boundary. When the code ends within 5 KB of that boundary the conversion aborts
// ("Cannot allocate ... bytes for SCE data at end of segment 0"). This read-only pad moved the end of the code past
// the boundary the day that happened; change its size (or remove it) if the message comes back.
extern "C" __attribute__((used)) const char g_ps2xLayoutPad[16384] = {1};
