#include "win32_security.hpp"

#include <sddl.h>

#include <stdexcept>

namespace eb::win32 {

namespace {

std::wstring sidToString(PSID sid) {
    LPWSTR s = nullptr;
    if (!ConvertSidToStringSidW(sid, &s)) {
        return L"<invalid-sid>";
    }
    std::wstring r(s);
    LocalFree(s);
    return r;
}

DaclInfo readDacl(DWORD rc, PACL dacl, PSECURITY_DESCRIPTOR sd) {
    DaclInfo info;
    if (rc != ERROR_SUCCESS) {
        info.error = "GetSecurityInfo failed: " + std::to_string(rc);
        return info;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (!GetSecurityDescriptorControl(sd, &control, &revision)) {
        info.error = "GetSecurityDescriptorControl failed";
        LocalFree(sd);
        return info;
    }
    info.protectedDacl = (control & SE_DACL_PROTECTED) != 0;
    if (dacl != nullptr) {
        ACL_SIZE_INFORMATION size{};
        if (!GetAclInformation(dacl, &size, sizeof size, AclSizeInformation)) {
            info.error = "GetAclInformation failed";
            LocalFree(sd);
            return info;
        }
        info.aceCount = size.AceCount;
        for (DWORD i = 0; i < size.AceCount; ++i) {
            LPVOID ace = nullptr;
            if (!GetAce(dacl, i, &ace)) {
                continue;
            }
            const auto* header = static_cast<const ACE_HEADER*>(ace);
            if (header->AceType == ACCESS_ALLOWED_ACE_TYPE) {
                auto* a = static_cast<ACCESS_ALLOWED_ACE*>(ace);
                info.allowedSids.push_back(sidToString(reinterpret_cast<PSID>(&a->SidStart)));
            } else if (header->AceType == ACCESS_DENIED_ACE_TYPE) {
                ++info.deniedAceCount;
            } else {
                ++info.otherAceCount;
            }
        }
    }
    LocalFree(sd);
    info.ok = true;
    return info;
}

}  // namespace

std::wstring currentUserSidString() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        throw std::runtime_error("OpenProcessToken failed: " + std::to_string(GetLastError()));
    }
    DWORD len = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &len);
    std::vector<BYTE> buf(len);
    if (len == 0 || !GetTokenInformation(token, TokenUser, buf.data(), len, &len)) {
        const DWORD err = GetLastError();
        CloseHandle(token);
        throw std::runtime_error("GetTokenInformation(TokenUser) failed: " + std::to_string(err));
    }
    CloseHandle(token);
    const auto* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
    return sidToString(tu->User.Sid);
}

std::wstring pipeSddl(const std::wstring& userSid) { return L"D:P(A;;GA;;;SY)(A;;GA;;;" + userSid + L")"; }
std::wstring directorySddl(const std::wstring& userSid) {
    return L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + userSid + L")";
}
std::wstring fileSddl(const std::wstring& userSid) { return L"D:P(A;;FA;;;SY)(A;;FA;;;" + userSid + L")"; }

SecurityAttributes::SecurityAttributes(const std::wstring& sddl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        throw std::runtime_error("ConvertStringSecurityDescriptorToSecurityDescriptorW failed: " +
                                 std::to_string(GetLastError()));
    }
    sa_.nLength = sizeof sa_;
    sa_.lpSecurityDescriptor = sd;
    sa_.bInheritHandle = FALSE;
}

SecurityAttributes::~SecurityAttributes() {
    if (sa_.lpSecurityDescriptor != nullptr) {
        LocalFree(sa_.lpSecurityDescriptor);
    }
}

DaclInfo inspectHandleDacl(HANDLE handle, SE_OBJECT_TYPE type) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc =
        GetSecurityInfo(handle, type, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd);
    return readDacl(rc, dacl, sd);
}

DaclInfo inspectPathDacl(const std::filesystem::path& path) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                           nullptr, &dacl, nullptr, &sd);
    return readDacl(rc, dacl, sd);
}

bool isReparsePoint(const std::filesystem::path& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool isOwnerTrusted(const std::filesystem::path& path, const std::wstring& userSid) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                                           nullptr, nullptr, nullptr, &sd);
    if (rc != ERROR_SUCCESS || owner == nullptr) {
        return false;
    }
    const std::wstring s = sidToString(owner);
    LocalFree(sd);
    return s == userSid || s == L"S-1-5-32-544" /*Administrators*/ || s == L"S-1-5-18" /*SYSTEM*/;
}

void applyProtectedDacl(const std::filesystem::path& path, const std::wstring& sddl) {
    SecurityAttributes sa(sddl);
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = nullptr;
    if (!GetSecurityDescriptorDacl(sa.descriptor(), &present, &dacl, &defaulted) || !present) {
        throw std::runtime_error("cannot extract DACL from SDDL");
    }
    std::wstring p = path.wstring();
    const DWORD rc = SetNamedSecurityInfoW(p.data(), SE_FILE_OBJECT,
                                           DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                           nullptr, nullptr, dacl, nullptr);
    if (rc != ERROR_SUCCESS) {
        throw std::runtime_error("SetNamedSecurityInfoW failed: " + std::to_string(rc));
    }
}

}  // namespace eb::win32
