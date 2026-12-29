#pragma once
// Vita: the first start after version 1.0.0, which was an app of its own (see ps2_takeover.h). Takes its HD files over and deletes its bubble.
#include "game_overrides/p3fes_disc_films.h"
#include "ps2_takeover.h"
#include "ps2_vita_install.h"

#include <psp2/promoterutil.h>
#include <psp2/sysmodule.h>

namespace ps2x_vita_takeover
{
constexpr const char *kOldApp = "P3FES0099";

inline int deleteOldApp()
{
    // The system's installer lives in two modules that games usually do not load.
    uint32_t paf[6] = {0x180000u, ~0u, ~0u, 1u, ~0u, ~0u};
    int started = -1;
    SceSysmoduleOpt option{};
    option.flags = sizeof(option);
    option.result = &started;
    option.unused[0] = option.unused[1] = -1;
    int result = sceSysmoduleLoadModuleInternalWithArg(SCE_SYSMODULE_INTERNAL_PAF, sizeof(paf), paf, &option);
    if (result >= 0)
        result = sceSysmoduleLoadModuleInternal(SCE_SYSMODULE_INTERNAL_PROMOTER_UTIL);
    if (result < 0)
        return result;
    if ((result = scePromoterUtilityInit()) >= 0)
    {
        if ((result = scePromoterUtilityDeletePkg(kOldApp)) >= 0)
        {
            int state = 1;
            for (int waited = 0; waited < 600 && state != 0; ++waited) // a minute at most
            {
                sceKernelDelayThread(100u * 1000u);
                if (const int asked = scePromoterUtilityGetState(&state); asked < 0)
                {
                    result = asked;
                    break;
                }
            }
            int answer = 0;
            if (result >= 0 && (result = scePromoterUtilityGetResult(&answer)) >= 0)
                result = answer;
        }
        scePromoterUtilityExit();
    }
    sceSysmoduleUnloadModuleInternal(SCE_SYSMODULE_INTERNAL_PROMOTER_UTIL);
    return result;
}

inline void run()
{
    char self[256] = "";
    sceAppMgrAppParamGetString(0, 12, self, sizeof(self));
    const std::string app = std::string("ux0:app/") + kOldApp + "/", data = ps2x_vita_install::kFolder;
    if (std::string(self) == kOldApp || !ps2x_vita_install::exists(app + "eboot.bin"))
        return;
    ps2x_vita_install::Screen screen;
    if (!screen.open())
        return;
    ps2x_vita_install::page(screen, "Taking over your earlier version", {"The HD art and the cutscenes move to their new place.", "Your saves stay where they are.", "", "This takes a moment. Please do not close the game."});
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir("ux0:data/p3fes", 0777);
    ps2x_takeover::Files files;
    files.list = [](const std::string &folder) {
        std::vector<std::string> names;
        if (const SceUID dir = sceIoDopen(folder.c_str()); dir >= 0)
        {
            for (SceIoDirent entry{}; sceIoDread(dir, &entry) > 0; entry = {})
                if (!SCE_S_ISDIR(entry.d_stat.st_mode))
                    names.push_back(entry.d_name);
            sceIoDclose(dir);
        }
        return names;
    };
    files.size = [](const std::string &path, uint64_t &size) { return ps2x_vita_install::exists(path, &size); };
    int error = 0;
    files.move = [&](const std::string &from, const std::string &to) {
        const int result = sceIoRename(from.c_str(), to.c_str());
        if (result < 0)
            error = result;
        return result >= 0;
    };
    files.makeFolder = [](const std::string &folder) { sceIoMkdir(folder.c_str(), 0777); };
    unsigned moved = 0u;
    const bool good = ps2x_takeover::run(files, app, data, !p3fes_disc_films::packPath(data.c_str(), "P3FA").empty(),
                                         !p3fes_disc_films::packPath(data.c_str(), "P3FC").empty(), &moved);
    int deleted = 0;
    if (good)
    {
        ps2x_vita_install::page(screen, "Taking over your earlier version", {"The files are in their new place.", "", "The old bubble is being removed."});
        deleted = deleteOldApp();
    }
    if (FILE *log = std::fopen("ux0:data/p3fes/update.log", "w"))
    {
        std::fprintf(log, "%u files moved, %s (%08X), old app: %08X\n", moved, good ? "all there" : "NOT all", static_cast<unsigned>(error), static_cast<unsigned>(deleted));
        std::fclose(log);
    }
    if (!good || deleted < 0)
    {
        ps2x_vita_install::page(screen, good ? "The old bubble could not be removed" : "Not everything could be moved",
                                {good ? "Everything was taken over. You can delete the old bubble yourself." : "Please keep the old bubble: it still holds HD art or cutscenes.",
                                 "The game works in both cases.", "", "Press X to go on."});
        ps2x_vita_install::waitButton(SCE_CTRL_CROSS | SCE_CTRL_CIRCLE);
    }
    ps2x_vita_install::page(screen, "Starting", {});
    screen.finish();
    if (good && deleted >= 0) // afresh, without the installer's modules in memory
        sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
}
}
