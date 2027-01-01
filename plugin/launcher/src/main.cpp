// Plugin Aroma : quand le navigateur Internet de la Wii U demarre, ouvre wwwiiu a sa place.
// Maintenir ZL pendant le lancement garde le navigateur d'origine.
#include <coreinit/dynload.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <vpad/input.h>
#include <wups.h>

WUPS_PLUGIN_NAME("wwwiiu launcher");
WUPS_PLUGIN_DESCRIPTION("Opens wwwiiu instead of the Internet Browser (hold ZL to keep the original)");
WUPS_PLUGIN_VERSION("0.1");
WUPS_PLUGIN_AUTHOR("Claude");
WUPS_PLUGIN_LICENSE("BSD");

// navigateur Internet : Japon, Amerique, Europe
static bool isBrowser(uint64_t title) {
    return title == 0x000500301001200Aull || title == 0x000500301001210Aull || title == 0x000500301001220Aull;
}

static bool keepOriginal() {
    for (int i = 0; i < 10; i++) { // le GamePad ne repond pas toujours tout de suite
        VPADStatus pad;
        VPADReadError error = VPAD_READ_NO_SAMPLES;
        if (VPADRead(VPAD_CHAN_0, &pad, 1, &error) > 0 && error == VPAD_READ_SUCCESS) return pad.hold & VPAD_BUTTON_ZL;
        OSSleepTicks(OSMillisecondsToTicks(20));
    }
    return false;
}

ON_APPLICATION_START() {
    if (!isBrowser(OSGetTitleID()) || keepOriginal()) return;
    OSDynLoad_Module module = nullptr;
    if (OSDynLoad_Acquire("homebrew_rpx_loader", &module) != OS_DYNLOAD_OK) return;
    int32_t (*launch)(const char *) = nullptr;
    if (OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "RL_LaunchHomebrew", (void **) &launch) != OS_DYNLOAD_OK) return;
    // si wwwiiu n'est a aucun de ces endroits, le navigateur d'origine s'ouvre normalement
    if (launch("wiiu/apps/wwwiiu.wuhb") != 0) launch("wiiu/apps/wwwiiu/wwwiiu.wuhb");
}
