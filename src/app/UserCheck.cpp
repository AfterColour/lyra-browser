// Lyra - "is it you?" (see UserCheck.h). Windows is asked on a thread of its own: it can take its time.
#include "app/UserCheck.h"
#include "ui/Windows.h"
#include "app/Log.h"
#include "core/Constants.h"
#include "ui/MainWindow.h"

#include <thread>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Credentials.UI.h>
#include <UserConsentVerifierInterop.h>
#pragma comment(lib, "windowsapp")

static bool s_asking = false;
static ULONGLONG s_until = 0;
static std::function<void()> s_then;

enum Answer { Refused, Verified, NotSetUp };

static Answer Ask(HWND owner, const std::wstring& why) {
#ifdef LYRA_TEST_USERCHECK
    wchar_t fake[8] = {};
    if (GetEnvironmentVariableW(L"LYRA_USERCHECK", fake, 8)) return *fake == L'y' ? Verified : Refused;
#endif
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) { }
    try {
        using namespace winrt::Windows::Security::Credentials::UI;
        using winrt::Windows::Foundation::IAsyncOperation;
        const auto there = UserConsentVerifier::CheckAvailabilityAsync().get();
        if (there == UserConsentVerifierAvailability::DeviceNotPresent || there == UserConsentVerifierAvailability::NotConfiguredForUser ||
            there == UserConsentVerifierAvailability::DisabledByPolicy) return NotSetUp;
        const auto interop = winrt::get_activation_factory<UserConsentVerifier, IUserConsentVerifierInterop>();
        IAsyncOperation<UserConsentVerificationResult> asked{ nullptr };
        const winrt::hstring text(why);
        winrt::check_hresult(interop->RequestVerificationForWindowAsync(owner, (HSTRING)winrt::get_abi(text), winrt::guid_of<IAsyncOperation<UserConsentVerificationResult>>(), winrt::put_abi(asked)));
        const auto answer = asked.get();
        if (answer != UserConsentVerificationResult::Verified) Log("user check: %d", (int)answer);
        return answer == UserConsentVerificationResult::Verified ? Verified : Refused;
    } catch (const winrt::hresult_error& e) {
        Log("user check: failed 0x%08x", (unsigned)e.code());
    } catch (...) {
        Log("user check: failed");
    }
    return Refused;
}

void ConfirmUser(HWND owner, const std::wstring& why, std::function<void()> then) {
    if (s_asking) return;
    if (GetTickCount64() < s_until) { then(); return; }
    s_asking = true;
    s_then = std::move(then);
    std::thread([owner, why] { PostMessageW(g_appWnd, WM_APP_USER_CHECK, 0, (LPARAM)Ask(owner, why)); }).detach();
}

void UserCheckDone(LPARAM lp) {
    if (!s_asking) return;
    s_asking = false;
    const auto then = std::exchange(s_then, nullptr);
    if ((Answer)lp == Refused) return;
    if ((Answer)lp == Verified) s_until = GetTickCount64() + 60000;
    if (then) then();
}
