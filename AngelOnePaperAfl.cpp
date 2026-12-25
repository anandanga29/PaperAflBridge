// Companion AFL-only DLL for AmiBroker. Uses your existing licensed ADK Plugin.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <tchar.h>
#include "Plugin.h"
#include "PaperSignalRelay.h"
#include <memory>
#include <mutex>

namespace {
    std::mutex relayMutex;
    std::unique_ptr<paper_signal::Relay> relay;
    char submitName[] = "PaperSubmitSignal";

    AmiVar Result(float value) noexcept {
        AmiVar result{};
        result.type = VAR_FLOAT;
        result.val = value;
        return result;
    }
    // ADK expects strings first, then scalar floats. 1 = locally queued only.
    AmiVar SubmitSignal(int n, AmiVar* args) {
        try {
            if (n != 7 || !args) return Result(0);
            for (int i=0;i<5;++i)
                if (args[i].type != VAR_STRING || !args[i].string) return Result(0);
            if (args[5].type != VAR_FLOAT || args[6].type != VAR_FLOAT) return Result(0);
            paper_signal::Signal request{
                args[0].string, args[1].string, args[2].string, args[3].string,
                args[4].string, args[5].val, args[6].val };
            std::lock_guard<std::mutex> lock(relayMutex);
            return Result(relay && relay->Enqueue(request) ? 1.0f : 0.0f);
        } catch (...) { return Result(0); }
    }
}
FunctionTag gFunctionTable[] = {
    { submitName, { &SubmitSignal, 0, 5, 2, 0, nullptr } }
};
int gFunctionTableSize = static_cast<int>(sizeof(gFunctionTable)/sizeof(gFunctionTable[0]));

// No raw AFL array or host memory allocation is needed.
PLUGINAPI int SetSiteInterface(struct SiteInterface* site) { return site ? 1 : 0; }

PLUGINAPI int GetPluginInfo(struct PluginInfo* info) {
    if (!info) return 0;
    static const PluginInfo description = {
        sizeof(PluginInfo), PLUGIN_TYPE_AFL, 10002, PIDCODE('P', 'D', 'S', '1'),
        "AngelOne PaperDesk AFL Signal Bridge", "Independent Developer", 0, 640000
    };
    *info = description;
    return 1;
}
PLUGINAPI int GetFunctionTable(FunctionTag** table) {
    if (!table) return 0;
    *table = gFunctionTable;
    return gFunctionTableSize;
}
PLUGINAPI int Init(void) {
    try {
        std::lock_guard<std::mutex> lock(relayMutex);
        if (!relay) relay = std::make_unique<paper_signal::Relay>(
            [](const std::string& message) {
                OutputDebugStringA(("[AngelOnePaperAfl] " + message + "\r\n").c_str());
            });
        return 1;
    } catch (...) { return 0; }
}
PLUGINAPI int Release(void) {
    std::unique_ptr<paper_signal::Relay> old;
    {
        std::lock_guard<std::mutex> lock(relayMutex);
        old = std::move(relay);
    }
    if (old) old->Stop();
    return 1;
}
