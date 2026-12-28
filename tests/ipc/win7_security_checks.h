#ifndef CORAL_TESTS_IPC_WIN7_SECURITY_CHECKS_H_INCLUDED
#define CORAL_TESTS_IPC_WIN7_SECURITY_CHECKS_H_INCLUDED

#include <windows.h>
#include <vector>

namespace coral::testing {

// 核对实际生成的权限，避免只在新系统上测试时漏掉不兼容的包标识。
enum class Win7Object { UserPipe, ServicePipe, SharedMemory };

inline bool win7_permissions(PSECURITY_DESCRIPTOR descriptor, Win7Object kind,
                             bool elevated = false)
{
    BOOL present = FALSE, inherited = FALSE;
    PACL acl = nullptr;
    if (!descriptor || !IsValidSecurityDescriptor(descriptor) ||
        !GetSecurityDescriptorDacl(descriptor, &present, &acl, &inherited) ||
        !present || !acl || !IsValidAcl(acl)) return false;
    const bool shared = kind == Win7Object::SharedMemory;
    if (acl->AceCount != (shared ? 1 : 2)) return false;

    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD bytes = 0;
    const BOOL ok = GetTokenInformation(token, TokenUser, user, sizeof(user), &bytes);
    CloseHandle(token);
    if (!ok) return false;

    bool system = false, client = false;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void* entry = nullptr;
        if (!GetAce(acl, i, &entry)) return false;
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !ace->Mask) return false;
        PSID sid = &ace->SidStart;
        if (IsWellKnownSid(sid, WinLocalSystemSid)) system = true;
        if (kind == Win7Object::UserPipe ? EqualSid(sid, reinterpret_cast<TOKEN_USER*>(user)->User.Sid)
                                         : IsWellKnownSid(sid, WinWorldSid)) client = true;
    }
    if (!client || (!shared && !system)) return false;
    if (shared) return true;

    // 管道必须保留禁止向上写入的完整性标签。
    if (!GetSecurityDescriptorSacl(descriptor, &present, &acl, &inherited) ||
        !present || !acl || acl->AceCount != 1) return false;
    void* entry = nullptr;
    if (!GetAce(acl, 0, &entry)) return false;
    auto* label = static_cast<SYSTEM_MANDATORY_LABEL_ACE*>(entry);
    return label->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE &&
        (label->Mask & SYSTEM_MANDATORY_LABEL_NO_WRITE_UP) &&
        IsWellKnownSid(&label->SidStart, elevated ? WinHighLabelSid : WinLowLabelSid);
}

inline bool win7_object_permissions(HANDLE object, Win7Object kind)
{
    const SECURITY_INFORMATION flags = DACL_SECURITY_INFORMATION |
        (kind == Win7Object::SharedMemory ? 0 : LABEL_SECURITY_INFORMATION);
    DWORD bytes = 0;
    GetKernelObjectSecurity(object, flags, nullptr, 0, &bytes);
    if (!bytes) return false;
    std::vector<BYTE> buffer(bytes);
    return GetKernelObjectSecurity(object, flags, buffer.data(), bytes, &bytes) &&
        win7_permissions(buffer.data(), kind);
}

} // 命名空间 coral::testing 结束

#endif
