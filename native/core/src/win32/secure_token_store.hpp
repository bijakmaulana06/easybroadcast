#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

#include "../crypto.hpp"

namespace eb::win32 {

struct SessionInfo {
    std::string sessionId;
    Bytes32 secret{};
    std::string pipeName;  ///< UTF-8 `\\.\pipe\...`
    std::int64_t createdAtMs = 0;
};

/// Owns the per-run directory and the `ipc-session.json` token file.
///
/// - The directory and file get a protected DACL (SYSTEM + current user only).
/// - Reparse points (symlinks / junctions) are rejected on the directory and the token file.
/// - The directory must be owned by the current user, Administrators or SYSTEM.
/// - The token is written atomically (temp file + MoveFileExW) and zeroed + deleted on removal.
class SecureTokenStore {
public:
    explicit SecureTokenStore(std::filesystem::path runDir);
    ~SecureTokenStore();
    SecureTokenStore(const SecureTokenStore&) = delete;
    SecureTokenStore& operator=(const SecureTokenStore&) = delete;

    /// `%LOCALAPPDATA%\EasyBroadcast\run`. Throws if LOCALAPPDATA is unset.
    static std::filesystem::path defaultRunDir();

    /// Creates / validates / secures the run directory. Throws std::runtime_error.
    void prepareDirectory();

    /// Fresh sessionId + 256-bit secret from the OS CSPRNG (not persisted).
    static SessionInfo generateSession(const std::string& pipeName);

    /// Atomically writes ipc-session.json. Throws std::runtime_error.
    void publish(const SessionInfo& info);

    /// Overwrites the token with zeros and deletes it. Safe to call repeatedly.
    void removeSecure() noexcept;

    std::filesystem::path tokenPath() const { return runDir_ / "ipc-session.json"; }
    const std::filesystem::path& runDir() const { return runDir_; }

private:
    std::filesystem::path runDir_;
    std::wstring userSid_;
    bool published_ = false;
};

}  // namespace eb::win32
