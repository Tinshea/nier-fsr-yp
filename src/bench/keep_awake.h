// Keeps the display on while a benchmark runs. Nobody touches the PC during a run, so Windows reaches its "turn off the
// display" delay: dimming, switching off and waking up each block Present for 150 to 800 ms (notes/bench/b4.md, "Freezes
// while the screen goes to sleep"). A power request changes no setting and ends with the object or the process.
#pragma once

#include <windows.h>

namespace bench {

class KeepAwake {
public:
    KeepAwake() {
        wchar_t reason[] = L"NieR FSR benchmark running";
        REASON_CONTEXT context{};
        context.Version = POWER_REQUEST_CONTEXT_VERSION;
        context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        context.Reason.SimpleReasonString = reason;
        request_ = PowerCreateRequest(&context);
        active_ = request_ != INVALID_HANDLE_VALUE && PowerSetRequest(request_, PowerRequestDisplayRequired);
    }
    ~KeepAwake() {
        if (active_) PowerClearRequest(request_, PowerRequestDisplayRequired);
        if (request_ != INVALID_HANDLE_VALUE) CloseHandle(request_);
    }
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;

    bool active() const { return active_; }

private:
    HANDLE request_ = INVALID_HANDLE_VALUE;
    bool active_ = false;
};

}  // namespace bench
