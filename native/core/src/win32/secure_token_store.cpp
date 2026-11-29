#include "secure_token_store.hpp"

#include <windows.h>

#include <jsoncons/json.hpp>
#include <stdexcept>

#include "../clock.hpp"
#include "win32_security.hpp"

namespace eb::win32 {

namespace fs = std::filesystem;

SecureTokenStore::SecureTokenStore(fs::path runDir) : runDir_(std::move(runDir)), userSid_(currentUserSidString()) {}

SecureTokenStore::~SecureTokenStore() { removeSecure(); }

fs::path SecureTokenStore::defaultRunDir() {
    wchar_t* buf = nullptr;
    std::size_t len = 0;
    if (_wdupenv_s(&buf, &len, L"LOCALAPPDATA") != 0 || buf == nullptr) {
        throw std::runtime_error("LOCALAPPDATA is not set");
    }
    fs::path p(buf);
    free(buf);
    return p / L"EasyBroadcast" / L"run";
}

void SecureTokenStore::prepareDirectory() {
    std::error_code ec;
    const fs::path parent = runDir_.parent_path();
    if (!parent.empty() && !fs::exists(parent, ec)) {
        fs::create_directories(parent, ec);
        if (ec) {
            throw std::runtime_error("cannot create parent directory '" + parent.string() + "': " + ec.message());
        }
    }
    if (isReparsePoint(runDir_)) {
        throw std::runtime_error("run directory is a reparse point (symlink/junction): " + runDir_.string());
    }
    if (!fs::exists(runDir_, ec)) {
        SecurityAttributes sa(directorySddl(userSid_));
        if (!CreateDirectoryW(runDir_.c_str(), sa.get())) {
            throw std::runtime_error("CreateDirectoryW failed for '" + runDir_.string() +
                                     "': " + std::to_string(GetLastError()));
        }
    }
    if (!fs::is_directory(runDir_, ec)) {
        throw std::runtime_error("run path is not a directory: " + runDir_.string());
    }
    if (!isOwnerTrusted(runDir_, userSid_)) {
        throw std::runtime_error("run directory is owned by an untrusted principal: " + runDir_.string());
    }
    applyProtectedDacl(runDir_, directorySddl(userSid_));
    const DaclInfo info = inspectPathDacl(runDir_);
    if (!info.ok || !info.protectedDacl || info.aceCount != 2) {
        throw std::runtime_error("run directory DACL verification failed");
    }
}

SessionInfo SecureTokenStore::generateSession(const std::string& pipeName) {
    SessionInfo s;
    s.sessionId = randomUuidV4();
    randomBytes(s.secret.data(), s.secret.size());
    s.pipeName = pipeName;
    s.createdAtMs = systemNowMs();
    return s;
}

void SecureTokenStore::publish(const SessionInfo& info) {
    const fs::path finalPath = tokenPath();
    const fs::path tmpPath = runDir_ / "ipc-session.json.tmp";
    if (isReparsePoint(finalPath) || isReparsePoint(tmpPath)) {
        throw std::runtime_error("token path is a reparse point (symlink/junction)");
    }

    jsoncons::json j(jsoncons::json_object_arg);
    j["protocolVersion"] = "1.0";
    j["sessionId"] = info.sessionId;
    j["pipeName"] = info.pipeName;
    j["secretHex"] = toHex(info.secret);
    j["createdAtMs"] = info.createdAtMs;
    std::string body = j.to_string();

    SecurityAttributes sa(fileSddl(userSid_));
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0 /*no sharing while writing*/, sa.get(), CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("cannot create token temp file: " + std::to_string(GetLastError()));
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(h, body.data(), static_cast<DWORD>(body.size()), &written, nullptr) &&
                    written == body.size() && FlushFileBuffers(h);
    CloseHandle(h);
    secureZero(body.data(), body.size());
    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        throw std::runtime_error("cannot write token temp file");
    }
    if (!MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        DeleteFileW(tmpPath.c_str());
        throw std::runtime_error("cannot publish token file: " + std::to_string(err));
    }
    const DaclInfo dacl = inspectPathDacl(finalPath);
    if (!dacl.ok || !dacl.protectedDacl || dacl.aceCount != 2) {
        DeleteFileW(finalPath.c_str());
        throw std::runtime_error("token file DACL verification failed");
    }
    published_ = true;
}

void SecureTokenStore::removeSecure() noexcept {
    if (!published_) {
        return;
    }
    published_ = false;
    const fs::path p = tokenPath();
    try {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (1 << 16)) {
                std::string zeros(static_cast<std::size_t>(size.QuadPart), '\0');
                DWORD w = 0;
                WriteFile(h, zeros.data(), static_cast<DWORD>(zeros.size()), &w, nullptr);
                FlushFileBuffers(h);
            }
            CloseHandle(h);
        }
        DeleteFileW(p.c_str());
    } catch (...) {
    }
}

}  // namespace eb::win32
