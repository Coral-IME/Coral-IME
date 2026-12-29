#include "coral/product/product_identity.h"

#include <windows.h>
#include <msctf.h>
#include <sddl.h>
#include <shlobj.h>
#include <cstdio>
#include <memory>
#include <string>

namespace coral::win7_setup {
namespace {
using namespace coral::product;
using Service = std::unique_ptr<SC_HANDLE__, decltype(&CloseServiceHandle)>;
constexpr wchar_t kClass[] = L"{81A20B05-7035-4929-9181-DF030E5455B9}";
constexpr wchar_t kProfile[] = L"{3F535CF4-1A54-472F-87B5-02B2E9210D05}";
// 普通交互用户只查询配置、状态和启动服务，不能修改配置、停止或删除服务。
constexpr wchar_t kAcl[] = L"D:(A;;0xF01FF;;;SY)(A;;0xF01FF;;;BA)(A;;CCLCRP;;;IU)";

bool valid_permissions(PSECURITY_DESCRIPTOR descriptor)
{
    BOOL present = FALSE, defaulted = FALSE;
    PACL acl = nullptr;
    if (!GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted) ||
        !present || !acl || !IsValidAcl(acl) || acl->AceCount != 3) return false;
    bool system = false, admins = false, interactive = false;
    for (DWORD i = 0; i < acl->AceCount; ++i) {
        void* data = nullptr;
        if (!GetAce(acl, i, &data)) return false;
        const auto ace = static_cast<ACCESS_ALLOWED_ACE*>(data);
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) return false;
        if (IsWellKnownSid(&ace->SidStart, WinLocalSystemSid))
            system = ace->Mask == SERVICE_ALL_ACCESS;
        else if (IsWellKnownSid(&ace->SidStart, WinBuiltinAdministratorsSid))
            admins = ace->Mask == SERVICE_ALL_ACCESS;
        else if (IsWellKnownSid(&ace->SidStart, WinInteractiveSid))
            interactive = ace->Mask == (SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_START);
    }
    return system && admins && interactive;
}

bool check_acl()
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kAcl, SDDL_REVISION_1, &descriptor, nullptr))
        return false;
    const std::unique_ptr<void, decltype(&LocalFree)> memory(descriptor, LocalFree);
    return valid_permissions(descriptor);
}

bool supported()
{
    using Query = LONG(WINAPI*)(OSVERSIONINFOW*);
    const auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOEXW os{};
    os.dwOSVersionInfoSize = sizeof(os);
    return query && query(reinterpret_cast<OSVERSIONINFOW*>(&os)) == 0 &&
        os.dwMajorVersion == 6 && os.dwMinorVersion == 1 && os.wServicePackMajor >= 1 &&
        os.wProductType == VER_NT_WORKSTATION;
}

std::wstring install_path()
{
    wchar_t root[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, root))) return {};
    return std::wstring(root) + L"\\CoralPinyin-Win7";
}

bool profile_enabled()
{
    CLSID clsid{}, profile{};
    if (FAILED(CLSIDFromString(kClass, &clsid)) || FAILED(CLSIDFromString(kProfile, &profile))) return false;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return false;
    ITfInputProcessorProfiles* profiles = nullptr;
    BOOL enabled = FALSE;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&profiles)))) {
        const auto hr = profiles->IsEnabledLanguageProfile(clsid, 0x0804, profile, &enabled);
        profiles->Release();
        if (hr != S_OK) enabled = FALSE;
    }
    CoUninitialize();
    return enabled != FALSE;
}

DWORD wait_state(SC_HANDLE service, DWORD target)
{
    SERVICE_STATUS state{};
    for (int i = 0; i < 300; ++i) {
        if (!QueryServiceStatus(service, &state)) return GetLastError();
        if (state.dwCurrentState == target) return ERROR_SUCCESS;
        if (state.dwCurrentState == SERVICE_STOPPED)
            return state.dwWin32ExitCode ? state.dwWin32ExitCode : ERROR_SERVICE_NOT_ACTIVE;
        Sleep(100);
    }
    return ERROR_TIMEOUT;
}

DWORD create_service(SC_HANDLE manager, const std::wstring& image)
{
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kAcl, SDDL_REVISION_1, &descriptor, nullptr))
        return GetLastError();
    const std::unique_ptr<void, decltype(&LocalFree)> memory(descriptor, LocalFree);
    Service service(CreateServiceW(manager, kServiceNameWide, L"珊瑚输入法服务 (Win7)",
        SERVICE_START | SERVICE_QUERY_STATUS | READ_CONTROL | WRITE_DAC | DELETE, SERVICE_WIN32_OWN_PROCESS,
        SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, image.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr),
        CloseServiceHandle);
    if (!service) return GetLastError();
    DWORD error = ERROR_SUCCESS;
    alignas(SECURITY_DESCRIPTOR) BYTE actual[4096]{};
    DWORD bytes = 0;
    if (!SetServiceObjectSecurity(service.get(), DACL_SECURITY_INFORMATION, descriptor) ||
        !QueryServiceObjectSecurity(service.get(), DACL_SECURITY_INFORMATION, actual, sizeof(actual), &bytes)) {
        error = GetLastError();
    } else if (!valid_permissions(actual)) {
        error = ERROR_INVALID_ACL;
    } else if (!StartServiceW(service.get(), 0, nullptr)) {
        error = GetLastError();
    } else {
        error = wait_state(service.get(), SERVICE_RUNNING);
    }
    if (error) DeleteService(service.get());
    return error;
}

DWORD remove_service(SC_HANDLE manager, const std::wstring& image)
{
    Service service(OpenServiceW(manager, kServiceNameWide,
        SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_STOP | DELETE), CloseServiceHandle);
    if (!service) {
        const DWORD error = GetLastError();
        return error == ERROR_SERVICE_DOES_NOT_EXIST ? ERROR_SUCCESS : error;
    }
    // 只卸载本版本创建的固定服务。即使服务名相同也不接管别的安装。
    alignas(QUERY_SERVICE_CONFIGW) BYTE buffer[8192]{};
    auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer);
    DWORD size = 0;
    if (!QueryServiceConfigW(service.get(), config, sizeof(buffer), &size)) return GetLastError();
    if (!config->lpBinaryPathName || _wcsicmp(config->lpBinaryPathName, image.c_str()) != 0)
        return ERROR_INVALID_OWNER;
    SERVICE_STATUS state{};
    if (!QueryServiceStatus(service.get(), &state)) return GetLastError();
    if (state.dwCurrentState != SERVICE_STOPPED && state.dwCurrentState != SERVICE_STOP_PENDING &&
        !ControlService(service.get(), SERVICE_CONTROL_STOP, &state) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE)
        return GetLastError();
    if (const DWORD error = wait_state(service.get(), SERVICE_STOPPED)) return error;
    return DeleteService(service.get()) ? ERROR_SUCCESS : GetLastError();
}
} // 匿名命名空间结束

DWORD run(const std::wstring& action)
{
    if (action == L"--check-acl") return check_acl() ? ERROR_SUCCESS : ERROR_INVALID_ACL;
    if (!supported()) return ERROR_OLD_WIN_VERSION;
    if (action == L"--platform") return ERROR_SUCCESS;
    const auto root = install_path();
    wchar_t module[MAX_PATH]{};
    const DWORD count = GetModuleFileNameW(nullptr, module, MAX_PATH);
    if (!count || count >= MAX_PATH || root.empty() ||
        _wcsicmp(module, (root + L"\\coral_win7_setup.exe").c_str())) return ERROR_BAD_PATHNAME;
    if (action == L"--check-profile") return profile_enabled() ? ERROR_SUCCESS : ERROR_NOT_FOUND;
    const bool install = action == L"--start";
    if (!install && action != L"--remove") return ERROR_INVALID_PARAMETER;
    Service manager(OpenSCManagerW(nullptr, nullptr,
        install ? SC_MANAGER_CREATE_SERVICE : SC_MANAGER_CONNECT), CloseServiceHandle);
    if (!manager) return GetLastError();
    const auto image = L"\"" + root + L"\\" + kServiceExeWide + L"\"";
    return install ? create_service(manager.get(), image) : remove_service(manager.get(), image);
}
} // 命名空间 coral::win7_setup 结束

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return ERROR_INVALID_PARAMETER;
    const auto result = coral::win7_setup::run(argv[1]);
    if (result) std::fwprintf(stderr, L"%ls: %lu\n", argv[1], result);
    return static_cast<int>(result);
}
