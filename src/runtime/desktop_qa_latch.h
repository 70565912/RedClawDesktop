#pragma once

#if defined(_WIN32) && defined(_DEBUG)
#include <windows.h>
#include <string_view>
#endif

namespace redclaw::runtime {

// Owned by one test process. Only the local Debug fixture can arm this
// read-only latch. A configured but missing event never authorizes injection.
// Construct before registering callbacks and close after they have drained.
class DesktopQaLatch final {
public:
    DesktopQaLatch() {
#if defined(_WIN32) && defined(_DEBUG)
        wchar_t name[96]{};
        const auto length = GetEnvironmentVariableW(L"REDCLAW_QA_DESKTOP_LATCH", name, 96);
        configured_ = length != 0;
        if (length > 0 && length < 96 && std::wstring_view(name).starts_with(L"Local\\RedClaw.CloudFixture.")) {
            event_ = OpenEventW(SYNCHRONIZE, FALSE, name);
        }
#endif
    }

    DesktopQaLatch(const DesktopQaLatch&) = delete;
    DesktopQaLatch& operator=(const DesktopQaLatch&) = delete;

    ~DesktopQaLatch() {
#if defined(_WIN32) && defined(_DEBUG)
        if (event_) {
            CloseHandle(event_);
        }
#endif
    }

    [[nodiscard]] bool configured() const { return configured_; }

    [[nodiscard]] bool active() const {
#if defined(_WIN32) && defined(_DEBUG)
        return event_ && WaitForSingleObject(event_, 0) == WAIT_OBJECT_0;
#else
        return false;
#endif
    }

private:
    bool configured_ = false;
#if defined(_WIN32) && defined(_DEBUG)
    HANDLE event_ = nullptr;
#endif
};

}  // namespace redclaw::runtime
