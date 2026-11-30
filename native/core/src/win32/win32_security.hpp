#pragma once
#include <windows.h>
#include <aclapi.h>

#include <filesystem>
#include <string>
#include <vector>

namespace eb::win32 {

/// String SID (e.g. "S-1-5-21-...") of the user owning the current process token.
/// Throws std::runtime_error on failure.
std::wstring currentUserSidString();

/// Protected DACLs that grant access ONLY to SYSTEM and the given user SID.
std::wstring pipeSddl(const std::wstring& userSid);       ///< D:P(A;;GA;;;SY)(A;;GA;;;<sid>)
std::wstring directorySddl(const std::wstring& userSid);  ///< D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;<sid>)
std::wstring fileSddl(const std::wstring& userSid);       ///< D:P(A;;FA;;;SY)(A;;FA;;;<sid>)

/// RAII SECURITY_ATTRIBUTES built from an SDDL string. Throws std::runtime_error on failure.
class SecurityAttributes {
public:
    explicit SecurityAttributes(const std::wstring& sddl);
    ~SecurityAttributes();
    SecurityAttributes(const SecurityAttributes&) = delete;
    SecurityAttributes& operator=(const SecurityAttributes&) = delete;
    SECURITY_ATTRIBUTES* get() { return &sa_; }
    PSECURITY_DESCRIPTOR descriptor() const { return sa_.lpSecurityDescriptor; }

private:
    SECURITY_ATTRIBUTES sa_{};
};

struct DaclInfo {
    bool ok = false;
    std::string error;
    bool protectedDacl = false;                ///< SE_DACL_PROTECTED (no inherited ACEs)
    std::vector<std::wstring> allowedSids;     ///< SIDs of ACCESS_ALLOWED ACEs
    std::size_t deniedAceCount = 0;
    std::size_t otherAceCount = 0;
    std::size_t aceCount = 0;
};

DaclInfo inspectHandleDacl(HANDLE handle, SE_OBJECT_TYPE type = SE_KERNEL_OBJECT);
DaclInfo inspectPathDacl(const std::filesystem::path& path);

/// True when the path exists and carries FILE_ATTRIBUTE_REPARSE_POINT (symlink / junction).
bool isReparsePoint(const std::filesystem::path& path);

/// True when owner is the current user, BUILTIN\Administrators or SYSTEM.
bool isOwnerTrusted(const std::filesystem::path& path, const std::wstring& userSid);

/// Applies a protected DACL (SYSTEM + user) to an existing path.
void applyProtectedDacl(const std::filesystem::path& path, const std::wstring& sddl);

}  // namespace eb::win32
