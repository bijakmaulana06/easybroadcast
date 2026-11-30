#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <string>

#include "crypto.hpp"
#include "test_util.hpp"
#include "win32/named_pipe_server.hpp"
#include "win32/secure_token_store.hpp"
#include "win32/win32_security.hpp"

using namespace eb::win32;
namespace fs = std::filesystem;

static bool hasSid(const DaclInfo& info, const std::wstring& sid) {
    return std::find(info.allowedSids.begin(), info.allowedSids.end(), sid) != info.allowedSids.end();
}

static void assertProtectedUserAndSystemOnly(const DaclInfo& info, const std::wstring& userSid) {
    EB_CHECK(info.ok);
    EB_CHECK(info.protectedDacl);
    EB_CHECK_EQ(info.deniedAceCount, static_cast<std::size_t>(0));
    EB_CHECK_EQ(info.otherAceCount, static_cast<std::size_t>(0));
    EB_CHECK_EQ(info.aceCount, static_cast<std::size_t>(2));
    EB_CHECK_EQ(info.allowedSids.size(), static_cast<std::size_t>(2));
    EB_CHECK(hasSid(info, L"S-1-5-18"));  // NT AUTHORITY\SYSTEM
    EB_CHECK(hasSid(info, userSid));
    // Explicitly absent: Everyone (S-1-1-0), Users (S-1-5-32-545), Authenticated Users (S-1-5-11), Anonymous (S-1-5-7)
    EB_CHECK(!hasSid(info, L"S-1-1-0"));
    EB_CHECK(!hasSid(info, L"S-1-5-32-545"));
    EB_CHECK(!hasSid(info, L"S-1-5-11"));
    EB_CHECK(!hasSid(info, L"S-1-5-7"));
}

int main() {
    const std::wstring userSid = currentUserSidString();
    EB_CHECK(userSid.rfind(L"S-1-5-", 0) == 0);

    const fs::path tempRoot = fs::temp_directory_path() / ("eb-sec-test-" + eb::randomHex(6));
    const fs::path runDir = tempRoot / "run";
    fs::create_directories(tempRoot);

    // 1. Token store: protected DACL on runDir and ipc-session.json, zeroed/removed on stop
    {
        SecureTokenStore store(runDir);
        store.prepareDirectory();
        assertProtectedUserAndSystemOnly(inspectPathDacl(runDir), userSid);

        const SessionInfo sess = SecureTokenStore::generateSession("\\\\.\\pipe\\easybroadcast-test-dummy");
        store.publish(sess);
        EB_CHECK(fs::exists(store.tokenPath()));
        assertProtectedUserAndSystemOnly(inspectPathDacl(store.tokenPath()), userSid);

        store.removeSecure();
        EB_CHECK(!fs::exists(store.tokenPath()));
    }

    // 2. Junction / reparse-point run directory must be rejected
    {
        const fs::path targetDir = tempRoot / "junction-target";
        const fs::path linkDir = tempRoot / "junction-link";
        fs::create_directories(targetDir);
        const std::wstring cmd = L"cmd.exe /c mklink /J \"" + linkDir.wstring() + L"\" \"" + targetDir.wstring() + L"\" >nul";
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        std::wstring mutableCmd = cmd;
        if (CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi)) {
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (isReparsePoint(linkDir)) {
            SecureTokenStore badStore(linkDir);
            bool threw = false;
            try {
                badStore.prepareDirectory();
            } catch (const std::exception&) {
                threw = true;
            }
            EB_CHECK(threw);
        }
    }

    // 3. NamedPipeServer: protected DACL on live pipe + FILE_FLAG_FIRST_PIPE_INSTANCE blocks squatting
    {
        const std::string suffix = "sec-" + eb::randomHex(4);
        NamedPipeServerConfig cfg;
        cfg.runDir = runDir;
        cfg.schemasDir = EB_SCHEMAS_DIR;
        cfg.pipeSuffix = suffix;

        NamedPipeServer srv1(cfg);
        const eb::TransportResult r1 = srv1.start();
        EB_CHECK(r1.ok);
        EB_CHECK(fs::exists(srv1.tokenPath()));

        // Inspect kernel DACL on the live pipe object
        const std::string pipeUtf8 = srv1.pipeName();
        const std::wstring pipeW(pipeUtf8.begin(), pipeUtf8.end());
        HANDLE h = CreateFileW(pipeW.c_str(), READ_CONTROL, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        EB_CHECK(h != INVALID_HANDLE_VALUE);
        if (h != INVALID_HANDLE_VALUE) {
            assertProtectedUserAndSystemOnly(inspectHandleDacl(h, SE_KERNEL_OBJECT), userSid);
            CloseHandle(h);
        }

        // Second server on the same pipe name must fail closed
        NamedPipeServer srv2(cfg);
        const eb::TransportResult r2 = srv2.start();
        EB_CHECK(!r2.ok);

        srv1.stop();
        EB_CHECK(!fs::exists(srv1.tokenPath()));
    }

    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    EB_TEST_MAIN_END();
}
